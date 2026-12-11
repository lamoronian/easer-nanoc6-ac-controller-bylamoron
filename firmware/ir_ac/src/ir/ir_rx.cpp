// ir_rx.cpp — 赤外線の受信（RMT RX）
#include "ir_rx.h"

#include <driver/rmt_rx.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

namespace irrx {

namespace {

constexpr uint32_t RESOLUTION_HZ = 500000;  // 2µs 単位：1 区間 65.5ms まで入る（フレーム間 約 35ms）
constexpr uint32_t TICK_US = 1000000 / RESOLUTION_HZ;
constexpr uint32_t GLITCH_NS = 3000;
constexpr uint32_t IDLE_END_NS = 50 * 1000 * 1000;
constexpr size_t MAX_SYMBOLS = 512;

rmt_channel_handle_t g_rx = nullptr;
QueueHandle_t g_done = nullptr;
rmt_symbol_word_t g_sym[MAX_SYMBOLS];
bool g_needRestart = false;
bool g_ready = false;  // begin が最後まで通った

bool IRAM_ATTR onDone(rmt_channel_handle_t, const rmt_rx_done_event_data_t* ed, void*) {
  if (!ed->flags.is_last) return false;
  size_t n = ed->num_symbols;
  BaseType_t woken = pdFALSE;
  xQueueSendFromISR(g_done, &n, &woken);
  return woken == pdTRUE;
}

esp_err_t start() {
  rmt_receive_config_t rc = {};
  rc.signal_range_min_ns = GLITCH_NS;
  rc.signal_range_max_ns = IDLE_END_NS;
  return rmt_receive(g_rx, g_sym, sizeof(g_sym), &rc);
}

}  // namespace

esp_err_t begin(int gpio) {
  if (g_ready) return ESP_OK;  // 2 回目以降は何もしない（取り込みと制御のどちらが先でも壊れない）
  if (!g_done) g_done = xQueueCreate(2, sizeof(size_t));
  if (!g_done) return ESP_ERR_NO_MEM;
  rmt_rx_channel_config_t cc = {};
  cc.gpio_num = (gpio_num_t)gpio;
  cc.clk_src = RMT_CLK_SRC_DEFAULT;
  cc.resolution_hz = RESOLUTION_HZ;
  cc.mem_block_symbols = 48;
  cc.flags.invert_in = 1;  // 受光部の出力は「信号あり＝Low」
  esp_err_t e = rmt_new_rx_channel(&cc, &g_rx);
  if (e != ESP_OK) return e;
  rmt_rx_event_callbacks_t cbs = {};
  cbs.on_recv_done = onDone;
  if ((e = rmt_rx_register_event_callbacks(g_rx, &cbs, nullptr)) == ESP_OK &&
      (e = rmt_enable(g_rx)) == ESP_OK && (e = start()) == ESP_OK) {
    g_ready = true;
    return ESP_OK;
  }
  rmt_disable(g_rx);  // 有効にしていなければ無視される
  rmt_del_channel(g_rx);  // 途中で失敗したら作り直せるように片づける
  g_rx = nullptr;
  return e;
}

size_t poll(uint32_t* out, size_t cap) {
  // 受信を始め直せなかったときは、次の poll でもう一度試す（止まったままにしない）
  if (g_needRestart && g_rx && start() == ESP_OK) g_needRestart = false;
  size_t ns = 0;
  if (!g_done || xQueueReceive(g_done, &ns, 0) != pdTRUE) return 0;
  size_t n = 0;
  for (size_t i = 0; i < ns && n < cap; i++) {
    if (g_sym[i].duration0) out[n++] = g_sym[i].duration0 * TICK_US;
    if (g_sym[i].duration1 && n < cap) out[n++] = g_sym[i].duration1 * TICK_US;
  }
  g_needRestart = start() != ESP_OK;
  return n;
}

}  // namespace irrx
