// ir_ac.ino — M5NanoC6 エアコンリモコン（共通のファーム。機種定義は実行時に読み込む）
//
// 中身：起動情報の表示、パネル（青 LED と G9 ボタン）、1 分ごとの生存の行、
// 機種定義の読み込み（LittleFS の /model.json）、USB の JSON-RPC、Matter（Room Air Conditioner、Thread）。
// 定義があれば「定義あり」（エアコンの制御 acctl と Matter を始める）、無い・通らなければ「待ち」（制御も Matter も始めず、
// LED で知らせる。Apple Home には何も出ない）。
//   src/core    中核（core/src）を取り込むだけ
//   src/app     本体の状態、Matter との対応、機種定義の受け取り、ペアリングコードの決まり、室温（Arduino に依存しない）
//   src/store   機種定義の保存（LittleFS）
//   src/rpc     USB の JSON-RPC
//   src/ac      エアコンの制御（状態・送信・読み戻し・保存）
//   src/ir      RMT による送受信（acctl が始める。待ちのあいだは ir.capture / ir.raw が始める）と、生の信号の取り込み（ir_capture）
//   src/matter  Matter のエンドポイント、1 台ごとのペアリングコード、製造元・モデルの名前
//   src/room    温度計（任意）：登録待ちの機器を探す、自分専用のファブリックに登録する、MeasuredValue を購読する
//               （Matter が動いているときだけ。登録していなければ起動時に NVS の印を読むだけ）
//   src/system  青 LED と G9 ボタン
#include <Arduino.h>
#include <esp_chip_info.h>
#include <esp_flash.h>
#include <esp_idf_version.h>
#include <esp_ota_ops.h>
#include <esp_system.h>

#include <string>

#include "build_config.h"
#include "irdef/model.h"
#include "src/app/ac_state.h"
#include "src/app/model_upload.h"
#include "src/app/room_temp.h"
#include "src/ac/ac_controller.h"
#include "src/ir/ir_capture.h"
#include "src/matter/matter_app.h"
#include "src/room/room_fabric.h"
#include "src/room/sensor_commission.h"
#include "src/room/sensor_discovery.h"
#include "src/room/sensor_pairing.h"
#include "src/room/sensor_subscribe.h"
#include "src/rpc/rpc.h"
#include "src/store/model_store.h"
#include "src/system/panel.h"

namespace {

const char* resetReasonName(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON: return "poweron";
    case ESP_RST_SW: return "sw";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "int_wdt";
    case ESP_RST_TASK_WDT: return "task_wdt";
    case ESP_RST_WDT: return "wdt";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_USB: return "usb";
    case ESP_RST_DEEPSLEEP: return "deepsleep";
    default: return "other";
  }
}

void printBootInfo() {
  esp_chip_info_t chip;
  esp_chip_info(&chip);
  uint32_t flashSize = 0;
  esp_flash_get_size(nullptr, &flashSize);
  const esp_partition_t* app = esp_ota_get_running_partition();
  Serial.printf("[BOOT] %s %s\n", FW_NAME, FW_VERSION);
  Serial.printf("[BOOT] core=%d.%d.%d idf=%s reset=%s flash=%luKB\n", ESP_ARDUINO_VERSION_MAJOR, ESP_ARDUINO_VERSION_MINOR,
                ESP_ARDUINO_VERSION_PATCH, esp_get_idf_version(), resetReasonName(esp_reset_reason()),
                (unsigned long)(flashSize / 1024));
  if (app) Serial.printf("[BOOT] app=%s sketch=%luB\n", app->label, (unsigned long)ESP.getSketchSize());
}

// 読み込めた機種定義と、その JSON の CRC32。エアコンの制御（acctl）がこれを使う。待ちのあいだは空のまま。
irdef::Model g_model;
uint32_t g_modelCrc = 0;
bool g_hasModel = false;

// 起動の流れの前半：/model.json を読み、loadModel と checkModel が通れば g_hasModel を立てる。
// 通らない定義は消さずに残す（待ちになるだけ。PC から送り直せば置き換わる）。
void loadStoredModel() {
  g_hasModel = false;
  std::string json;
  if (!modelstore::load(json)) {
    Serial.println("[BOOT] 機種定義: なし");
    return;
  }
  irdef::Model m;
  irdef::Error err;
  if (!irdef::loadModel(json.c_str(), m, err) || !acstate::checkModel(m, err)) {
    Serial.printf("[BOOT] 機種定義: 使えない（%s: %s）\n", err.code.c_str(), err.message.c_str());
    return;
  }
  g_model = m;
  g_hasModel = true;
  g_modelCrc = modelupload::crc32(json.data(), json.size());
  rpc::setModelInfo(true, g_model.name.c_str(), g_modelCrc);
  Serial.printf("[BOOT] 機種定義: %s crc32=%08lx size=%luB\n", g_model.name.c_str(), (unsigned long)g_modelCrc,
                (unsigned long)json.size());
}

uint32_t g_lastBeatMs = 0;

}  // namespace

void setup() {
  Serial.setTxBufferSize(USB_TX_BUFFER);
  const size_t rxSet = Serial.setRxBufferSize(USB_RX_BUFFER);  // begin より前に呼ぶ（返す値は設定した大きさ。0 は失敗）
  Serial.begin(115200);
  delay(BOOT_LOG_DELAY_MS);  // PC 側がポートを開き直す間を待つ
  printBootInfo();
  if (rxSet == 0) Serial.println("[BOOT] USB の受信バッファを広げられない");
  panel::begin();
  modelstore::begin();  // 失敗しても、定義が無いのと同じ「待ち」で起動する
  loadStoredModel();
  // 起動の流れの後半：定義あり / 待ち
  if (g_hasModel) {
    Serial.println("[BOOT] 定義あり");
    acctl::begin(g_model, g_modelCrc);  // 赤外線の送受信を始め、保存した状態を戻す（何も送らない）
    matterapp::begin(g_model);          // Matter は定義があるときだけ始める（acctl のあと）。温度計の印（roomfab::begin）もこの中で読む
    g_model = irdef::Model();           // acctl が自分の写しを持つので、ここの写しは手放す（以後は acctl::model()）
  } else {
    Serial.println("[BOOT] 待ち：機種定義を JSON-RPC（model.begin / model.chunk / model.commit）で送ってください");
    panel::setWaiting(true);  // 待ちのあいだは Matter を始めない
  }
  // ここから先は、読み手がいなくても USB の送信で待たない（Matter のタスクを止めない）
  Serial.setTxTimeoutMs(USB_TX_TIMEOUT_MS);
}

void loop() {
  const uint32_t now = millis();
  if (now - g_lastBeatMs >= HEARTBEAT_MS) {
    g_lastBeatMs = now;
    Serial.printf("[BEAT] up=%lus heap_free=%lu heap_min=%lu\n", (unsigned long)(now / 1000),
                  (unsigned long)esp_get_free_heap_size(), (unsigned long)esp_get_minimum_free_heap_size());
  }
  rpc::poll();
  acctl::poll();      // 定義が無い（待ち）あいだは何もしない
  ircap::poll();      // 生の信号の取り込み中だけ動く（待ちでも動く）
  matterapp::loop();  // 同じ（Matter を始めていなければ何もしない）
  if (matterapp::started()) {  // 温度計の機能は Matter が動いているときだけ
    sensordisc::poll();
    sensorpair::poll();
    sensorcomm::poll();
    sensorsub::poll();
  }
  roomtemp::poll(millis());  // 温度計の値が 1 時間来なければ固定値に戻す
  panel::loop();
  delay(2);
}
