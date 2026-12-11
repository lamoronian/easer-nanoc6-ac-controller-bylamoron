// ir_capture.cpp — 生の信号の取り込みと送信（説明は ir_capture.h）
#include "ir_capture.h"

#include <Arduino.h>
#include <ArduinoJson.h>

#include <vector>

#include "../../build_config.h"
#include "../app/capture_join.h"
#include "../rpc/rpc.h"
#include "ir_rx.h"
#include "ir_tx.h"

namespace ircap {

namespace {

constexpr size_t RX_MAX = 1024;  // irrx が 1 回に返す区間の上限（512 シンボル）

capturejoin::CaptureJoin g_join(CAPTURE_JOIN_GAP_MS, CAPTURE_MAX_INTERVALS);
bool g_active = false;
uint32_t g_startMs = 0;
uint32_t g_timeoutMs = 0;
uint32_t g_seq = 0;
uint32_t g_unplugSinceMs = 0;  // USB が抜けたと見え始めた時刻（0 = 見えていない）
uint32_t g_rx[RX_MAX];

// つなぎ終えた信号 1 つを ir.captured で通知する
void emit(const std::vector<uint32_t>& us, bool truncated) {
  JsonDocument p;
  p["seq"] = ++g_seq;
  JsonArray a = p["us"].to<JsonArray>();
  for (uint32_t v : us) a.add(v);
  p["truncated"] = truncated;
  rpc::notify("ir.captured", p);
}

// 取り込める分を全部通知する。force なら、つなぎ終わっていない 1 つも通知する
void drain(bool force) {
  std::vector<uint32_t> us;
  bool truncated = false;
  while (g_join.pending() && (force || g_join.ready(millis()))) {
    if (g_join.take(us, truncated) == 0) break;
    emit(us, truncated);
  }
}

}  // namespace

esp_err_t ensureIr() {
  // 機種定義があるときは acctl::begin がもう始めている（搬送波は定義の値）。無いとき（待ち）は 38000
  const esp_err_t e1 = irtx::begin(IR_TX_GPIO, RAW_CARRIER_DEFAULT_HZ);
  const esp_err_t e2 = irrx::begin(IR_RX_GPIO);
  return e1 != ESP_OK ? e1 : e2;
}

bool active() { return g_active; }
size_t count() { return g_seq; }

esp_err_t start(uint32_t timeoutS) {
  if (g_active) stop("stopped");
  const esp_err_t e = ensureIr();
  if (e != ESP_OK) return e;
  // 受光部に残っている古い受信（待ちのあいだ・直前の制御の分）は捨てる
  for (int i = 0; i < 4 && irrx::poll(g_rx, RX_MAX) > 0; i++) {
  }
  g_join.clear();
  g_seq = 0;
  g_startMs = millis();
  g_timeoutMs = timeoutS * 1000u;
  g_unplugSinceMs = 0;
  g_active = true;
  Serial.printf("[CAP] 取り込みを始める timeout=%lus\n", (unsigned long)timeoutS);
  return ESP_OK;
}

size_t stop(const char* reason) {
  if (!g_active) return 0;
  g_active = false;
  drain(true);
  g_join.clear();
  JsonDocument p;
  p["reason"] = reason;
  rpc::notify("ir.capture.ended", p);
  Serial.printf("[CAP] 取り込みを終える reason=%s count=%lu\n", reason, (unsigned long)g_seq);
  return g_seq;
}

void poll() {
  if (!g_active) return;
  const uint32_t now = millis();
  const size_t n = irrx::poll(g_rx, RX_MAX);
  // n が上限に届いた＝受信バッファが満杯で切れた（IDF は満杯の旗を渡さないので、数で見る）
  if (n >= CAPTURE_MIN_INTERVALS) g_join.add(g_rx, n, millis(), n >= RX_MAX);
  drain(false);
  if ((uint32_t)(now - g_startMs) >= g_timeoutMs) {
    stop("timeout");
    return;
  }
  // 読み手（PC）がいなくなったら終える。HWCDC は「ポートを閉じた」ことは分からず、USB が抜けたことだけ分かる
  // （isPlugged は数 ms ゆらぐので、続けて抜けて見えたときだけ）。ポートを閉じただけなら時間切れで終わる
  if (Serial.isPlugged()) {
    g_unplugSinceMs = 0;
  } else if (g_unplugSinceMs == 0) {
    g_unplugSinceMs = now ? now : 1;
  } else if ((uint32_t)(now - g_unplugSinceMs) >= CAPTURE_UNPLUG_MS) {
    g_active = false;  // 通知は誰にも届かないので書かない
    g_join.clear();
    Serial.println("[CAP] USB が抜けたので取り込みを終える");
  }
}

esp_err_t sendRaw(const uint32_t* us, size_t n, uint32_t carrierHz) {
  esp_err_t e = ensureIr();
  if (e != ESP_OK) return e;
  if ((e = irtx::setCarrier(carrierHz)) != ESP_OK) return e;
  e = irtx::send(us, n);
  // 搬送波を元に戻す（定義があるときは定義の値、待ちのときは 38000）。送れたかどうかは e で返す
  const esp_err_t back = irtx::setCarrier(irtx::baseCarrier());
  if (e == ESP_OK) e = back;
  return e;
}

}  // namespace ircap
