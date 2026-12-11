// ir_tx.cpp — 赤外線の送信（RMT TX）
#include "ir_tx.h"

#include <Arduino.h>
#include <driver/rmt_tx.h>

namespace irtx {

namespace {

constexpr uint32_t RESOLUTION_HZ = 1000000;
constexpr float DUTY = 0.5f;
constexpr uint32_t MAX_TICKS = 32767;
constexpr size_t MAX_SYMBOLS = 600;  // 状態の信号は約 330 シンボル
constexpr uint32_t DONE_TIMEOUT_MS = 1500;

rmt_channel_handle_t g_tx = nullptr;
rmt_encoder_handle_t g_enc = nullptr;
rmt_symbol_word_t g_sym[MAX_SYMBOLS];
uint32_t g_lastEndMs = 0;
uint32_t g_baseCarrier = 0;  // 最初の begin に渡した搬送波
bool g_ready = false;        // begin が最後まで通った

// mark（level 1）と space（level 0）を組にしてシンボルにする。長い space は 2 つに分ける
size_t toSymbols(const uint32_t* us, size_t n, bool& whole) {
  size_t k = 0;
  whole = true;
  for (size_t i = 0; i < n; i += 2) {
    if (k >= MAX_SYMBOLS) {
      whole = false;  // バッファに入りきらない
      break;
    }
    uint32_t mark = us[i] > MAX_TICKS ? MAX_TICKS : (us[i] ? us[i] : 1);  // 0 は「終わり」の印なので使わない
    uint32_t space = i + 1 < n ? (us[i + 1] ? us[i + 1] : 1) : 1;  // 最後の mark のあとは短い space で終える
    if (space <= MAX_TICKS) {
      g_sym[k++] = {{(uint16_t)mark, 1, (uint16_t)space, 0}};
    } else {
      // mark のあとに space の一部、残りを次のシンボル（level 0 が 2 つ）で送る
      uint32_t rest = space;
      uint32_t first = rest > MAX_TICKS ? MAX_TICKS : rest;
      g_sym[k++] = {{(uint16_t)mark, 1, (uint16_t)first, 0}};
      rest -= first;
      while (rest > 0 && k < MAX_SYMBOLS) {
        uint32_t a = rest > 2 * MAX_TICKS ? MAX_TICKS : (rest + 1) / 2;
        uint32_t b = rest - a > MAX_TICKS ? MAX_TICKS : rest - a;
        if (b == 0) b = 1;  // 0 は「終わり」の印なので使わない
        g_sym[k++] = {{(uint16_t)a, 0, (uint16_t)b, 0}};
        rest = rest > a + b ? rest - a - b : 0;
      }
      if (rest > 0) whole = false;
    }
  }
  return k;
}

}  // namespace

esp_err_t setCarrier(uint32_t carrierHz) {
  if (!g_tx) return ESP_ERR_INVALID_STATE;
  rmt_carrier_config_t cc = {};
  cc.frequency_hz = carrierHz;
  cc.duty_cycle = DUTY;
  return rmt_apply_carrier(g_tx, &cc);
}

uint32_t baseCarrier() { return g_baseCarrier; }

esp_err_t begin(int gpio, uint32_t carrierHz) {
  if (g_ready) return ESP_OK;  // 2 回目以降は何もしない（取り込みと制御のどちらが先でも壊れない）
  rmt_tx_channel_config_t tc = {};
  tc.gpio_num = (gpio_num_t)gpio;
  tc.clk_src = RMT_CLK_SRC_DEFAULT;
  tc.resolution_hz = RESOLUTION_HZ;
  tc.mem_block_symbols = 48;
  tc.trans_queue_depth = 2;
  esp_err_t e = rmt_new_tx_channel(&tc, &g_tx);
  if (e != ESP_OK) return e;
  if ((e = setCarrier(carrierHz)) == ESP_OK) {
    if (!g_enc) {
      rmt_copy_encoder_config_t ec = {};
      e = rmt_new_copy_encoder(&ec, &g_enc);
    }
    if (e == ESP_OK && (e = rmt_enable(g_tx)) == ESP_OK) {
      g_baseCarrier = carrierHz;
      g_ready = true;
      return ESP_OK;
    }
  }
  rmt_del_channel(g_tx);  // 途中で失敗したら作り直せるように片づける（g_enc は次の begin で使い回す）
  g_tx = nullptr;
  return e;
}

esp_err_t send(const uint32_t* us, size_t n) {
  if (!g_tx) return ESP_ERR_INVALID_STATE;
  bool whole = true;
  size_t k = toSymbols(us, n, whole);
  if (!whole || k == 0) return ESP_ERR_INVALID_SIZE;  // 途中で切れた信号は送らない
  rmt_transmit_config_t tc = {};
  tc.loop_count = 0;
  esp_err_t e = rmt_transmit(g_tx, g_enc, g_sym, k * sizeof(rmt_symbol_word_t), &tc);
  if (e != ESP_OK) return e;
  e = rmt_tx_wait_all_done(g_tx, DONE_TIMEOUT_MS);
  g_lastEndMs = millis();
  return e;
}

uint32_t lastEndMs() { return g_lastEndMs; }

}  // namespace irtx
