// rpc.cpp — USB の JSON-RPC（説明は rpc.h）。ArduinoJson 7
#include "rpc.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <esp_system.h>
#include <string.h>

#include <string>

#include "../../build_config.h"
#include "../ac/ac_controller.h"
#include "../ir/ir_capture.h"
#include "../app/ac_state.h"
#include "../app/model_upload.h"
#include "../app/notify_line.h"
#include "../app/raw_upload.h"
#include "../matter/commissionable.h"
#include "../matter/matter_app.h"
#include "../app/room_temp.h"
#include "../room/room_fabric.h"
#include "../room/sensor_commission.h"
#include "../room/sensor_discovery.h"
#include "../room/sensor_subscribe.h"
#include "../store/model_store.h"
#include "irdef/model.h"

namespace rpc {

namespace {

constexpr int E_PARSE = -32700, E_INVALID = -32600, E_METHOD = -32601, E_PARAMS = -32602, E_FAILED = -32000,
              E_TOO_LONG = -32001;
constexpr size_t LINE_CAP = 2048;       // 1 行の上限（バイト）
constexpr size_t CHUNK_MAX = 768;       // model.chunk の data の上限（バイト）
constexpr uint32_t REBOOT_DELAY_MS = 300;

char g_line[LINE_CAP + 1];
size_t g_len = 0;
bool g_overflow = false;

modelupload::Upload g_upload;
rawupload::RawUpload g_raw;  // ir.raw.* で受け取り中の信号
bool g_modelPresent = false;
std::string g_modelName;
uint32_t g_modelCrc = 0;

// 応答 1 行を、改行まで含めて書き切る。通常のログは USB_TX_TIMEOUT_MS=0 で待たないが、応答だけは
// 送信バッファが空くのを RPC_TX_DEADLINE_MS まで待って、512 バイトずつ書く（write の戻りを確かめる）。
// 期限までに書けなければ諦めて [RPC] をログに出す。そのとき行は途中で切れていて、改行も（書ければ）
// 後ろに付くので、PC には JSON として読めない行として見える（完全な応答には見えない）。
void writeAll(const char* p, size_t n, uint32_t deadline, bool& ok) {
  while (n > 0 && ok) {
    const size_t blk = n < 512 ? n : 512;
    const size_t w = Serial.write((const uint8_t*)p, blk);
    p += w;
    n -= w;
    if (w == 0) {
      if ((int32_t)(millis() - deadline) >= 0) ok = false;
      else delay(1);
    }
  }
}

void sendLine(const std::string& line) {
  const uint32_t deadline = millis() + RPC_TX_DEADLINE_MS;
  bool ok = true;
  writeAll(line.data(), line.size(), deadline, ok);
  if (ok) writeAll("\n", 1, deadline, ok);
  if (!ok) {
    Serial.write('\n');  // 書けなかった行を閉じる（読み手には読めない行になる）。書けなくても構わない
    Serial.println("[RPC] reply incomplete: USB send timed out");
  }
}

void send(JsonDocument& doc) {
  std::string line;
  serializeJson(doc, line);
  sendLine(line);
}

void reply(JsonVariantConst id, JsonDocument& result) {
  JsonDocument out;
  out["id"] = id;
  out["result"] = result.as<JsonVariantConst>();
  send(out);
}

void fail(JsonVariantConst id, int code, const char* msg) {
  JsonDocument out;
  out["id"] = id;
  out["error"]["code"] = code;
  out["error"]["message"] = msg;
  send(out);
}

void failIrdef(JsonVariantConst id, const irdef::Error& e) {
  std::string msg = e.code + ": " + e.message;
  fail(id, E_FAILED, msg.c_str());
}

bool requireConfirm(JsonVariantConst id, JsonObjectConst p) {
  if (p["confirm"] | false) return true;
  fail(id, E_PARAMS, "confirm:true が要る");
  return false;
}

// 送信バッファに残った分を PC に送り切る。Arduino-ESP32 3.3.12 の HWCDC::flush() は、送信の待ち時間が 0
// （USB_TX_TIMEOUT_MS）だと待たずに「未接続」と見なしてバッファを捨てるので、その間だけ待ち時間を延ばす。
void drainTx() {
  Serial.setTxTimeoutMs(RPC_TX_DEADLINE_MS);
  Serial.flush();
  Serial.setTxTimeoutMs(USB_TX_TIMEOUT_MS);
}

void rebootSoon() {
  drainTx();
  delay(REBOOT_DELAY_MS);  // 応答が PC に届くのを待つ
  esp_restart();
}

void replyRebooting(JsonVariantConst id) {
  JsonDocument r;
  r["rebooting"] = true;
  reply(id, r);
  rebootSoon();
}

void mSystemInfo(JsonVariantConst id) {
  JsonDocument r;
  r["name"] = FW_NAME;
  r["version"] = FW_VERSION;
  r["uptime_ms"] = millis();
  r["heap_free"] = esp_get_free_heap_size();
  r["heap_min"] = esp_get_minimum_free_heap_size();
  JsonObject m = r["model"].to<JsonObject>();
  m["present"] = g_modelPresent;
  if (g_modelPresent) {
    m["name"] = g_modelName.c_str();
    m["crc32"] = g_modelCrc;
  } else {
    m["name"] = nullptr;
    m["crc32"] = nullptr;
  }
  reply(id, r);
}

// 送り込みの誤り：誤りを控えてから、受け取った分（最大 32 KB）を手放す
void failUpload(JsonVariantConst id, const irdef::Error& e) {
  const irdef::Error copy = e;
  g_upload.reset();
  failIrdef(id, copy);
}

void mModelBegin(JsonVariantConst id, JsonObjectConst p) {
  if (!p["size"].is<uint32_t>() || !p["crc32"].is<uint32_t>()) return fail(id, E_PARAMS, "size と crc32（数）が要る");
  if (!g_upload.begin(p["size"].as<uint32_t>(), p["crc32"].as<uint32_t>())) return failUpload(id, g_upload.error());
  JsonDocument r;
  r["size"] = p["size"].as<uint32_t>();
  r["max_chunk"] = CHUNK_MAX;
  reply(id, r);
}

void mModelChunk(JsonVariantConst id, JsonObjectConst p) {
  if (!p["offset"].is<uint32_t>()) return fail(id, E_PARAMS, "offset（数）が要る");
  if (!p["data"].is<JsonString>()) return fail(id, E_PARAMS, "data（文字列）が要る");
  const JsonString data = p["data"].as<JsonString>();
  if (data.size() > CHUNK_MAX) return fail(id, E_PARAMS, "data は 768 バイト以下");
  if (!g_upload.add(p["offset"].as<uint32_t>(), data.c_str(), data.size())) return failUpload(id, g_upload.error());
  JsonDocument r;
  r["received"] = g_upload.received();
  reply(id, r);
}

void mModelCommit(JsonVariantConst id) {
  std::string json;
  irdef::Error err;
  // 失敗しても今の定義（保存してあるファイルと動いている定義）には触れない
  if (!g_upload.finish(json, err)) return failUpload(id, err);
  g_upload.reset();  // 中身は json に移したので、受け取りの分は手放す
  irdef::Model m;
  if (!irdef::loadModel(json.c_str(), m, err)) return failIrdef(id, err);  // finish が通した内容なので、ここでは名前を取るだけ
  if (!modelstore::save(json)) return fail(id, E_FAILED, "保存に失敗");
  JsonDocument r;
  r["saved"] = true;
  r["size"] = json.size();
  r["crc32"] = modelupload::crc32(json.data(), json.size());
  r["model"] = m.name.c_str();
  r["rebooting"] = true;
  reply(id, r);
  acctl::flush();  // 同じ定義なら状態は残るので、保存待ちの変更を書き出す（違う定義なら起動時の crc 照合で捨てる）
  rebootSoon();
}

void mModelGet(JsonVariantConst id) {
  std::string json;
  if (!modelstore::load(json)) return fail(id, E_FAILED, "機種定義がない");
  // 最大 32 KB の文字列なので、reply() の写しを挟まず、そのまま書き出す
  JsonDocument out;
  out["id"] = id;
  JsonObject r = out["result"].to<JsonObject>();
  r["json"] = json.c_str();  // const char* は写さずに指す（json はこの関数の間だけ生きていればよい）
  r["size"] = json.size();
  r["crc32"] = modelupload::crc32(json.data(), json.size());
  send(out);
}

void mModelErase(JsonVariantConst id, JsonObjectConst p) {
  if (!requireConfirm(id, p)) return;
  // 機種定義を消す＝定義と保存した状態（設計 4.7）。状態を先に消す（消せなければ定義は残す）。
  // 定義だけ残って状態が消えるのは構わない（次の起動で既定から始まる）。
  if (!acctl::eraseSaved()) return fail(id, E_FAILED, "状態の消去に失敗");
  if (!modelstore::erase()) return fail(id, E_FAILED, "消去に失敗");
  replyRebooting(id);
}

// ac.*：エアコンの制御は、機種定義があるとき（acctl::begin 済み）だけ使える
bool requireController(JsonVariantConst id) {
  if (acctl::running()) return true;
  fail(id, E_FAILED, "no_model: 機種定義がない（待ち）ので、エアコンの制御は使えない");
  return false;
}

void putState(JsonObject o, const irdef::State& s) {
  for (const auto& kv : s) {
    if (const bool* b = std::get_if<bool>(&kv.second)) o[kv.first] = *b;
    else if (const int32_t* i = std::get_if<int32_t>(&kv.second)) o[kv.first] = *i;
    else o[kv.first] = std::get<std::string>(kv.second);
  }
}

void replyState(JsonVariantConst id) {
  JsonDocument r;
  putState(r["state"].to<JsonObject>(), acctl::state());
  reply(id, r);
}

void mAcGet(JsonVariantConst id) {
  if (!requireController(id)) return;
  const acctl::Stats& s = acctl::stats();
  JsonDocument r;
  putState(r["state"].to<JsonObject>(), acctl::state());
  JsonObject st = r["stats"].to<JsonObject>();
  st["txOk"] = s.txOk;
  st["txErr"] = s.txErr;
  st["echoSame"] = s.echoSame;
  st["echoDiff"] = s.echoDiff;
  st["echoMissing"] = s.echoMissing;
  st["rxRemote"] = s.rxRemote;
  st["rxCommand"] = s.rxCommand;
  st["rxUnknown"] = s.rxUnknown;
  st["nvsWrites"] = s.nvsWrites;
  reply(id, r);
}

// params の項目（項目名: 値）を、定義の項目の型に合わせて変更（State）にする。範囲や rules は applyChange が確かめる
bool changeFromParams(JsonObjectConst p, irdef::State& chg, irdef::Error& err) {
  for (JsonPairConst kv : p) {
    const std::string name = kv.key().c_str();
    const irdef::Field* f = acctl::model().field(name);
    if (!f) {
      err.code = "unknown_field";
      err.message = "field '" + name + "' is not in the model";
      return false;
    }
    JsonVariantConst v = kv.value();
    switch (f->type) {
      case irdef::FieldType::Bool:
        if (v.is<bool>()) {
          chg[name] = v.as<bool>();
          continue;
        }
        break;
      case irdef::FieldType::Int:
        if (v.is<int32_t>()) {
          chg[name] = v.as<int32_t>();
          continue;
        }
        break;
      case irdef::FieldType::Enum:
        if (v.is<const char*>()) {
          chg[name] = std::string(v.as<const char*>());
          continue;
        }
        // 数（例：風量 3）は、同じ名前（"3"）の値があれば文字列として受ける（irdef device set fan=3 が数で送るため）
        if (v.is<int32_t>()) {
          std::string en;
          if (acstate::enumNameOfNumber(*f, v.as<int32_t>(), en)) {
            chg[name] = en;
            continue;
          }
        }
        break;
    }
    err.code = "bad_type";
    err.message = "field '" + name + "' has the wrong type";
    return false;
  }
  return true;
}

void mAcSet(JsonVariantConst id, JsonObjectConst p) {
  if (!requireController(id)) return;
  if (p.size() == 0) return fail(id, E_PARAMS, "変える項目（項目名: 値）が要る");
  irdef::State chg;
  irdef::Error err;
  if (!changeFromParams(p, chg, err)) return failIrdef(id, err);
  if (!acctl::apply(chg, acctl::Source::Rpc, false, err)) return failIrdef(id, err);
  replyState(id);
}

void mAcSend(JsonVariantConst id) {
  if (!requireController(id)) return;
  irdef::Error err;
  if (!acctl::apply(irdef::State(), acctl::Source::Rpc, true, err)) return failIrdef(id, err);
  replyState(id);
}

void mAcCommand(JsonVariantConst id, JsonObjectConst p) {
  if (!requireController(id)) return;
  if (!p["name"].is<const char*>()) return fail(id, E_PARAMS, "name（文字列）が要る");
  const std::string name = p["name"].as<const char*>();
  irdef::Error err;
  if (!acctl::sendCommand(name, err)) return failIrdef(id, err);
  JsonDocument r;
  r["sent"] = name.c_str();
  reply(id, r);
}

void mAcReset(JsonVariantConst id, JsonObjectConst p) {
  if (!requireController(id)) return;
  if (!requireConfirm(id, p)) return;
  if (!acctl::resetState()) return fail(id, E_FAILED, "状態は初期に戻したが、保存に失敗");
  replyState(id);
}

// matter.*・device.erase_all：Matter は機種定義があるとき（matterapp::begin 済み）だけ動く
bool requireMatter(JsonVariantConst id) {
  if (matterapp::started()) return true;
  fail(id, E_FAILED, "no_matter: Matter が動いていない（機種定義の待ち、または Matter を始められなかった）");
  return false;
}

// 応答を書き切ってから、Matter の登録を消す（esp_matter の初期化が再起動まで行う）
void decommissionAfterReply(JsonVariantConst id) {
  JsonDocument r;
  r["rebooting"] = true;
  reply(id, r);
  drainTx();
  delay(REBOOT_DELAY_MS);  // 応答が PC に届くのを待つ
  if (!matterapp::decommission()) rebootSoon();
}

// 登録・Thread・購読・電波。ペアリングコードは含めない
void mMatterStatus(JsonVariantConst id) {
  if (!requireMatter(id)) return;
  const matterapp::Status s = matterapp::status();
  JsonDocument r;
  r["commissioned"] = s.commissioned;
  r["connected"] = s.connected;
  r["thread"] = s.thread;
  r["role"] = s.role;
  r["parent_rssi"] = s.parentRssi;
  r["thread_lost"] = s.threadLost;
  r["home_events"] = s.homeEvents;
  JsonObject subs = r["subs"].to<JsonObject>();
  subs["active"] = s.subsActive;
  subs["established"] = s.subsEstablished;
  subs["terminated"] = s.subsTerminated;
  JsonObject mac = r["mac"].to<JsonObject>();
  mac["tx"] = s.macTx;
  mac["tx_retry"] = s.macTxRetry;
  mac["tx_fail"] = s.macTxFail;
  mac["tx_err_cca"] = s.macTxErrCca;
  reply(id, r);
}

// ペアリングコードを返す唯一の場所（ログには出さない）
void mMatterCode(JsonVariantConst id) {
  if (!requireMatter(id)) return;
  std::string manual, qr;
  if (!commissionable::codes(manual, qr)) {
    return fail(id, E_FAILED, "pairing_code: 1 台ごとのコードを使えていない（起動のログの [PAIR] を見る）");
  }
  JsonDocument r;
  r["manual"] = manual.c_str();
  r["qr"] = qr.c_str();
  reply(id, r);
}

void mMatterDecommission(JsonVariantConst id, JsonObjectConst p) {
  if (!requireMatter(id)) return;
  if (!requireConfirm(id, p)) return;
  acctl::flush();  // エアコンの状態は残す
  decommissionAfterReply(id);
}

void mMatterRegenCode(JsonVariantConst id, JsonObjectConst p) {
  if (!requireMatter(id)) return;
  if (!requireConfirm(id, p)) return;
  if (matterapp::status().commissioned) {
    return fail(id, E_FAILED, "commissioned: Matter に登録中は作り直せない（先に matter.decommission）");
  }
  if (!commissionable::regenerate()) return fail(id, E_FAILED, "作り直しに失敗（保存できない）");
  acctl::flush();
  JsonDocument r;
  r["regenerated"] = true;
  r["rebooting"] = true;  // 新しいコードは次の起動から使う
  reply(id, r);
  rebootSoon();
}

// 全部消す＝温度計の登録・状態・機種定義・Matter の登録（設計 4.7・5.2）。ペアリングコード（NVS の irac_pair）は残す。
// Matter の登録は動いている Matter からしか消せないので、待ちのあいだは何も消さずに誤りを返す。
void mDeviceEraseAll(JsonVariantConst id, JsonObjectConst p) {
  if (!requireConfirm(id, p)) return;
  if (!requireMatter(id)) return;
  bool needsReboot = false;  // このあと Matter の登録を消して再起動するので使わない
  if (!roomfab::forget(&needsReboot)) return fail(id, E_FAILED, "erase_failed: 温度計の登録の消去に失敗");
  if (!acctl::eraseSaved()) return fail(id, E_FAILED, "状態の消去に失敗");
  if (!modelstore::erase()) return fail(id, E_FAILED, "機種定義の消去に失敗");
  decommissionAfterReply(id);
}

// ir.*：機種定義があってもなくても（待ちでも）使える。始めるときに送信 LED と受光部を始める
void failIr(JsonVariantConst id, const char* what, esp_err_t e) {
  std::string msg = std::string("ir_init: ") + what + "（" + esp_err_to_name(e) + "）";
  fail(id, E_FAILED, msg.c_str());
}

void mIrCaptureStart(JsonVariantConst id, JsonObjectConst p) {
  uint32_t timeoutS = CAPTURE_TIMEOUT_DEFAULT_S;
  if (!p["timeout_s"].isNull()) {
    if (!p["timeout_s"].is<uint32_t>()) return fail(id, E_PARAMS, "timeout_s は 1〜3600 の整数");
    timeoutS = p["timeout_s"].as<uint32_t>();
    if (timeoutS < 1 || timeoutS > CAPTURE_TIMEOUT_MAX_S) return fail(id, E_PARAMS, "timeout_s は 1〜3600 の整数");
  }
  const esp_err_t e = ircap::start(timeoutS);
  if (e != ESP_OK) return failIr(id, "赤外線の送受信を始められない", e);
  JsonDocument r;
  r["active"] = true;
  reply(id, r);
}

void mIrCaptureStop(JsonVariantConst id) {
  const size_t count = ircap::active() ? ircap::stop("stopped") : ircap::count();
  JsonDocument r;
  r["active"] = false;
  r["count"] = count;
  reply(id, r);
}

void failRaw(JsonVariantConst id, const std::string& code) {
  const char* msg = "";
  if (code == "bad_count") msg = "count は 1〜1024";
  else if (code == "bad_carrier") msg = "carrier_hz は 30000〜60000";
  else if (code == "bad_offset") msg = "offset は、ここまでに受け取った数と同じでなければならない";
  else if (code == "overflow") msg = "count を超える";
  else if (code == "no_upload") msg = "ir.raw.begin が先に要る";
  else if (code == "incomplete") msg = "count より少ない";
  const std::string text = code + ": " + msg;
  fail(id, E_FAILED, text.c_str());
}

void mIrRawBegin(JsonVariantConst id, JsonObjectConst p) {
  if (!p["count"].is<uint32_t>() || !p["carrier_hz"].is<uint32_t>()) {
    return fail(id, E_PARAMS, "count と carrier_hz（数）が要る");
  }
  std::string err;
  if (!g_raw.begin(p["count"].as<uint32_t>(), p["carrier_hz"].as<uint32_t>(), err)) return failRaw(id, err);
  JsonDocument r;
  r["count"] = p["count"].as<uint32_t>();
  reply(id, r);
}

void mIrRawChunk(JsonVariantConst id, JsonObjectConst p) {
  if (!p["offset"].is<uint32_t>()) return fail(id, E_PARAMS, "offset（数）が要る");
  if (!p["us"].is<JsonArrayConst>()) return fail(id, E_PARAMS, "us（数の配列）が要る");
  std::vector<uint32_t> us;
  for (JsonVariantConst v : p["us"].as<JsonArrayConst>()) {
    if (!v.is<uint32_t>()) return fail(id, E_PARAMS, "us は 0 以上の整数の配列");
    us.push_back(v.as<uint32_t>());
  }
  std::string err;
  if (!g_raw.chunk(p["offset"].as<uint32_t>(), us, err)) return failRaw(id, err);
  JsonDocument r;
  r["received"] = g_raw.data().size();
  reply(id, r);
}

void mIrRawSend(JsonVariantConst id) {
  if (!g_raw.active()) return failRaw(id, "no_upload");
  if (!g_raw.complete()) return failRaw(id, "incomplete");
  const size_t n = g_raw.data().size();
  const esp_err_t e = ircap::sendRaw(g_raw.data().data(), n, g_raw.carrier());
  g_raw.reset();  // 送れても送れなくても、受け取った分は手放す（もう一度送るなら begin から）
  if (e == ESP_ERR_INVALID_SIZE) return fail(id, E_FAILED, "too_long: この信号は 1 回に送れる長さを超える");
  if (e != ESP_OK) return failIr(id, "送れない", e);
  JsonDocument r;
  r["sent"] = n;
  reply(id, r);
}

// room.*：室温と温度計。どれも Matter が動いているときだけ（CHIP の部品を呼ぶため）。
// ペアリングコード（code）は sensorcomm::start に渡すだけで、応答・ログ・誤りの文には入れない
void mRoomGet(JsonVariantConst id) {
  const roomtemp::Reading rd = roomtemp::current();
  JsonDocument r;
  r["celsius"] = rd.centiC / 100.0;
  r["source"] = roomtemp::sourceName(rd.src);
  r["age_ms"] = rd.atMs ? millis() - rd.atMs : 0;
  reply(id, r);
}

void mRoomSet(JsonVariantConst id, JsonObjectConst p) {
  if (!p["celsius"].is<float>()) return fail(id, E_PARAMS, "celsius（数）が要る");
  const float c = p["celsius"].as<float>();
  if (!(c >= -20.0f && c <= 60.0f)) return fail(id, E_PARAMS, "celsius は -20〜60");  // NaN もここで断る
  roomtemp::submit(roomtemp::Source::Manual, (int16_t)lroundf(c * 100.0f), millis());
  mRoomGet(id);
}

void mRoomDiscover(JsonVariantConst id, JsonObjectConst p) {
  const long sec = p["seconds"] | 20L;
  if (sec < 5 || sec > 120) return fail(id, E_PARAMS, "seconds は 5〜120");
  if (!sensordisc::start((uint32_t)sec * 1000)) return fail(id, E_FAILED, "すでに探している");
  JsonDocument r;
  r["started"] = true;
  r["seconds"] = sec;
  reply(id, r);
}

void mRoomDiscovered(JsonVariantConst id) {
  sensordisc::Found f[sensordisc::MAX_FOUND];
  const size_t n = sensordisc::results(f, sensordisc::MAX_FOUND);
  JsonDocument r;
  r["running"] = sensordisc::running();
  JsonArray a = r["found"].to<JsonArray>();
  for (size_t i = 0; i < n; i++) {
    JsonObject o = a.add<JsonObject>();
    o["instance"] = (const char*)f[i].instance;
    o["host"] = (const char*)f[i].host;
    o["address"] = (const char*)f[i].address;
    o["port"] = f[i].port;
    o["discriminator"] = f[i].discriminator;
    o["commissioning_mode"] = f[i].commissioningMode;
    o["device_name"] = (const char*)f[i].deviceName;
    o["vendor_product"] = (const char*)f[i].vendorProduct;
  }
  reply(id, r);
}

void mRoomCommission(JsonVariantConst id, JsonObjectConst p) {
  if (roomfab::sensorDone()) {
    return fail(id, E_FAILED, "registered: 温度計を登録済み（先に room.forget）");
  }
  const char* code = p["code"] | "";
  const long index = p["index"] | 0L;
  if (index < 0) return fail(id, E_PARAMS, "index は 0 以上");
  const char* why = "";
  if (!sensorcomm::start(code, (size_t)index, &why)) return fail(id, E_PARAMS, why);
  JsonDocument r;
  r["started"] = true;
  reply(id, r);
}

void mRoomCommissionStatus(JsonVariantConst id) {
  const sensorcomm::Status s = sensorcomm::status();
  JsonDocument r;
  r["step"] = sensorcomm::stepName(s.step);
  r["failed_at"] = sensorcomm::stepName(s.failedAt);
  r["error"] = s.error;
  r["elapsed_ms"] = s.elapsedMs;
  r["why"] = (const char*)s.why;
  r["sensor_registered"] = s.sensorDone;
  reply(id, r);
}

void mRoomSensorStatus(JsonVariantConst id) {
  const sensorsub::Status s = sensorsub::status();
  JsonDocument r;
  r["registered"] = roomfab::sensorDone();
  r["active"] = s.active;
  r["subscribed"] = s.subscribed;
  if (s.haveValue) {
    r["value_c"] = s.lastCentiC / 100.0;
    r["age_s"] = (millis() - s.lastAtMs) / 1000;
    r["endpoint"] = s.endpoint;
  } else {
    r["value_c"] = nullptr;
  }
  r["reports"] = s.reports;
  r["established"] = s.established;
  r["resubscribes"] = s.resubscribes;
  r["last_error"] = s.lastError;
  if (s.labelOk >= 0) r["label_ok"] = s.labelOk == 1;
  else r["label_ok"] = nullptr;
  reply(id, r);
}

// 温度計の登録を外す（設計 5.2）。Apple Home の登録・機種定義・エアコンの状態には触れない。
// 温度計の側に残る本体の登録は消せない（眠っていて届かないことがあるため頼まない）
void mRoomForget(JsonVariantConst id, JsonObjectConst p) {
  if (!requireConfirm(id, p)) return;
  const sensorcomm::Step st = sensorcomm::status().step;
  if (st != sensorcomm::Step::Idle && st != sensorcomm::Step::Done && st != sensorcomm::Step::Failed) {
    return fail(id, E_FAILED, "busy: 温度計を登録している途中なので外せない（終わってから）");
  }
  if (roomfab::commissionBusy()) {
    return fail(id, E_FAILED, "busy: 本体が Home に登録されている途中です。少し待ってからやり直してください。");
  }
  bool needsReboot = false;
  if (!roomfab::forget(&needsReboot)) {
    return fail(id, E_FAILED, "forget_failed: 温度計の登録の消去に失敗（ログの [ROOM] を見る）");
  }
  JsonDocument r;
  r["forgotten"] = true;
  r["rebooting"] = needsReboot;
  reply(id, r);
  if (needsReboot) {
    acctl::flush();  // 保存待ちの状態の変更を失わない
    rebootSoon();
  }
}

void dispatch(JsonVariantConst id, const char* m, JsonObjectConst p) {
  if (!strcmp(m, "system.info")) return mSystemInfo(id);
  if (!strcmp(m, "system.reboot")) {
    if (!requireConfirm(id, p)) return;
    acctl::flush();  // 保存待ちの状態の変更を失わない
    return replyRebooting(id);
  }
  if (!strcmp(m, "model.begin")) return mModelBegin(id, p);
  if (!strcmp(m, "model.chunk")) return mModelChunk(id, p);
  if (!strcmp(m, "model.commit")) return mModelCommit(id);
  if (!strcmp(m, "model.get")) return mModelGet(id);
  if (!strcmp(m, "model.erase")) return mModelErase(id, p);
  if (!strcmp(m, "ac.get")) return mAcGet(id);
  if (!strcmp(m, "ac.set")) return mAcSet(id, p);
  if (!strcmp(m, "ac.send")) return mAcSend(id);
  if (!strcmp(m, "ac.command")) return mAcCommand(id, p);
  if (!strcmp(m, "ac.reset")) return mAcReset(id, p);
  if (!strcmp(m, "ir.capture.start")) return mIrCaptureStart(id, p);
  if (!strcmp(m, "ir.capture.stop")) return mIrCaptureStop(id);
  if (!strcmp(m, "ir.raw.begin")) return mIrRawBegin(id, p);
  if (!strcmp(m, "ir.raw.chunk")) return mIrRawChunk(id, p);
  if (!strcmp(m, "ir.raw.send")) return mIrRawSend(id);
  if (!strcmp(m, "matter.status")) return mMatterStatus(id);
  if (!strcmp(m, "matter.code")) return mMatterCode(id);
  if (!strcmp(m, "matter.decommission")) return mMatterDecommission(id, p);
  if (!strcmp(m, "matter.regen_code")) return mMatterRegenCode(id, p);
  if (!strcmp(m, "device.erase_all")) return mDeviceEraseAll(id, p);
  if (!strncmp(m, "room.", 5) && !requireMatter(id)) return;  // room.* は Matter が動いているときだけ
  if (!strcmp(m, "room.get")) return mRoomGet(id);
  if (!strcmp(m, "room.set")) return mRoomSet(id, p);
  if (!strcmp(m, "room.discover")) return mRoomDiscover(id, p);
  if (!strcmp(m, "room.discovered")) return mRoomDiscovered(id);
  if (!strcmp(m, "room.commission")) return mRoomCommission(id, p);
  if (!strcmp(m, "room.commission_status")) return mRoomCommissionStatus(id);
  if (!strcmp(m, "room.sensor_status")) return mRoomSensorStatus(id);
  if (!strcmp(m, "room.forget")) return mRoomForget(id, p);
  fail(id, E_METHOD, m);
}

}  // namespace

void notify(const char* method, JsonDocument& params) {
  if (params.overflowed()) {
    Serial.printf("[RPC] notify %s: 組み立てのメモリが足りない（送らない）\n", method);
    return;
  }
  // 1 行の組み立ては app/notify_line（PC の試験で確かめる）。params は別の文字列に書いてからつなぐ
  sendLine(notifyline::build(method, params));
}

void setModelInfo(bool present, const char* name, uint32_t crc32) {
  g_modelPresent = present;
  g_modelName = (present && name) ? name : "";
  g_modelCrc = crc32;
}

void handle(const char* line) {
  JsonDocument req;
  if (deserializeJson(req, line)) {
    fail(JsonVariantConst(), E_PARSE, "JSON として読めない");
    return;
  }
  JsonVariantConst id = req["id"];
  const char* m = req["method"] | (const char*)nullptr;
  if (!m) {
    fail(id, E_INVALID, "method がない");
    return;
  }
  JsonDocument empty;
  JsonObjectConst p = req["params"].is<JsonObjectConst>() ? req["params"].as<JsonObjectConst>()
                                                            : empty.to<JsonObject>();
  dispatch(id, m, p);
}

void poll() {
  while (Serial.available()) {
    const int c = Serial.read();
    if (c < 0) break;
    if (c == '\r') continue;
    if (c == '\n') {
      g_line[g_len] = 0;
      if (g_len > 0 && g_line[0] == '{') {
        if (g_overflow) fail(JsonVariantConst(), E_TOO_LONG, "line too long (max 2048 bytes)");
        else handle(g_line);
      }
      g_len = 0;
      g_overflow = false;
    } else if (g_len < LINE_CAP) {
      g_line[g_len++] = (char)c;
    } else {
      g_overflow = true;  // 改行が来るまで読み捨てる
    }
  }
}

}  // namespace rpc
