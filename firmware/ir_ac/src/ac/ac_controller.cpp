// ac_controller.cpp — エアコンの状態・送信・受信（説明は ac_controller.h）
#include "ac_controller.h"

#include <Arduino.h>
#include <nvs.h>
#include <string.h>

#include <vector>

#include "../../build_config.h"
#include "../app/ac_state.h"
#include "../ir/ir_capture.h"
#include "../ir/ir_rx.h"
#include "../ir/ir_tx.h"
#include "../system/panel.h"

namespace acctl {

namespace {

constexpr size_t RX_MAX = 1024;           // 受信した区間の上限（ir_rx は最大 512 シンボル＝1024 区間）
constexpr size_t RX_MIN = 20;             // これより短い受信は雑音として読まない
constexpr uint32_t ECHO_WINDOW_MS = 300;  // 送り終えてからこの間の受信は自分の送信の読み戻し
constexpr uint32_t SAVE_DELAY_MS = 5000;  // 状態が変わってから落ち着くのを待って保存する（書込み回数を減らす）
constexpr size_t STATE_JSON_MAX = 4096;   // 保存した状態の文字列の上限
constexpr const char* NVS_NS = "irac";
constexpr const char* NVS_KEY_STATE = "state";
constexpr const char* NVS_KEY_CRC = "model_crc";

irdef::Model g_model;
uint32_t g_modelCrc = 0;
bool g_running = false;
irdef::State g_state;
irdef::State g_sent;  // 最後に送った状態（読み戻しの照合用）
std::string g_sentCommand;
Listener g_listener = nullptr;
Stats g_stats = {};
uint32_t g_rx[RX_MAX];
bool g_lastWasCommand = false;
bool g_echoPending = false;
bool g_dirty = false;
uint32_t g_changedMs = 0;

void setErr(irdef::Error& err, const char* code, const std::string& msg) {
  err.code = code;
  err.message = msg;
}

bool save() {
  const std::string json = acstate::toJson(g_state);
  nvs_handle_t h;
  esp_err_t e = nvs_open(NVS_NS, NVS_READWRITE, &h);
  if (e == ESP_OK) {
    e = nvs_set_str(h, NVS_KEY_STATE, json.c_str());
    if (e == ESP_OK) e = nvs_set_u32(h, NVS_KEY_CRC, g_modelCrc);
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
  }
  if (e == ESP_OK) g_stats.nvsWrites++;
  Serial.printf("[AC] 状態を保存 %s\n", esp_err_to_name(e));
  return e == ESP_OK;
}

void load() {
  g_state = acstate::initialState(g_model);
  nvs_handle_t h;
  if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
    Serial.println("[AC] 保存された状態なし（既定で開始）");
    return;
  }
  uint32_t crc = 0;
  size_t len = 0;
  esp_err_t eCrc = nvs_get_u32(h, NVS_KEY_CRC, &crc);
  esp_err_t eLen = nvs_get_str(h, NVS_KEY_STATE, nullptr, &len);
  std::string json;
  if (eCrc == ESP_OK && eLen == ESP_OK && len > 1 && len <= STATE_JSON_MAX) {
    json.resize(len);
    if (nvs_get_str(h, NVS_KEY_STATE, &json[0], &len) == ESP_OK) json.resize(strlen(json.c_str()));
    else json.clear();
  }
  nvs_close(h);
  if (json.empty()) {
    Serial.printf("[AC] 保存した状態を読めない（crc=%s state=%s）。既定で開始\n", esp_err_to_name(eCrc),
                  esp_err_to_name(eLen));
    return;
  }
  if (crc != g_modelCrc) {
    Serial.println("[AC] 保存した状態は別の定義のもの。既定で開始");
    return;
  }
  irdef::State s;
  if (!acstate::fromJson(g_model, json.c_str(), s)) {
    Serial.println("[AC] 保存した状態が今の定義に合わない。既定で開始");
    return;
  }
  g_state = s;
  Serial.printf("[AC] 保存した状態で開始 %s\n", json.c_str());
}

void changed(Source src) {
  g_dirty = true;
  g_changedMs = millis();
  if (g_listener) g_listener(g_state, src);
}

bool transmit(const std::vector<uint32_t>& us, irdef::Error& err) {
  esp_err_t e = irtx::send(us.data(), us.size());
  if (e != ESP_OK) {
    g_stats.txErr++;
    Serial.printf("[ERR] 送信 %s\n", esp_err_to_name(e));
    setErr(err, "tx_failed", std::string("send failed: ") + esp_err_to_name(e));
    return false;
  }
  g_stats.txOk++;
  panel::flashTx();
  g_echoPending = true;
  return true;
}

void handleRx(size_t n) {
  irdef::State heard;
  std::string cmd;
  const acstate::Heard kind = acstate::hear(g_model, g_state, g_rx, n, heard, cmd);
  const bool echo = g_echoPending && millis() - irtx::lastEndMs() < ECHO_WINDOW_MS;
  switch (kind) {
    case acstate::Heard::Unknown:
      g_stats.rxUnknown++;
      Serial.printf("[RX] 読めない信号 n=%u\n", (unsigned)n);
      return;
    case acstate::Heard::State:
      if (echo && !g_lastWasCommand) {
        g_echoPending = false;  // 自分の送信の読み戻し。状態は合わせない
        const bool same = heard == g_sent;
        (same ? g_stats.echoSame : g_stats.echoDiff)++;
        Serial.printf("[ECHO] %s n=%u\n", same ? "same" : "DIFF", (unsigned)n);
        return;
      }
      g_stats.rxRemote++;
      Serial.printf("[RX] リモコン %s\n", acstate::toJson(heard).c_str());
      if (heard != g_state) {
        g_state = heard;
        changed(Source::Remote);
      }
      return;
    case acstate::Heard::Command:
      if (echo && g_lastWasCommand) {
        g_echoPending = false;
        const bool same = cmd == g_sentCommand;
        (same ? g_stats.echoSame : g_stats.echoDiff)++;
        Serial.printf("[ECHO] %s n=%u\n", same ? "same" : "DIFF", (unsigned)n);
        return;
      }
      g_stats.rxCommand++;
      Serial.printf("[RX] リモコン cmd %s\n", cmd.c_str());
      return;
  }
}

}  // namespace

const char* sourceName(Source s) {
  switch (s) {
    case Source::Boot: return "boot";
    case Source::Home: return "home";
    case Source::Remote: return "remote";
    case Source::Rpc: return "rpc";
  }
  return "?";
}

void begin(const irdef::Model& m, uint32_t modelCrc) {
  g_model = m;
  g_modelCrc = modelCrc;
  const irdef::Timing* t = g_model.timing(g_model.state.protocol.timing);
  const uint32_t carrier = t ? (uint32_t)t->carrier_hz : 38000;
  esp_err_t e1 = irtx::begin(IR_TX_GPIO, carrier);
  esp_err_t e2 = irrx::begin(IR_RX_GPIO);
  Serial.printf("[IR] tx=G%d %s carrier=%luHz rx=G%d %s\n", IR_TX_GPIO, esp_err_to_name(e1), (unsigned long)carrier,
                IR_RX_GPIO, esp_err_to_name(e2));
  load();
  g_running = true;
}

bool running() { return g_running; }
const irdef::Model& model() { return g_model; }
void setListener(Listener l) { g_listener = l; }
const irdef::State& state() { return g_state; }
const Stats& stats() { return g_stats; }

bool apply(const irdef::State& change, Source src, bool force, irdef::Error& err) {
  if (!g_running) {
    setErr(err, "no_model", "no model definition is loaded");
    return false;
  }
  irdef::State next;
  if (!acstate::change(g_model, g_state, change, next, err)) return false;
  if (!force && next == g_state) {
    Serial.printf("[AC] %s：変化なし（送らない）\n", sourceName(src));
    if (src == Source::Home && g_listener) g_listener(g_state, src);  // Home には丸めた値を返す
    return true;
  }
  std::vector<uint32_t> us;
  if (!acstate::waveOf(g_model, next, us, err)) return false;
  const uint32_t t0 = millis();
  if (!transmit(us, err)) return false;
  g_lastWasCommand = false;
  g_sent = next;
  Serial.printf("[TX] %s %s %lums\n", sourceName(src), acstate::toJson(next).c_str(), (unsigned long)(millis() - t0));
  const bool diff = next != g_state;
  g_state = next;
  if (diff || src == Source::Home) changed(src);  // Home には丸めた値を返すため、同じでも知らせる
  return true;
}

bool sendCommand(const std::string& name, irdef::Error& err) {
  if (!g_running) {
    setErr(err, "no_model", "no model definition is loaded");
    return false;
  }
  std::vector<uint32_t> us;
  if (!acstate::commandWave(g_model, name, us, err)) return false;
  if (!transmit(us, err)) return false;
  g_lastWasCommand = true;
  g_sentCommand = name;
  Serial.printf("[TX] cmd %s\n", name.c_str());
  return true;
}

bool resetState() {
  if (!g_running) return false;
  g_state = acstate::initialState(g_model);
  g_dirty = false;
  const bool ok = save();
  if (g_listener) g_listener(g_state, Source::Rpc);
  return ok;
}

void flush() {
  if (!g_running || !g_dirty) return;
  g_dirty = false;
  if (!save()) g_dirty = true;
}

bool eraseSaved() {
  nvs_handle_t h;
  esp_err_t e = nvs_open(NVS_NS, NVS_READWRITE, &h);
  if (e == ESP_OK) {
    const esp_err_t e1 = nvs_erase_key(h, NVS_KEY_STATE);
    const esp_err_t e2 = nvs_erase_key(h, NVS_KEY_CRC);
    // キーが無いのは「もう消えている」ので誤りにしない
    if (e1 != ESP_OK && e1 != ESP_ERR_NVS_NOT_FOUND) e = e1;
    else if (e2 != ESP_OK && e2 != ESP_ERR_NVS_NOT_FOUND) e = e2;
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
  }
  g_dirty = false;
  Serial.printf("[AC] 保存した状態を消去 %s\n", esp_err_to_name(e));
  return e == ESP_OK;
}

void poll() {
  if (!g_running) return;
  if (ircap::active()) {
    // 生の信号の取り込み中は、受光部の受信を ircap が読む。ここでは読まない（状態を変えない・送らない・数えない）。
    // 読み戻し待ちも数えずに取り下げる（取り込みが読み戻しを取るので、「なし」とは言えない）
    g_echoPending = false;
  } else {
    const size_t n = irrx::poll(g_rx, RX_MAX);
    if (n >= RX_MIN) handleRx(n);
  }
  if (g_echoPending && millis() - irtx::lastEndMs() > ECHO_WINDOW_MS) {
    g_echoPending = false;
    g_stats.echoMissing++;
    Serial.println("[ECHO] なし（自分の送信を受光部で読めなかった）");
  }
  if (g_dirty && millis() - g_changedMs >= SAVE_DELAY_MS) {
    g_dirty = false;
    if (!save()) {  // 失敗したら、しばらくしてもう一度試す
      g_dirty = true;
      g_changedMs = millis();
    }
  }
}

}  // namespace acctl
