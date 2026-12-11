// sensor_subscribe.cpp — 関門 C4：温度計の MeasuredValue を購読する（説明は sensor_subscribe.h）
#include "sensor_subscribe.h"

#include <Arduino.h>
#include <app-common/zap-generated/cluster-objects.h>
#include <app/AttributePathParams.h>
#include <app/CASESessionManager.h>
#include <app/InteractionModelEngine.h>
#include <app/OperationalSessionSetup.h>
#include <controller/InvokeInteraction.h>
#include <app/ReadClient.h>
#include <app/ReadPrepareParams.h>
#include <app/data-model/Decode.h>
#include <app/data-model/Nullable.h>
#include <app/server/Server.h>
#include <platform/CHIPDeviceLayer.h>
#include <stdarg.h>
#include <string.h>

#include "../../build_config.h"
#include "../app/room_temp.h"
#include "../matter/matter_app.h"
#include "room_fabric.h"

namespace sensorsub {

namespace {

using namespace chip;
using namespace chip::app;

constexpr ClusterId TEMP_CLUSTER = 0x0402;
constexpr AttributeId MEASURED_VALUE = 0x0000;
constexpr uint16_t MIN_INTERVAL_S = 5;
constexpr uint16_t MAX_INTERVAL_S = 300;   // 変化がなくても 5 分ごとには届く（温度計が延ばすこともある）
constexpr uint32_t BOOT_WAIT_MS = 15000;   // 起動直後は Home の購読を先に張らせる
constexpr uint32_t RESTART_MS = 30000;     // 購読が終わったら、これだけあけて始め直す
constexpr uint32_t CHECK_MS = 5000;        // 始められるかを見る間隔
// 張り直しの間隔の上限。CHIP の既定はフィボナッチで最長約 1.5 時間まで延び、12/3 の途切れでは
// 14 分おきになって戻りが遅れた（D-029）。温度計は届かないあいだ何も受け取らないので、短くしても負担はない
constexpr uint32_t RESUB_MAX_MS = 60000;

portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;
volatile bool g_active = false;
volatile bool g_subscribed = false;
volatile bool g_pending = false;   // 新しい値が届いた（loop で roomtemp に入れる）
volatile int16_t g_pendingCenti = 0;
volatile bool g_haveValue = false;
volatile int16_t g_lastCenti = 0;
volatile uint32_t g_lastAtMs = 0;
volatile uint16_t g_endpoint = 0;
volatile uint32_t g_reports = 0, g_established = 0, g_resubs = 0;
volatile int32_t g_lastError = 0;
uint32_t g_nextStartMs = BOOT_WAIT_MS;
uint32_t g_lastCheckMs = 0;

ReadClient* g_client = nullptr;  // CHIP のタスクだけが触る
constexpr ClusterId FABRICS_CLUSTER = 0x003E;  // Operational Credentials
constexpr AttributeId FABRICS_ATTR = 0x0001;    // Fabrics（Label を含む）
AttributePathParams g_paths[2] = {
    AttributePathParams(TEMP_CLUSTER, MEASURED_VALUE),           // エンドポイントは問わない
    AttributePathParams(kRootEndpointId, FABRICS_CLUSTER, FABRICS_ATTR),
};

// CHIP のタスクから loop へ渡すログ
constexpr int LOG_N = 8;
char g_log[LOG_N][112];
volatile uint8_t g_logHead = 0, g_logTail = 0;

void note(const char* fmt, ...) {
  char buf[112];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  portENTER_CRITICAL(&g_mux);
  const uint8_t next = (uint8_t)((g_logHead + 1) % LOG_N);
  if (next != g_logTail) {
    memcpy(g_log[g_logHead], buf, sizeof(buf));
    g_logHead = next;
  }
  portEXIT_CRITICAL(&g_mux);
}

// 温度計の「接続済みのサービス」に出す名前：自分のファブリックの Label を UpdateFabricLabel で付ける（D-026）。
// 温度計の Fabrics（0x003E/0x0001、自分のファブリックの分だけ返る）も購読し、Label が違うときだけ送る。
// 温度計は眠る機器で、UpdateFabricLabel の応答が戻らず時間切れ（0x32）になることがあるため、
// 応答ではなく購読で届く実際の Label で確かめる
volatile bool g_labelBusy = false;
volatile int8_t g_labelOk = -1;  // -1：まだ分からない、0：違う、1：付いている

void labelConnected(void*, Messaging::ExchangeManager& em, const SessionHandle& session) {
  using namespace chip::app::Clusters::OperationalCredentials;
  Commands::UpdateFabricLabel::Type req;
  req.label = CharSpan::fromCharString(ROOM_FABRIC_LABEL);
  const CHIP_ERROR e = Controller::InvokeCommandRequest(
      &em, session, kRootEndpointId, req,
      [](const ConcreteCommandPath&, const StatusIB&, const Commands::NOCResponse::DecodableType& r) {
        g_labelBusy = false;
        if (r.statusCode != NodeOperationalCertStatusEnum::kOk)
          note("[TEMP] 温度計に名前を付けられない（status=%u）", (unsigned)r.statusCode);
      },
      [](CHIP_ERROR err) {
        g_labelBusy = false;  // 時間切れでも温度計には届いていることがある。結果は Fabrics の購読で分かる
        note("[TEMP] 名前の応答がない err=0x%lx（届いたかは購読で確かめる）", (unsigned long)err.AsInteger());
      });
  if (e != CHIP_NO_ERROR) {
    g_labelBusy = false;
    note("[TEMP] 名前を送れない err=0x%lx", (unsigned long)e.AsInteger());
  }
}

void labelFailed(void*, const ScopedNodeId&, CHIP_ERROR err) {
  g_labelBusy = false;
  note("[TEMP] 名前を付けるための接続に失敗 err=0x%lx", (unsigned long)err.AsInteger());
}

Callback::Callback<OnDeviceConnected> g_labelOnConnected(labelConnected, nullptr);
Callback::Callback<OnDeviceConnectionFailure> g_labelOnFailed(labelFailed, nullptr);

void labelOnChip(intptr_t) {
  if (!g_client || !roomfab::ready()) {  // 積んだあとに購読をやめた（stop）
    g_labelBusy = false;
    return;
  }
  note("[TEMP] 温度計の「接続済みのサービス」の名前を「%s」にする", ROOM_FABRIC_LABEL);
  chip::Server::GetInstance().GetCASESessionManager()->FindOrEstablishSession(
      ScopedNodeId(roomfab::SENSOR_NODE_ID, roomfab::index()), &g_labelOnConnected, &g_labelOnFailed);
}

// 購読で届いた Fabrics（自分のファブリックの分）の Label を確かめ、違えば付ける
void checkFabrics(TLV::TLVReader& data) {
  using namespace chip::app::Clusters::OperationalCredentials;
  DataModel::DecodableList<Structs::FabricDescriptorStruct::DecodableType> list;
  if (DataModel::Decode(data, list) != CHIP_NO_ERROR) return;
  bool ok = false;
  auto it = list.begin();
  while (it.Next()) {
    const auto& f = it.GetValue();
    if (f.label.size() == strlen(ROOM_FABRIC_LABEL) && memcmp(f.label.data(), ROOM_FABRIC_LABEL, f.label.size()) == 0) ok = true;
  }
  if (it.GetStatus() != CHIP_NO_ERROR) return;
  const int8_t before = g_labelOk;
  g_labelOk = ok ? 1 : 0;
  if (ok && before != 1) note("[TEMP] 温度計の「接続済みのサービス」の名前は「%s」", ROOM_FABRIC_LABEL);
  if (!ok && !g_labelBusy) {
    g_labelBusy = true;
    chip::DeviceLayer::PlatformMgr().ScheduleWork(labelOnChip, 0);
  }
}

class Cb : public ReadClient::Callback {
 public:
  void OnAttributeData(const ConcreteDataAttributePath& path, TLV::TLVReader* data, const StatusIB& status) override {
    if (path.mClusterId == FABRICS_CLUSTER && path.mAttributeId == FABRICS_ATTR) {
      if (status.IsSuccess() && data) checkFabrics(*data);
      return;
    }
    if (path.mClusterId != TEMP_CLUSTER || path.mAttributeId != MEASURED_VALUE) return;
    if (!status.IsSuccess() || !data) {
      note("[TEMP] 温度計が値を返さない（ep=%u）", (unsigned)path.mEndpointId);
      return;
    }
    DataModel::Nullable<int16_t> v;
    if (DataModel::Decode(*data, v) != CHIP_NO_ERROR) {
      note("[TEMP] 値が読めない（ep=%u）", (unsigned)path.mEndpointId);
      return;
    }
    if (v.IsNull()) {
      note("[TEMP] 温度計の値が null（ep=%u）", (unsigned)path.mEndpointId);
      return;
    }
    portENTER_CRITICAL(&g_mux);
    g_pendingCenti = v.Value();
    g_pending = true;
    g_endpoint = path.mEndpointId;
    g_reports = g_reports + 1;
    portEXIT_CRITICAL(&g_mux);
  }
  void OnSubscriptionEstablished(SubscriptionId id) override {
    g_subscribed = true;
    g_established = g_established + 1;
    uint16_t minS = 0, maxS = 0;
    unsigned long liveS = 0;
    if (g_client) {
      g_client->GetReportingIntervals(minS, maxS);  // 温度計が決めた間隔
      const auto t = g_client->GetSubscriptionTimeout();
      if (t.HasValue()) liveS = (unsigned long)(t.Value().count() / 1000);
    }
    note("[TEMP] 温度計の購読を張った（id=0x%08lx、%u〜%u 秒、%lu 秒届かなければ切れたとみなす）", (unsigned long)id,
         minS, maxS, liveS);
  }
  CHIP_ERROR OnResubscriptionNeeded(ReadClient* client, CHIP_ERROR cause) override {
    g_subscribed = false;
    g_resubs = g_resubs + 1;
    g_lastError = (int32_t)cause.AsInteger();
    // CHIP の既定（フィボナッチで延びる）の間隔を、RESUB_MAX_MS で頭打ちにする。
    // CASE は毎回張り直しを許す（今のセッションが生きていれば CASESessionManager がそれを使う）
    uint32_t waitMs = client->ComputeTimeTillNextSubscription();
    if (waitMs > RESUB_MAX_MS) waitMs = RESUB_MAX_MS;
    note("[TEMP] 購読が切れた（err=0x%lx）。%lu 秒後に張り直す", (unsigned long)cause.AsInteger(),
         (unsigned long)(waitMs / 1000));
    return client->ScheduleResubscription(waitMs, NullOptional, true);
  }
  void OnError(CHIP_ERROR err) override {
    g_lastError = (int32_t)err.AsInteger();
    note("[TEMP] 購読の誤り err=0x%lx", (unsigned long)err.AsInteger());
  }
  void OnDone(ReadClient* client) override {
    Platform::Delete(client);
    if (client == g_client) g_client = nullptr;
    g_subscribed = false;
    g_active = false;
    note("[TEMP] 購読が終わった。%lu 秒後に始め直す", (unsigned long)(RESTART_MS / 1000));
  }
};
Cb g_cb;

void startOnChip(intptr_t) {
  if (g_client || !g_active) return;  // g_active が落ちていれば、積んだあとに stop された
  CHIP_ERROR e = roomfab::ensure();
  if (e != CHIP_NO_ERROR) {
    note("[TEMP] 自分のファブリックを読めない：%s err=0x%lx", roomfab::lastOp(), (unsigned long)e.AsInteger());
    g_active = false;
    return;
  }
  g_client = Platform::New<ReadClient>(InteractionModelEngine::GetInstance(), &chip::Server::GetInstance().GetExchangeManager(),
                                       g_cb, ReadClient::InteractionType::Subscribe);
  if (!g_client) {
    note("[TEMP] ReadClient を作れない（メモリ）");
    g_active = false;
    return;
  }
  ReadPrepareParams params;
  params.mpAttributePathParamsList = g_paths;
  params.mAttributePathParamsListSize = 2;
  params.mIsFabricFiltered = true;  // Fabrics は自分のファブリックの分だけ
  params.mMinIntervalFloorSeconds = MIN_INTERVAL_S;
  params.mMaxIntervalCeilingSeconds = MAX_INTERVAL_S;
  params.mKeepSubscriptions = false;
  e = g_client->SendAutoResubscribeRequest(ScopedNodeId(roomfab::SENSOR_NODE_ID, roomfab::index()), std::move(params));
  if (e != CHIP_NO_ERROR) {
    note("[TEMP] 購読を始められない err=0x%lx", (unsigned long)e.AsInteger());
    Platform::Delete(g_client);
    g_client = nullptr;
    g_active = false;
    return;
  }
  note("[TEMP] 温度計の購読を始める（CASE → MeasuredValue）");
}

uint32_t g_seenThreadLost = 0;
void triggerOnChip(intptr_t) {
  if (g_client && g_client->TriggerResubscribeIfScheduled("Thread reconnected"))
    note("[TEMP] Thread がつながり直したので、すぐ張り直す");
}
}  // namespace

Status status() {
  Status s;
  portENTER_CRITICAL(&g_mux);
  s.active = g_active;
  s.subscribed = g_subscribed;
  s.haveValue = g_haveValue;
  s.lastCentiC = g_lastCenti;
  s.lastAtMs = g_lastAtMs;
  s.endpoint = g_endpoint;
  s.reports = g_reports;
  s.established = g_established;
  s.resubscribes = g_resubs;
  s.lastError = g_lastError;
  s.labelOk = g_labelOk;
  portEXIT_CRITICAL(&g_mux);
  return s;
}

void stop() {
  chip::DeviceLayer::PlatformMgr().LockChipStack();
  const bool had = g_client != nullptr;
  if (g_client) {
    // OnDone の前に消した ReadClient には OnDone が来ない（ReadClient.h）。張り直しの予約も一緒に消える
    Platform::Delete(g_client);
    g_client = nullptr;
  }
  g_labelBusy = false;
  portENTER_CRITICAL(&g_mux);
  g_active = false;  // 積んである startOnChip はこれを見てやめる
  g_subscribed = false;
  g_pending = false;  // 届いていた値は室温に入れない
  g_haveValue = false;
  g_labelOk = -1;
  portEXIT_CRITICAL(&g_mux);
  chip::DeviceLayer::PlatformMgr().UnlockChipStack();
  g_nextStartMs = millis() + RESTART_MS;
  if (had) Serial.println("[TEMP] 温度計の購読をやめた");
}

void poll() {
  while (g_logTail != g_logHead) {
    char line[112];
    portENTER_CRITICAL(&g_mux);
    memcpy(line, g_log[g_logTail], sizeof(line));
    g_logTail = (uint8_t)((g_logTail + 1) % LOG_N);
    portEXIT_CRITICAL(&g_mux);
    Serial.println(line);
  }
  if (g_pending) {
    portENTER_CRITICAL(&g_mux);
    const int16_t c = g_pendingCenti;
    g_pending = false;
    const bool changed = !g_haveValue || c != g_lastCenti;
    g_lastCenti = c;
    g_haveValue = true;
    g_lastAtMs = millis();
    portEXIT_CRITICAL(&g_mux);
    if (!roomtemp::submit(roomtemp::Source::MatterBinding, c, millis()))  // 室温としてありえない値は捨てる
      Serial.printf("[ROOM] 範囲外の値を捨てた %d（%s）\n", c, roomtemp::sourceName(roomtemp::Source::MatterBinding));
    if (changed) Serial.printf("[TEMP] 温度計 %.2f℃（ep=%u）\n", c / 100.0, (unsigned)g_endpoint);
  }
  const uint32_t now = millis();
  if (now - g_lastCheckMs < CHECK_MS) return;
  g_lastCheckMs = now;
  // 温度計を登録していない本体では、Matter の状態も読まない（購読を持っていなければ、することがない）
  if (!g_active && !roomfab::sensorDone()) return;
  const matterapp::Status ms = matterapp::status();
  // Thread がつながり直したら（切れた回数が増えていてつながっている）、待っている張り直しをすぐ行う
  if (ms.thread && ms.threadLost != g_seenThreadLost) {
    g_seenThreadLost = ms.threadLost;
    if (g_active && !g_subscribed) chip::DeviceLayer::PlatformMgr().ScheduleWork(triggerOnChip, 0);
  }
  if (g_active || !roomfab::sensorDone()) return;
  if ((int32_t)(now - g_nextStartMs) < 0) return;
  if (!ms.thread) return;
  g_active = true;
  g_nextStartMs = now + RESTART_MS;  // OnDone で終わったときは、これより前には始め直さない
  chip::DeviceLayer::PlatformMgr().ScheduleWork(startOnChip, 0);
}

}  // namespace sensorsub
