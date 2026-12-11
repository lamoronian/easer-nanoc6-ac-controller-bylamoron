// matter_app.h — Matter（Room Air Conditioner 1 台、Thread）
//
// エンドポイント 1：Room Air Conditioner（0x0072）＝ OnOff ＋ Thermostat ＋ Fan Control。組は機種定義から作る
// （mattermap::buildConfig）：定義に無いモードは SystemMode で受け付けない、設定温度の上下限はモードの範囲、
// 風量の段数は定義の数字の値の数、auto が無ければ FanMode の Auto を出さない。室温は roomtemp::centiC()。
// Home からの変更は 600 ms まとめてから、Home が書いた項目だけを mattermap::HomeWrite にして acctl::apply で送る。
// 状態が変わったら（acctl の listener。loop の中から呼ばれる）属性に書き戻す。
// 機種定義があるとき（acctl::begin のあと）だけ begin を呼ぶ。待ちのあいだは何も始めない（started() は false）。
// ペアリングコードは commissionable が持つ。ここではログにも status にも出さない。
#pragma once
#include <stdint.h>

#include "irdef/model.h"

namespace matterapp {

struct Status {
  bool commissioned, connected, thread;
  const char* role;
  int8_t parentRssi;
  int subsActive;
  uint32_t subsEstablished, subsTerminated, threadLost;
  uint32_t macTx, macTxRetry, macTxFail, macTxErrCca;  // Thread の MAC 送信の回数（電波の混み具合）
  uint32_t homeEvents;                                  // Home から属性が書かれた回数
};

// acctl::begin() のあと、setup から呼ぶ（loop と同じタスク）。機種定義が Matter の対応に使えなければ始めず false。
bool begin(const irdef::Model& m);
bool started();  // Matter のスタックが動いているか
// Home（など本体専用以外）のファブリックに登録済みか。温度計用の「本体専用のファブリック」は数えない。
// 温度計を登録していない本体では Matter.isDeviceCommissioned() と同じ値。Matter.begin のあとに、loop のタスクから呼ぶ
// （温度計ありの本体は CHIP の排他を取る）。すでに CHIP の排他の中にいるときは homeCommissionedLocked
bool homeCommissioned();
bool homeCommissionedLocked();
void loop();
Status status();  // started() のときだけ意味がある
// Matter の登録を消して再起動する（Home から外れる）。状態は消さないので、残したいときは呼ぶ前に acctl::flush()。
// started() でなければ何もせず false。
bool decommission();

}  // namespace matterapp
