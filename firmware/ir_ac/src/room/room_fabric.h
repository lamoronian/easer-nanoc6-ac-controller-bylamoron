// room_fabric.h — 室温センサー用の「自分専用のファブリック」（関門 C3、D-014、D-020）
//
// NanoC6 が親（ルート CA）になり、温度計を自分のファブリックに追加登録して、あとで CASE で購読する（C4）。
// ・親の鍵（P256）は NVS（名前空間 roomfab）に入れる。親の証明書（RCAC）は自分で作って、
//   NanoC6 自身の FabricTable に「自分のファブリック」として入れる（NanoC6 の運用証明書も自分で発行する）。
//   これで CASESessionManager が、このファブリックの身元で温度計に CASE を張れる。
// ・Apple Home のファブリックには触らない。NanoC6 の「ファブリック数」は 1 つ増える。
// ・IPK（16 バイト）も NVS に持ち、自分のファブリックと温度計の両方に同じものを入れる。
// begin と forget のほかは、CHIP のタスク（または CHIP の排他の中）から呼ぶこと（FabricTable を触るため）。
#pragma once
#include <credentials/CHIPCert.h>
#include <crypto/CHIPCryptoPAL.h>
#include <lib/core/CHIPError.h>
#include <lib/core/DataModelTypes.h>
#include <lib/core/NodeId.h>
#include <lib/support/Span.h>

namespace roomfab {

constexpr chip::NodeId OUR_NODE_ID = 0x0000000000BC0001ULL;    // このファブリックでの NanoC6
constexpr chip::NodeId SENSOR_NODE_ID = 0x0000000000BC1001ULL; // このファブリックでの温度計
constexpr uint16_t ADMIN_VENDOR_ID = 0xFFF1;                  // 試験用のベンダー ID（自作のため）

void begin();  // setup から：NVS の「登録済み」の印だけ読む（CHIP に触らない）
// 自分のファブリックがなければ作る（親の鍵・RCAC・NanoC6 の NOC・IPK）。あれば読み直すだけ
CHIP_ERROR ensure();
bool ready();
// 自分のファブリックを FabricTable から消す（forget の中の一段）。先にそのファブリックの CASE の
// セッションと接続の途中のものを閉じる。NVS の親の鍵・ファブリック ID・IPK・「登録済み」の印は残す。
// 親の鍵を作ったことがない、または FabricTable に見つからなければ CHIP_ERROR_NOT_FOUND。再起動は要らない
CHIP_ERROR dropFabric();
// 温度計の登録を外す（room.forget・device.erase_all。設計 5.2）。loop のタスクから、Matter が動いているときに呼ぶ。
// 購読をやめる → CHIP の排他の中で自分のファブリックを消し、NVS の roomfab をすべて消す → 室温を固定値に戻す。
// 次の登録（ensure）では新しい親の鍵・新しいファブリック ID・新しい IPK で作る。
// FabricTable::Delete が CASE の再開情報・IPK・ACL・このファブリックの購読（ReadClient）を片づけ、
// セッションは dropFabric が閉じるので、*needsReboot はいつも false（再起動は要らない）。
// 自分のファブリックがあって本体が Matter の登録の途中（fail-safe 中）のときや、消すのに失敗したときは
// false（NVS は消さない）。温度計を登録したことのない本体では何も書かずに true
bool forget(bool* needsReboot);
// 自分のファブリックがあって、本体が Matter の登録の途中（fail-safe が完全に解けていない）か。
// forget はこのとき false を返す。RPC はこれで「busy:」と「forget_failed:」を分ける。CHIP の排他は中で取る
bool commissionBusy();
// 親の鍵を作ったことがあるか（＝温度計の登録を始めたことがある。FabricTable に自分のファブリックがあるかもしれない）。
// RAM の印を返すだけ（NVS にも CHIP にも触らない）。begin で NVS から読み、作ると true、forget で false。
// 温度計を登録したことのない本体はいつも false
bool registered();
// 自分のファブリックが FabricTable にあれば、その番号を *out に入れて true。ready() と違い ensure の前（起動直後）でも
// 見つける（親の鍵と ID で見分ける）。CHIP の排他の中で呼ぶこと。作りはしない。registered() が false ならすぐ false
bool locate(chip::FabricIndex* out);
const char* lastOp();  // ensure が失敗したときの呼び出し名（診断用）
chip::FabricIndex index();
chip::FabricId fabricId();
chip::ByteSpan ipk();
CHIP_ERROR rootCert(chip::MutableByteSpan& outTlv);  // 温度計に渡す RCAC（CHIP の TLV 形式）
// 温度計の公開鍵に、このファブリックの NOC を発行する（CHIP の TLV 形式）
CHIP_ERROR issueNoc(const chip::Crypto::P256PublicKey& subject, chip::NodeId node, chip::MutableByteSpan& outTlv);

// 温度計を登録し終えたか（NVS に残す）
void setSensorDone(bool done);
bool sensorDone();

}  // namespace roomfab
