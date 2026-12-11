// sensor_subscribe.h — 関門 C4：登録した温度計の MeasuredValue を CASE で購読し、室温に入れる（D-014、D-023）
//
// ・温度計を登録し終えていて（room_fabric の印）、Thread につながったら、自分のファブリックの身元で
//   TemperatureMeasurement（0x0402）の MeasuredValue（0x0000）を全エンドポイントについて購読する。
// ・ReadClient の自動再購読（SendAutoResubscribeRequest）を使う。CASE の確立・切れたときの張り直しは CHIP が行う。
// ・届いた値（0.01℃ 単位）は loop で roomtemp::submit(MatterBinding) に入れる → Home の「現在の温度」に出る。
// ・購読が終わってしまった（OnDone）ときは、30 秒あけて始め直す。
#pragma once
#include <stdint.h>

namespace sensorsub {

struct Status {
  bool active;        // 購読を持っている（確立前・張り直し中を含む）
  bool subscribed;    // 購読が確立している
  bool haveValue;
  int16_t lastCentiC; // 最後に届いた値
  uint32_t lastAtMs;  // 最後に届いた時刻（millis）
  uint16_t endpoint;  // 値が来た温度計のエンドポイント
  uint32_t reports;   // 届いた値の数
  uint32_t established;   // 購読が確立した回数
  uint32_t resubscribes;  // 張り直しの回数
  int32_t lastError;
  int8_t labelOk;     // 温度計の「接続済みのサービス」の名前：-1 まだ分からない、0 違う、1 付いている
};

Status status();
void poll();  // loop から呼ぶ（始める・値を室温に入れる・ログ）。Matter が動いているときだけ
// 購読をやめる（CHIP の排他の中で ReadClient を消すので、CHIP の自動の張り直しも止まる）。届いていた値も捨てる。
// loop のタスクから、Matter が動いているときに呼ぶ（roomfab::forget から）。登録済みの印が残っていれば、
// poll がしばらくあけて始め直す（印を消してから呼べば始め直さない）
void stop();

}  // namespace sensorsub
