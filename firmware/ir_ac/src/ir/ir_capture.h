// ir_capture.h — 生の信号の取り込みと送信（ir.capture.*・ir.raw.*。説明は rpc.h）
//
// 取り込み中は、受光部の受信をここだけが読む（acctl は読まない：状態を変えない・送らない・数えない）。
// 1 回の押下は何回かの受信に分かれるので、CaptureJoin で 1 つの信号につないで通知する。
// 機種定義が無い（待ち）あいだも使える：始めるときに irtx・irrx を始める（搬送波 38000）。
#pragma once
#include <esp_err.h>
#include <stddef.h>
#include <stdint.h>

namespace ircap {

// 送信 LED と受光部を始める（2 回目以降は何もしない）。待ちのあいだは搬送波 38000
esp_err_t ensureIr();

// 取り込みを始める（timeoutS は 1〜3600）。すでに取り込み中なら、前のを "stopped" で終えてから始め直す
esp_err_t start(uint32_t timeoutS);
// 取り込みを終える。つないでいる途中の信号があれば先に通知し、ir.capture.ended を通知する。
// 取り込み中でなければ何もしない。返すのは通知した信号の数（この取り込みの分）
size_t stop(const char* reason);
bool active();
size_t count();

// loop から呼ぶ。受信を読み、つなぎ終えた信号を ir.captured で通知し、時間切れ・USB が抜けたときに終える
void poll();

// 生の信号を送る。搬送波を carrierHz にして送り、終わったら元（begin に渡した値）に戻す
esp_err_t sendRaw(const uint32_t* us, size_t n, uint32_t carrierHz);

}  // namespace ircap
