// sensor_pairing.h — 見つけた温度計に、ペアリングコードの passcode で PASE を張る（旧版 D-014、D-018）
//
// 温度計の登録（sensor_commission）の最初の段としてだけ使う。単独で PASE を試す入口（旧版の room.pase）は移していない。
// 流れ（CHIP のタスクで動かす）：
//   ① 探索（sensordisc）の結果からアドレスとポートを取る
//   ② SessionManager に暗号なしのセッションを作り、ExchangeManager で交換を開く
//   ③ PASESession::Pair(passcode) — SPAKE2+ の 3 往復（PBKDFParamRequest → … → Pake3）
//   ④ 張れたら、そのセッションを登録（sensorcomm::onPaseEstablished）へ渡す
// 温度計の側では、PASE が張れるとペアリングモードの広告が止まることがある。
// コードと passcode はログに出さない。
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace sensorpair {

enum class State : uint8_t { Idle, Running, Ok, Failed };

struct Status {
  State state;
  int32_t error;     // CHIP_ERROR の値（0＝なし）
  int stage;         // 失敗したときの SessionEstablishmentStage（-1＝なし）
  uint32_t elapsedMs;  // 始めてから終わるまで（動いている間は今まで）
  char target[48];   // 相手のアドレス
  char why[64];      // 始められなかった・失敗したときの説明
};

// sensorcomm::start からだけ呼ぶ。code：11 桁か 21 桁の手入力用コード。index：探索結果の何件目か
// 始められないときは false と理由（why）を返す。張れたら登録（sensor_commission）へ渡す
bool startPase(const char* code, size_t index, const char** why);
Status status();
void poll();  // loop から呼ぶ（結果をログに出す・時間切れを見る）

}  // namespace sensorpair
