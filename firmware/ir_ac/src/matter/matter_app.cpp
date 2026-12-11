// matter_app.cpp — Matter（説明は matter_app.h）
//
// 前提（今のファームから受け継ぐ注意点。設計 4.4）：
//   ・C6 では Matter.selectNetwork(MATTER_NETWORK_THREAD) をエンドポイントを作る前に呼ぶ
//   ・室温（LocalTemperature）を null にすると Home が「応答なし」にする → roomtemp::centiC()（25.00℃）を出し続ける
//   ・最初の登録では BLE を止めない（登録完了の直後に落ちた）。登録済みを NVS に印として残し、次の起動で解放する
//   ・Matter のコールバックの中では USB に書かない・送信しない（印を立てるだけ）
//   ・Arduino の MatterEndPoint::attributeChangeCB は値を書き込む前（PRE_UPDATE）に呼ばれるので、属性は loop で読む
//   ・Home からの変更は 600 ms まとめてから送る
// ペアリングコードは commissionable が持つ。ここではコードをどこにも出さない。
#include "matter_app.h"

#include "../../build_config.h"

#include <Arduino.h>
#include <Matter.h>
#include <app/InteractionModelEngine.h>
#include <app/ReadHandler.h>
#include <app/server/Server.h>
#include <esp_matter.h>
#include <nvs.h>
#include <platform/CHIPDeviceLayer.h>

#include "esp_openthread.h"
#include "esp_openthread_lock.h"
#include <openthread/link.h>
#include <openthread/thread.h>
#include <openthread/thread_ftd.h>

#include <string>
#include <variant>

#include "../ac/ac_controller.h"
#include "../app/home_fabric.h"
#include "../app/matter_map.h"
#include "../app/room_temp.h"
#include "../room/room_fabric.h"
#include "commissionable.h"
#include "device_info.h"

namespace matterapp {

namespace {

using mattermap::kFanAuto;
using mattermap::kFanLow;
using mattermap::kSysAuto;
using mattermap::kSysCool;
using mattermap::kSysDry;
using mattermap::kSysFanOnly;
using mattermap::kSysHeat;
using mattermap::kSysOff;

// クラスタ・属性 ID（Matter 仕様）
constexpr uint32_t CL_ONOFF = 0x0006, CL_TSTAT = 0x0201, CL_FAN = 0x0202;
constexpr uint32_t AT_ONOFF = 0x0000;
constexpr uint32_t AT_LOCAL_TEMP = 0x0000, AT_COOL_SP = 0x0011, AT_HEAT_SP = 0x0012, AT_SYS_MODE = 0x001C;
constexpr uint32_t AT_ABS_MIN_HEAT = 0x0003, AT_ABS_MAX_HEAT = 0x0004, AT_ABS_MIN_COOL = 0x0005, AT_ABS_MAX_COOL = 0x0006;
constexpr uint32_t AT_MIN_HEAT = 0x0015, AT_MAX_HEAT = 0x0016, AT_MIN_COOL = 0x0017, AT_MAX_COOL = 0x0018;
constexpr uint32_t AT_FAN_MODE = 0x0000, AT_PCT_SET = 0x0002, AT_PCT_CUR = 0x0003, AT_SPEED_SET = 0x0005,
                   AT_SPEED_CUR = 0x0006;
// ControlSequenceOfOperation
constexpr uint8_t CSO_COOLING_ONLY = 0, CSO_HEATING_ONLY = 2, CSO_COOLING_AND_HEATING = 4;
// FanModeSequence
constexpr uint8_t FMS_OFF_LOW_MED_HIGH = 0, FMS_OFF_LOW_MED_HIGH_AUTO = 2;

// 機種定義の mode の並び（mattermap::Config::mode の添字）と SystemMode
constexpr uint8_t MODE_SYS[5] = {kSysAuto, kSysCool, kSysHeat, kSysDry, kSysFanOnly};

constexpr uint32_t COALESCE_MS = 600;  // Home は 1 回の操作で複数の属性を続けて書く。まとめてから送る
constexpr uint32_t STATUS_POLL_MS = 1000;
constexpr const char* NVS_NS = "irac_mtr";
constexpr const char* NVS_KEY_COMMISSIONED = "cm";

// ---- 登録済みの印（BLE を解放してよいか） ----
bool readCommissionedMark() {
  nvs_handle_t h;
  uint8_t v = 0;
  if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
    nvs_get_u8(h, NVS_KEY_COMMISSIONED, &v);
    nvs_close(h);
  }
  return v == 1;
}

// 書けて確定できたときだけ true（書けないまま再起動すると、印が残って再起動を繰り返す）
bool writeCommissionedMark(bool on) {
  nvs_handle_t h;
  if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return false;
  const bool ok = nvs_set_u8(h, NVS_KEY_COMMISSIONED, on ? 1 : 0) == ESP_OK && nvs_commit(h) == ESP_OK;
  nvs_close(h);
  return ok;
}

// ---- 購読の数（Home は購読が切れて張り直せないと「応答なし」にする） ----
class SubCounter : public chip::app::ReadHandler::ApplicationCallback {
 public:
  volatile uint32_t established = 0, terminated = 0;
  volatile int active = 0;
  void OnSubscriptionEstablished(chip::app::ReadHandler&) override {
    established = established + 1;
    active = active + 1;
  }
  void OnSubscriptionTerminated(chip::app::ReadHandler&) override {
    terminated = terminated + 1;
    if (active > 0) active = active - 1;
  }
};
SubCounter g_subs;

// ArduinoMatter::_init()（ノードを作る）と isStackStarted() は protected なので派生クラスから呼ぶ
struct MatterAccess : public ArduinoMatter {
  static void initNode() { ArduinoMatter::_init(); }
  static bool stackStarted() { return ArduinoMatter::isStackStarted(); }
};

// 属性が無ければ作り、あれば値を入れる（スタックを始める前に呼ぶ）
void putLimit(esp_matter::cluster_t* cl, uint32_t id, esp_matter::attribute_t* (*create)(esp_matter::cluster_t*, int16_t),
              int16_t value) {
  esp_matter::attribute_t* a = esp_matter::attribute::get(cl, id);
  if (!a) {
    create(cl, value);
    return;
  }
  esp_matter_attr_val_t v = esp_matter_int16(value);
  esp_matter::attribute::set_val(a, &v, false);
}

// ---- エアコンのエンドポイント ----
class AcEndpoint : public MatterEndPoint {
 public:
  bool create(const mattermap::Config& cfg, const irdef::State& initial) {
    cfg_ = cfg;
    mem_ = mattermap::seedMemory(cfg, initial);  // 覚えている設定温度（RAM だけ）。起動時の状態と属性の既定から
    MatterAccess::initNode();
    esp_matter::node_t* node = esp_matter::node::get();
    if (!node) return false;
    const mattermap::Attrs a = mattermap::toAttrs(cfg, initial);

    namespace tstat = esp_matter::cluster::thermostat;
    // 冷房・暖房の設定温度のある（temp が使われる）モードだけを Thermostat の機能にする。どちらも無ければ冷房だけ置く
    const bool cool = cfg.coolTemp || !cfg.heatTemp;
    const bool heat = cfg.heatTemp;
    esp_matter::endpoint::room_air_conditioner::config_t ec;
    ec.on_off.on_off = false;
    ec.thermostat.local_temperature = nullable<int16_t>(roomtemp::centiC());  // null にしない
    ec.thermostat.control_sequence_of_operation =
        cool && heat ? CSO_COOLING_AND_HEATING : heat ? CSO_HEATING_ONLY : CSO_COOLING_ONLY;
    ec.thermostat.system_mode = kSysOff;
    ec.thermostat.feature_flags = (cool ? tstat::feature::cooling::get_id() : 0) | (heat ? tstat::feature::heating::get_id() : 0);
    ec.thermostat.features.cooling.occupied_cooling_setpoint = a.coolSp;
    ec.thermostat.features.heating.occupied_heating_setpoint = a.heatSp;
    esp_matter::endpoint_t* ep =
        esp_matter::endpoint::room_air_conditioner::create(node, &ec, esp_matter::ENDPOINT_FLAG_NONE, (void*)this);
    if (!ep) return false;
    setEndPointId(esp_matter::endpoint::get_id(ep));

    // 設定温度の上下限＝そのモードの範囲（定義の ranges、無ければ min／max）
    esp_matter::cluster_t* ts = esp_matter::cluster::get(ep, CL_TSTAT);
    if (!ts) return false;
    if (cfg.coolTemp) {
      putLimit(ts, AT_ABS_MIN_COOL, tstat::attribute::create_abs_min_cool_setpoint_limit, cfg.coolMin);
      putLimit(ts, AT_ABS_MAX_COOL, tstat::attribute::create_abs_max_cool_setpoint_limit, cfg.coolMax);
      putLimit(ts, AT_MIN_COOL, tstat::attribute::create_min_cool_setpoint_limit, cfg.coolMin);
      putLimit(ts, AT_MAX_COOL, tstat::attribute::create_max_cool_setpoint_limit, cfg.coolMax);
    }
    if (cfg.heatTemp) {
      putLimit(ts, AT_ABS_MIN_HEAT, tstat::attribute::create_abs_min_heat_setpoint_limit, cfg.heatMin);
      putLimit(ts, AT_ABS_MAX_HEAT, tstat::attribute::create_abs_max_heat_setpoint_limit, cfg.heatMax);
      putLimit(ts, AT_MIN_HEAT, tstat::attribute::create_min_heat_setpoint_limit, cfg.heatMin);
      putLimit(ts, AT_MAX_HEAT, tstat::attribute::create_max_heat_setpoint_limit, cfg.heatMax);
    }

    // 風量：auto があれば FanMode に Auto を出す。数字の値の数を段数（SpeedMax）にする
    namespace fanc = esp_matter::cluster::fan_control;
    fanc::config_t fc;
    fc.fan_mode = cfg.fanAuto ? kFanAuto : kFanLow;
    fc.fan_mode_sequence = cfg.fanAuto ? FMS_OFF_LOW_MED_HIGH_AUTO : FMS_OFF_LOW_MED_HIGH;
    esp_matter::cluster_t* fan = fanc::create(ep, &fc, esp_matter::CLUSTER_FLAG_SERVER);
    if (!fan) return false;
    if (cfg.fanAuto) fanc::feature::fan_auto::add(fan);
    speeds_ = cfg.speeds.size() > 100 ? 100 : (uint8_t)cfg.speeds.size();
    if (speeds_ > 0) {
      fanc::feature::multi_speed::config_t ms;
      ms.speed_max = speeds_;
      fanc::feature::multi_speed::add(fan, &ms);
    }
    return true;
  }

  void setLoopTask(TaskHandle_t t) { loopTask_ = t; }

  // Home からの書き込みは Matter のタスクから呼ばれる。値はまだ書き込まれていない。印だけ立てる。
  // 自分（loop のタスク）が push で書いた属性の通知は、同じタスクの中で同期して呼ばれるので、タスクで見分けて無視する
  // （全体の印で無視すると、push の途中に届いた Home の書き込みまで捨ててしまう）
  // 定義に無いモード（SystemMode）と、auto の無い機種の FanMode の Auto は、ここで断る（書き込みは失敗になる）
  bool attributeChangeCB(uint16_t, uint32_t cluster, uint32_t attr, esp_matter_attr_val_t* val) override {
    if (loopTask_ && xTaskGetCurrentTaskHandle() == loopTask_) return true;
    uint8_t bit = 0;
    if (cluster == CL_ONOFF && attr == AT_ONOFF) {
      bit = CH_ONOFF;
    } else if (cluster == CL_TSTAT && attr == AT_SYS_MODE) {
      if (val && !modeAllowed(val->val.u8)) return false;
      bit = CH_MODE;
    } else if (cluster == CL_TSTAT && attr == AT_COOL_SP) {
      bit = CH_COOL_SP;
    } else if (cluster == CL_TSTAT && attr == AT_HEAT_SP) {
      bit = CH_HEAT_SP;
    } else if (cluster == CL_FAN && attr == AT_FAN_MODE) {
      if (val && val->val.u8 == kFanAuto && !cfg_.fanAuto) return false;
      bit = CH_FAN_MODE;
    } else if (cluster == CL_FAN && (attr == AT_PCT_SET || attr == AT_SPEED_SET)) {
      bit = CH_FAN_PCT;
    } else {
      return true;
    }
    portENTER_CRITICAL(&mux_);
    changes_ |= bit;
    if (bit == CH_FAN_MODE) changes_ &= (uint8_t)~CH_FAN_PCT;  // 風量は最後に書かれたほうに従う
    if (bit == CH_FAN_PCT) changes_ &= (uint8_t)~CH_FAN_MODE;
    events_++;
    lastChangeMs_ = millis();
    portEXIT_CRITICAL(&mux_);
    return true;
  }

  // loop：Home からの変更がそろったら、書かれた項目だけを HomeWrite にして送る
  void loop() {
    portENTER_CRITICAL(&mux_);
    const uint8_t ch = changes_;
    const bool ready = ch && millis() - lastChangeMs_ >= COALESCE_MS;
    if (ready) changes_ = 0;
    portEXIT_CRITICAL(&mux_);
    if (!ready) return;

    mattermap::HomeWrite w;
    esp_matter_attr_val_t v;
    if ((ch & CH_ONOFF) && read(CL_ONOFF, AT_ONOFF, &v)) {
      w.hasOnOff = true;
      w.on = v.val.b;
    }
    if ((ch & CH_MODE) && read(CL_TSTAT, AT_SYS_MODE, &v)) {
      w.hasMode = true;
      w.systemMode = v.val.u8;
    }
    if ((ch & CH_COOL_SP) && read(CL_TSTAT, AT_COOL_SP, &v)) {
      w.hasCoolSp = true;
      w.coolSp = v.val.i16;
    }
    if ((ch & CH_HEAT_SP) && read(CL_TSTAT, AT_HEAT_SP, &v)) {
      w.hasHeatSp = true;
      w.heatSp = v.val.i16;
    }
    // モードだけが書かれたときは、行き先のモードの設定温度の属性を読んで使う（前のモードの温度で送らない）
    switch (mattermap::setpointToRead(cfg_, w)) {
      case mattermap::kReadCoolSp:
        if (read(CL_TSTAT, AT_COOL_SP, &v)) {
          w.hasCoolSp = true;
          w.coolSp = v.val.i16;
        }
        break;
      case mattermap::kReadHeatSp:
        if (read(CL_TSTAT, AT_HEAT_SP, &v)) {
          w.hasHeatSp = true;
          w.heatSp = v.val.i16;
        }
        break;
      case mattermap::kReadNone:
        break;
    }
    if ((ch & CH_FAN_MODE) && read(CL_FAN, AT_FAN_MODE, &v)) {
      w.hasFanMode = true;
      w.fanMode = v.val.u8;
    } else if ((ch & CH_FAN_PCT) && speeds_ > 0 && read(CL_FAN, AT_PCT_SET, &v)) {
      // % を自動／段に（auto があればいちばん下の区間が自動。null は 0xFF、0 は「風を止める」でエアコンにはないので無視）
      mattermap::setFanFromPercent(cfg_, v.val.u8, w);
    }
    Serial.printf("[HOME] onoff=%d mode=%d cool=%d heat=%d fan_mode=%d speed=%d\n", w.hasOnOff ? (int)w.on : -1,
                  w.hasMode ? (int)w.systemMode : -1, w.hasCoolSp ? (int)w.coolSp : -1, w.hasHeatSp ? (int)w.heatSp : -1,
                  w.hasFanMode ? (int)w.fanMode : -1, w.hasSpeed ? (int)w.speed : -1);
    // モードを切り替えるとき Home は前のモードの温度を書いてくる。行き先のモードで前に使った温度に直す
    // （上の行は Home が書いた値のまま。差し替えたときだけ次の行を出す）
    const mattermap::HomeWrite raw = w;
    mattermap::useRemembered(cfg_, acctl::state(), mem_, w);
    if (w.hasCoolSp && (!raw.hasCoolSp || raw.coolSp != w.coolSp))
      Serial.printf("[HOME] 記憶の温度を使う cool %d→%d\n", raw.hasCoolSp ? (int)raw.coolSp : -1, (int)w.coolSp);
    if (w.hasHeatSp && (!raw.hasHeatSp || raw.heatSp != w.heatSp))
      Serial.printf("[HOME] 記憶の温度を使う heat %d→%d\n", raw.hasHeatSp ? (int)raw.heatSp : -1, (int)w.heatSp);
    const irdef::State chg = mattermap::toChange(cfg_, acctl::state(), w);
    irdef::Error err;
    // 変わったら送る。listener が属性を丸めた値に揃える
    if (!acctl::apply(chg, acctl::Source::Home, false, err)) {
      Serial.printf("[HOME] 送れない %s: %s\n", err.code.c_str(), err.message.c_str());
      push(acctl::state());  // Home の表示を今の状態に戻す
    }
  }

  // 状態を属性に書く（自分で書いた変更はコールバックで無視する）
  void push(const irdef::State& s) {
    const mattermap::Attrs a = mattermap::toAttrs(cfg_, s);
    esp_matter_attr_val_t v = esp_matter_bool(a.on);
    update(CL_ONOFF, AT_ONOFF, &v);
    v = esp_matter_enum8(a.systemMode);
    update(CL_TSTAT, AT_SYS_MODE, &v);
    // 設定温度は今のモードのものだけ書く（ほかのモードの値は toAttrs の既定なので書かない）
    auto mode = s.find("mode");
    const std::string* m = mode == s.end() ? nullptr : std::get_if<std::string>(&mode->second);
    if (m && *m == "cool" && cfg_.coolTemp) {
      v = esp_matter_int16(a.coolSp);
      update(CL_TSTAT, AT_COOL_SP, &v);
    } else if (m && *m == "heat" && cfg_.heatTemp) {
      v = esp_matter_int16(a.heatSp);
      update(CL_TSTAT, AT_HEAT_SP, &v);
    }
    // 自動のときは FanMode Auto と、% は自動の区間の中の値（Home のつまみがいちばん下に戻る）。
    // SpeedSetting は null（段の指定なし）、SpeedCurrent は 0（実際の段は分からない）。
    // quiet など数字でない値は 1 段として見せる（toAttrs）
    const bool autoFan = a.fanMode == kFanAuto;
    v = esp_matter_enum8(a.fanMode);
    update(CL_FAN, AT_FAN_MODE, &v);
    if (!autoFan || speeds_ > 0) {
      const uint8_t pct = speeds_ > 0 ? mattermap::percentOf(cfg_, a) : 100;
      v = esp_matter_nullable_uint8(nullable<uint8_t>(pct));
      update(CL_FAN, AT_PCT_SET, &v);
      v = esp_matter_uint8(pct);
      update(CL_FAN, AT_PCT_CUR, &v);
    }
    if (speeds_ > 0) {
      v = esp_matter_nullable_uint8(autoFan ? nullable<uint8_t>() : nullable<uint8_t>(a.speed));
      update(CL_FAN, AT_SPEED_SET, &v);
      v = esp_matter_uint8(a.speed);
      update(CL_FAN, AT_SPEED_CUR, &v);
    }
    v = esp_matter_nullable_int16(nullable<int16_t>(roomtemp::centiC()));  // 室温は null にしない
    update(CL_TSTAT, AT_LOCAL_TEMP, &v);
  }

  // 室温だけを書き直す（roomtemp の listener から。loop のタスク）
  void pushLocalTemp(int16_t centiC) {
    esp_matter_attr_val_t v = esp_matter_nullable_int16(nullable<int16_t>(centiC));
    update(CL_TSTAT, AT_LOCAL_TEMP, &v);
  }

  uint32_t events() const { return events_; }
  // 状態が変わった（Home・リモコン・RPC・復元）：そのモードの設定温度を覚える。loop のタスクから呼ぶ
  void remember(const irdef::State& s) { mattermap::remember(cfg_, s, mem_); }

 private:
  bool modeAllowed(uint8_t sm) const {
    if (sm == kSysOff) return true;
    for (int i = 0; i < 5; i++)
      if (MODE_SYS[i] == sm && cfg_.mode[i]) return true;
    return false;
  }
  bool read(uint32_t cl, uint32_t at, esp_matter_attr_val_t* v) {
    memset(v, 0, sizeof(*v));
    return getAttributeVal(cl, at, v);
  }
  void update(uint32_t cl, uint32_t at, esp_matter_attr_val_t* v) {
    if (!updateAttributeVal(cl, at, v)) updateErrors_++;
  }

  static constexpr uint8_t CH_ONOFF = 1, CH_MODE = 2, CH_COOL_SP = 4, CH_HEAT_SP = 8, CH_FAN_MODE = 16, CH_FAN_PCT = 32;
  mattermap::Config cfg_;  // create のあとは変えない（コールバックからも読む）
  mattermap::SetpointMemory mem_;  // loop のタスクだけが読み書きする（コールバックでは触らない）
  uint8_t speeds_ = 0;
  portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;  // changes_・lastChangeMs_・events_ を守る
  TaskHandle_t loopTask_ = nullptr;
  uint8_t changes_ = 0;
  uint32_t lastChangeMs_ = 0;
  uint32_t events_ = 0;
  uint32_t updateErrors_ = 0;
};

AcEndpoint g_ac;
bool g_started = false;
// Home に登録済みか（本体専用のファブリックを除く）。loop が 1 秒ごとに更新し、status() が返す（loop 以外から毎回排他を取らない）
bool g_home = false;
bool g_commissioned = false, g_thread = false, g_firstPoll = true;
uint32_t g_lastPollMs = 0, g_threadLost = 0;
uint32_t g_subsEst = 0, g_subsTerm = 0;
bool g_routerPolicyDone = false;

// FabricTable を数えて Home に登録済みかを返す。*any には「FabricTable が空でない」（本体専用のものを含む）を入れる。
// locked は、呼び手がすでに CHIP の排他を持っているか。温度計を登録したことのない本体（roomfab::registered() が false）は
// 排他を取らず Matter.isDeviceCommissioned() と同じ値を返す（FabricCount を排他なしで読む今までと同じ）
bool readHome(bool locked, bool* any) {
  if (!roomfab::registered()) {
    const bool c = Matter.isDeviceCommissioned();
    if (any) *any = c;
    return c;
  }
  uint8_t idx[CHIP_CONFIG_MAX_FABRICS];
  size_t n = 0;
  bool haveOwn = false;
  chip::FabricIndex own = chip::kUndefinedFabricIndex;
  if (!locked) chip::DeviceLayer::PlatformMgr().LockChipStack();
  for (const chip::FabricInfo& fi : chip::Server::GetInstance().GetFabricTable()) {
    if (n < sizeof(idx)) idx[n++] = fi.GetFabricIndex();
  }
  haveOwn = roomfab::locate(&own);
  if (!locked) chip::DeviceLayer::PlatformMgr().UnlockChipStack();
  if (any) *any = n > 0;
  return homefabric::anyHome(idx, n, haveOwn, own);
}

// acctl の listener。acctl::apply／poll／resetState の中、つまり loop のタスクから呼ばれる（Matter のコールバックではない）
void onStateChanged(const irdef::State& s, acctl::Source) {
  if (!g_started) return;
  g_ac.remember(s);
  g_ac.push(s);
}

// roomtemp の listener。値か出どころが変わったときだけ、roomtemp::submit／poll／reset の中、
// つまり loop のタスクから呼ばれる（温度計の値は sensorsub が loop で submit する）
void onRoomTempChanged(const roomtemp::Reading& r) {
  Serial.printf("[ROOM] %.2f℃ （%s）\n", r.centiC / 100.0, roomtemp::sourceName(r.src));
  if (g_started) g_ac.pushLocalTemp(r.centiC);
}

// Thread の子のまま動かす（ルーターにならない。v1 D-023）
void applyRouterPolicy() {
  otInstance* ins = esp_openthread_get_instance();
  if (!ins) return;
  esp_openthread_lock_acquire(portMAX_DELAY);
  otThreadSetRouterEligible(ins, false);
  esp_openthread_lock_release();
}

const char* roleName() {
  otInstance* ins = esp_openthread_get_instance();
  if (!ins) return "none";
  return otThreadDeviceRoleToString(otThreadGetDeviceRole(ins));
}

}  // namespace

bool begin(const irdef::Model& m) {
  mattermap::Config cfg;
  irdef::Error err;
  if (!mattermap::buildConfig(m, cfg, err)) {
    Serial.printf("[MTR] 機種定義を Matter に対応させられない（%s: %s）。Matter は始めない\n", err.code.c_str(),
                  err.message.c_str());
    return false;
  }
  Matter.selectNetwork(MATTER_NETWORK_THREAD);  // エンドポイントより先（v1 D-005）
  if (!g_ac.create(cfg, acctl::state())) {
    Serial.println("[MTR] Room Air Conditioner のエンドポイントを作れない。Matter は始めない");
    return false;
  }
  Serial.printf("[MTR] Room Air Conditioner endpoint=%u modes=%d%d%d%d%d cool=%d heat=%d fan_auto=%d speeds=%u\n",
                (unsigned)g_ac.getEndPointId(), cfg.mode[0], cfg.mode[1], cfg.mode[2], cfg.mode[3], cfg.mode[4],
                cfg.coolTemp, cfg.heatTemp, cfg.fanAuto, (unsigned)cfg.speeds.size());

  const bool mark = readCommissionedMark();
  if (!mark) Matter.setBLEMemoryReleaseEnabled(false);  // 最初の登録では BLE を止めない（v1 D-040）
  Matter.begin();
  if (!MatterAccess::stackStarted()) {
    Serial.println("[MTR] Matter のスタックを始められない");
    return false;
  }
  chip::DeviceLayer::PlatformMgr().LockChipStack();
  chip::app::InteractionModelEngine::GetInstance()->RegisterReadHandlerAppCallback(&g_subs);
  devinfo::install();
  chip::DeviceLayer::PlatformMgr().UnlockChipStack();
  roomfab::begin();  // 温度計の印（親の鍵があるか）を先に読む。homeCommissioned と登録の窓の判断が使う（CHIP には触らない）
  g_home = homeCommissioned();
  commissionable::begin();  // 1 台ごとのペアリングコードに差し替える（Matter.begin のあと。理由は commissionable.cpp）

  g_ac.setLoopTask(xTaskGetCurrentTaskHandle());  // begin() は loop と同じタスク（setup）から呼ぶ
  g_started = true;
  acctl::setListener(onStateChanged);
  roomtemp::setListener(onRoomTempChanged);  // 室温が変わったら LocalTemperature を書き直す
  g_ac.push(acctl::state());  // 保存していた状態を Home に見せる（送信はしない）
  Serial.printf("[MTR] begin commissioned=%d ble_release=%d\n", g_home, mark);
  return true;
}

bool started() { return g_started; }

bool homeCommissioned() { return readHome(false, nullptr); }
bool homeCommissionedLocked() { return readHome(true, nullptr); }

void loop() {
  if (!g_started) return;
  g_ac.loop();

  const uint32_t now = millis();
  if (now - g_lastPollMs < STATUS_POLL_MS) return;
  g_lastPollMs = now;
  bool any = false;
  const bool c = readHome(false, &any);  // 温度計なしの本体は排他を取らない。ありの本体も 1 秒に 1 回だけ
  g_home = c;
  const bool th = Matter.isThreadConnected();
  if (g_firstPoll || c != g_commissioned) {
    Serial.printf("[MTR] %s\n", c ? "登録済み" : "未登録");
    const bool mark = readCommissionedMark();
    static bool s_markWriteFailed = false;  // 印を消せなかったら一度だけ知らせ、以後は再起動しない（毎秒の再試行・再起動の繰り返しを避ける）
    if (!c && any && (mark || g_commissioned) && !s_markWriteFailed) {
      // Home から外された（または外された直後に再起動した）が、FabricTable には本体専用のファブリックが残っている。
      // CHIP は FabricCount が 0 でないと登録の窓を自分では開けず、BLE も解放済みかもしれない。
      // BLE を解放する印を消して再起動し、起動のとき commissionable が窓を開ける
      Serial.println("[MTR] Home の登録が外れた。登録待ちに戻すため再起動する");
      if (!writeCommissionedMark(false)) {
        s_markWriteFailed = true;
        Serial.println("[MTR] 登録済みの印を消せない（NVS）。再起動しない");
      } else {
        Serial.setTxTimeoutMs(RPC_TX_DEADLINE_MS);
        Serial.flush();
        Serial.setTxTimeoutMs(USB_TX_TIMEOUT_MS);
        delay(200);
        ESP.restart();
        return;
      }
    }
    if (c != mark) writeCommissionedMark(c);
  }
  if (g_firstPoll || th != g_thread) {
    if (th) {
      Serial.printf("[THR] つながった role=%s\n", roleName());
      if (!g_routerPolicyDone) {
        applyRouterPolicy();
        g_routerPolicyDone = true;
      }
    } else if (!g_firstPoll) {
      g_threadLost++;
      Serial.printf("[THR] 切れた（%lu 回目）\n", (unsigned long)g_threadLost);
    }
  }
  if (g_subs.established != g_subsEst || g_subs.terminated != g_subsTerm) {
    g_subsEst = g_subs.established;
    g_subsTerm = g_subs.terminated;
    Serial.printf("[SUB] active=%d established=%lu terminated=%lu\n", g_subs.active, (unsigned long)g_subsEst,
                  (unsigned long)g_subsTerm);
  }
  g_commissioned = c;
  g_thread = th;
  g_firstPoll = false;
}

Status status() {
  Status st = {};
  st.role = "none";
  if (!g_started) return st;
  st.commissioned = g_home;  // loop が 1 秒ごとに更新（本体専用のファブリックを除く）
  st.connected = Matter.isDeviceConnected();
  st.thread = Matter.isThreadConnected();
  st.role = roleName();
  st.subsActive = g_subs.active;
  st.subsEstablished = g_subs.established;
  st.subsTerminated = g_subs.terminated;
  st.threadLost = g_threadLost;
  st.homeEvents = g_ac.events();
  otInstance* ins = esp_openthread_get_instance();
  if (ins) {
    esp_openthread_lock_acquire(portMAX_DELAY);
    if (otThreadGetDeviceRole(ins) == OT_DEVICE_ROLE_CHILD) otThreadGetParentAverageRssi(ins, &st.parentRssi);
    const otMacCounters* c = otLinkGetCounters(ins);
    if (c) {
      st.macTx = c->mTxTotal;
      st.macTxRetry = c->mTxRetry;
      st.macTxFail = c->mTxErrAbort + c->mTxErrBusyChannel + c->mTxDirectMaxRetryExpiry + c->mTxIndirectMaxRetryExpiry;
      st.macTxErrCca = c->mTxErrCca;
    }
    esp_openthread_lock_release();
  }
  return st;
}

bool decommission() {
  if (!g_started) {
    Serial.println("[MTR] Matter が動いていないので、登録を消せない");
    return false;
  }
  Serial.println("[MTR] 登録を消して再起動します（Home のアクセサリも削除してください）");
  writeCommissionedMark(false);  // 次の起動（未登録）では BLE を止めない
  Serial.setTxTimeoutMs(RPC_TX_DEADLINE_MS);  // 待ち時間 0 の flush() は送らずに捨てるので、その間だけ待つ
  Serial.flush();
  Serial.setTxTimeoutMs(USB_TX_TIMEOUT_MS);
  delay(200);
  Matter.decommission();
  return true;
}

}  // namespace matterapp
