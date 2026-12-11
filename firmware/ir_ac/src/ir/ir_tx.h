// ir_tx.h — 赤外線の送信（ESP-IDF の RMT TX を直接使う。lessons_from_v1.md 3 章）
//   ・分解能 1MHz（1µs 単位）、搬送波は begin で渡す周波数（機種定義の timing の carrier_hz）・デューティ 50%
//   ・1 区間の上限 32767µs を超える space は分けて送る
#pragma once
#include <esp_err.h>
#include <stddef.h>
#include <stdint.h>

namespace irtx {

// 2 回目以降の呼び出しは何もせず ESP_OK を返す（チャンネルを作り直さない。搬送波も変えない：変えるのは setCarrier）
esp_err_t begin(int gpio, uint32_t carrierHz);
// 搬送波を変える（begin のあと）。ir.raw.send が送る間だけ別の値にするために使う
esp_err_t setCarrier(uint32_t carrierHz);
// 最初の begin に渡した搬送波（機種定義の値、待ちのときは 38000）。begin 前は 0
uint32_t baseCarrier();
// us：mark から始まり mark と space が交互（µs）。送り終わるまで待つ。長すぎて 1 回に入らない信号は ESP_ERR_INVALID_SIZE（送らない）
esp_err_t send(const uint32_t* us, size_t n);
uint32_t lastEndMs();  // 最後に送り終えた時刻（millis）

}  // namespace irtx
