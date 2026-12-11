// ir_rx.h — 赤外線の受信（ESP-IDF の RMT RX を直接使う。設定は firmware/ir_capture と同じ）
//   ・500kHz（2µs 単位）、無信号 50ms で 1 回の受信を終える、3µs 未満は捨てる、入力を反転（信号あり＝1）
#pragma once
#include <esp_err.h>
#include <stddef.h>
#include <stdint.h>

namespace irrx {

esp_err_t begin(int gpio);
// 受信が 1 回終わっていれば、区間（µs、mark から）を out に入れて数を返す。なければ 0。
// 受信を待たない（loop から呼ぶ）
size_t poll(uint32_t* out, size_t cap);

}  // namespace irrx
