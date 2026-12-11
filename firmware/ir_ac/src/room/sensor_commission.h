// sensor_commission.h — 関門 C3：温度計を自分のファブリックに追加登録する（D-014、D-020）
//
// 手順（Matter の登録の最小限。CHIP のタスクで順に進める）：
//   ① PASE（sensor_pairing）           — ペアリングコードの passcode で
//   ② 自分のファブリックを用意（room_fabric）
//   ③ ArmFailSafe（120 秒）             — 失敗したら温度計は自動で元に戻る
//   ④ CSRRequest                        — 温度計に運用鍵を作らせ、CSR を受け取る（機器の真正性の確認は省く）
//   ⑤ AddTrustedRootCertificate         — 自分の RCAC を渡す
//   ⑥ AddNOC                            — 温度計の NOC・IPK・管理者（NanoC6）を渡す
//   ⑦ CASE                              — 自分のファブリックの身元で温度計に接続（運用の DNS-SD で探す）
//   ⑧ CommissioningComplete（CASE 上で） — 登録を確定し、温度計の失敗時の自動復帰を止める
// Apple Home 側の登録はそのまま残る（マルチアドミン）。
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace chip {
class SessionHandle;
}

namespace sensorcomm {

enum class Step : uint8_t { Idle, Pase, Fabric, FailSafe, Csr, Root, Noc, Case, Complete, Done, Failed };

struct Status {
  Step step;
  Step failedAt;     // 失敗したときの段（それ以外は Idle）
  int32_t error;     // CHIP_ERROR の値、または応答の errorCode／statusCode
  uint32_t elapsedMs;
  bool sensorDone;   // 温度計を登録し終えている（NVS）
  char why[64];
};

bool start(const char* code, size_t index, const char** why);  // PASE から登録まで通しで（code はログに出さない）
Status status();
const char* stepName(Step s);
void poll();  // loop から呼ぶ（経過をログに出す・CASE の再試行・時間切れ）

// sensor_pairing から（CHIP のタスクで）呼ばれる
void onPaseEstablished(const chip::SessionHandle& session);

}  // namespace sensorcomm
