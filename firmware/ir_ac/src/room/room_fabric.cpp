// room_fabric.cpp — 室温センサー用の自分専用ファブリック（説明は room_fabric.h）
#include "room_fabric.h"

#include <Arduino.h>
#include <app/server/Server.h>
#include <credentials/FabricTable.h>
#include <credentials/GroupDataProvider.h>
#include <nvs.h>
#include <platform/CHIPDeviceLayer.h>
#include <string.h>

#include "../app/room_temp.h"
#include "sensor_subscribe.h"

namespace roomfab {

namespace {

using namespace chip;
using namespace chip::Credentials;
using namespace chip::Crypto;

constexpr const char* NS = "roomfab";
// 証明書の有効期間の始まり：2024-01-01（CHIP の時刻は 2000-01-01 からの秒）。終わりは「なし」
constexpr uint32_t VALID_FROM = 757382400;

P256Keypair g_root;
bool g_rootLoaded = false;
uint64_t g_fid = 0;
uint64_t g_rcacId = 0;
uint8_t g_ipk[16];
FabricIndex g_idx = kUndefinedFabricIndex;
bool g_ready = false;
bool g_hasRoot = false;                         // 親の鍵を作ったことがある（RAM の印。registered）
FabricIndex g_loc = kUndefinedFabricIndex;       // locate が見つけた自分のファブリックの番号（見つけていなければ未定義）
bool g_done = false;
uint8_t g_x509[kMaxDERCertLength];  // 証明書を作るときの作業場（CHIP のタスクだけが使う）
const char* g_lastOp = "";  // ensure が失敗したときの呼び出し名（診断用）

uint64_t randomNonZero() {
  uint64_t v = 0;
  while (v == 0) DRBG_get_bytes(reinterpret_cast<uint8_t*>(&v), sizeof(v));
  return v;
}

CHIP_ERROR loadOrCreateRoot() {
  if (g_rootLoaded) return CHIP_NO_ERROR;
  nvs_handle_t h;
  if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return CHIP_ERROR_PERSISTED_STORAGE_FAILED;
  P256SerializedKeypair ser;
  size_t len = ser.Capacity();
  size_t ipkLen = sizeof(g_ipk);
  CHIP_ERROR err = CHIP_NO_ERROR;
  if (nvs_get_blob(h, "root", ser.Bytes(), &len) == ESP_OK && len == ser.Capacity() &&
      nvs_get_u64(h, "fid", &g_fid) == ESP_OK && nvs_get_u64(h, "rcid", &g_rcacId) == ESP_OK &&
      nvs_get_blob(h, "ipk", g_ipk, &ipkLen) == ESP_OK && ipkLen == sizeof(g_ipk)) {
    ser.SetLength(len);
    err = g_root.Deserialize(ser);
  } else {
    // 初めて：親の鍵・ファブリック ID・RCAC の ID・IPK を作って残す
    err = g_root.Initialize(ECPKeyTarget::ECDSA);
    if (err == CHIP_NO_ERROR) err = g_root.Serialize(ser);
    if (err == CHIP_NO_ERROR) {
      g_fid = randomNonZero();
      g_rcacId = randomNonZero();
      DRBG_get_bytes(g_ipk, sizeof(g_ipk));
      bool ok = nvs_set_blob(h, "root", ser.ConstBytes(), ser.Length()) == ESP_OK &&
                nvs_set_u64(h, "fid", g_fid) == ESP_OK && nvs_set_u64(h, "rcid", g_rcacId) == ESP_OK &&
                nvs_set_blob(h, "ipk", g_ipk, sizeof(g_ipk)) == ESP_OK;
      nvs_erase_key(h, "idx");
      nvs_erase_key(h, "done");
      g_done = false;  // 新しい親の鍵では、前の温度計は登録されていない
      if (!ok || nvs_commit(h) != ESP_OK) err = CHIP_ERROR_PERSISTED_STORAGE_FAILED;
    }
  }
  uint8_t done = 0;
  if (nvs_get_u8(h, "done", &done) == ESP_OK) g_done = done != 0;
  nvs_close(h);
  g_rootLoaded = err == CHIP_NO_ERROR;
  if (g_rootLoaded) g_hasRoot = true;
  return err;
}

// NVS に親の鍵があるか（ない＝自分のファブリックを作ったことがない。作らずに確かめる）
bool rootSaved() {
  nvs_handle_t h;
  if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return false;
  size_t len = 0;
  const bool has = nvs_get_blob(h, "root", nullptr, &len) == ESP_OK && len > 0;
  nvs_close(h);
  return has;
}

// NVS の roomfab をすべて消す。名前空間がなければ何も書かない
bool eraseNvs() {
  nvs_handle_t h;
  const esp_err_t e = nvs_open(NS, NVS_READONLY, &h);
  if (e == ESP_ERR_NVS_NOT_FOUND) return true;
  if (e != ESP_OK) return false;
  nvs_close(h);
  if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return false;
  const bool ok = nvs_erase_all(h) == ESP_OK && nvs_commit(h) == ESP_OK;
  nvs_close(h);
  return ok;
}

// root=true なら RCAC、false なら subject の公開鍵に node の NOC を作る。出力は CHIP の TLV 形式
CHIP_ERROR makeCert(bool root, const P256PublicKey* subject, NodeId node, MutableByteSpan& outTlv) {
  ChipDN issuer;
  ReturnErrorOnFailure(issuer.AddAttribute_MatterRCACId(g_rcacId));
  ChipDN subj;
  if (root) {
    ReturnErrorOnFailure(subj.AddAttribute_MatterRCACId(g_rcacId));
  } else {
    ReturnErrorOnFailure(subj.AddAttribute_MatterNodeId(node));
    ReturnErrorOnFailure(subj.AddAttribute_MatterFabricId(g_fid));
  }
  int64_t serial = 0;
  while (serial <= 0) {
    DRBG_get_bytes(reinterpret_cast<uint8_t*>(&serial), sizeof(serial));
    serial &= INT64_MAX;
  }
  X509CertRequestParams p{serial, VALID_FROM, kNullCertTime, subj, issuer};
  MutableByteSpan x509(g_x509);
  if (root) ReturnErrorOnFailure(NewRootX509Cert(p, g_root, x509));
  else ReturnErrorOnFailure(NewNodeOperationalX509Cert(p, *subject, g_root, x509));
  return ConvertX509CertToChipCert(x509, outTlv);
}

void saveIndex(FabricIndex idx) {
  nvs_handle_t h;
  if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_u8(h, "idx", idx);
  nvs_commit(h);
  nvs_close(h);
}

CHIP_ERROR setIpk(FabricTable& ft, FabricIndex idx) {
  const FabricInfo* fi = ft.FindFabricWithIndex(idx);
  if (!fi) return CHIP_ERROR_NOT_FOUND;
  uint8_t cfid[sizeof(uint64_t)];
  MutableByteSpan c(cfid);
  ReturnErrorOnFailure(fi->GetCompressedFabricIdBytes(c));
  return SetSingleIpkEpochKey(GetGroupDataProvider(), idx, ByteSpan(g_ipk), c);
}

// NVS の idx が、今の FabricTable にある自分のファブリックを指しているか
bool existingFabricMatches(FabricTable& ft, FabricIndex idx) {
  const FabricInfo* fi = ft.FindFabricWithIndex(idx);
  if (!fi || fi->GetFabricId() != g_fid || fi->GetNodeId() != OUR_NODE_ID) return false;
  P256PublicKey pk;
  if (ft.FetchRootPubkey(idx, pk) != CHIP_NO_ERROR) return false;
  return pk.Matches(g_root.Pubkey());
}

}  // namespace

CHIP_ERROR ensure() {
  if (g_ready) return CHIP_NO_ERROR;
  ReturnErrorOnFailure(loadOrCreateRoot());
  FabricTable& ft = chip::Server::GetInstance().GetFabricTable();
  uint8_t idx = 0;
  nvs_handle_t h;
  bool haveIdx = false;
  if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) {
    haveIdx = nvs_get_u8(h, "idx", &idx) == ESP_OK;
    nvs_close(h);
  }
  if (!(haveIdx && existingFabricMatches(ft, idx))) {
    // 番号が変わっていても、同じ親・同じファブリック ID のものがあれば使う
    haveIdx = false;
    for (const FabricInfo& fi : ft) {
      if (existingFabricMatches(ft, fi.GetFabricIndex())) {
        idx = fi.GetFabricIndex();
        haveIdx = true;
        saveIndex(idx);
        break;
      }
    }
  }
  if (haveIdx) {
    g_idx = idx;
    ReturnErrorOnFailure(setIpk(ft, g_idx));
    g_ready = true;
    return CHIP_NO_ERROR;
  }
  // 本体が Matter の登録の途中（fail-safe 中）は作らない。FabricTable には Home の保留中のファブリック・運用鍵・RCAC があり、
  // 運用鍵の確保や RevertPendingFabricData がそれを壊して Home の登録を失敗させる。呼び元（購読の開始）は後でやり直す
  if (!chip::Server::GetInstance().GetFailSafeContext().IsFailSafeFullyDisarmed()) {
    g_lastOp = "FailSafeArmed";
    return CHIP_ERROR_INCORRECT_STATE;
  }
  // 作る：RCAC を信頼の根として入れ、NanoC6 の運用鍵を作らせ、その公開鍵に NOC を発行して確定する
  static uint8_t rcac[kMaxCHIPCertLength];  // CHIP のタスクの積み上げ（8KB）を食わないよう static
  static uint8_t noc[kMaxCHIPCertLength];
  static uint8_t csr[kMIN_CSR_Buffer_Size];
  MutableByteSpan rcacSpan(rcac), nocSpan(noc), csrSpan(csr);
  P256PublicKey pub;
  FabricIndex newIdx = kUndefinedFabricIndex;
  // 順番は Matter の登録と同じ：運用鍵（CSR）→ RCAC → NOC → 確定。
  // RCAC を先に入れると「保留中のデータあり」になり、運用鍵を作れない（INCORRECT_STATE。D-021）
  CHIP_ERROR err = CHIP_NO_ERROR;
  g_lastOp = "AllocatePendingOperationalKey";
  err = ft.AllocatePendingOperationalKey(NullOptional, csrSpan);
  if (err == CHIP_NO_ERROR) { g_lastOp = "VerifyCSR"; err = VerifyCertificateSigningRequest(csrSpan.data(), csrSpan.size(), pub); }
  if (err == CHIP_NO_ERROR) { g_lastOp = "makeRCAC"; err = makeCert(true, nullptr, 0, rcacSpan); }
  if (err == CHIP_NO_ERROR) { g_lastOp = "AddNewPendingTrustedRootCert"; err = ft.AddNewPendingTrustedRootCert(rcacSpan); }
  if (err == CHIP_NO_ERROR) { g_lastOp = "makeNOC"; err = makeCert(false, &pub, OUR_NODE_ID, nocSpan); }
  if (err == CHIP_NO_ERROR) {
    g_lastOp = "AddNewPendingFabricWithOperationalKeystore";
    err = ft.AddNewPendingFabricWithOperationalKeystore(nocSpan, ByteSpan(), ADMIN_VENDOR_ID, &newIdx,
                                                        FabricTable::AdvertiseIdentity::No);
  }
  if (err == CHIP_NO_ERROR) { g_lastOp = "CommitPendingFabricData"; err = ft.CommitPendingFabricData(); }
  if (err != CHIP_NO_ERROR) {
    ft.RevertPendingFabricData();
    return err;
  }
  g_lastOp = "SetIPK";
  ReturnErrorOnFailure(setIpk(ft, newIdx));
  g_lastOp = "";
  g_idx = newIdx;
  saveIndex(newIdx);
  // 温度計の「登録済み」の印は消さない。Matter の登録を消す（G9 の 5 秒押しなど）と CHIP の FabricTable も消えるが、
  // 親の鍵・ファブリック ID・IPK は NVS（roomfab）に残るので、作り直したファブリックは温度計が覚えているものと同じ
  // （同じ親の鍵・同じ ID）。温度計はそのまま CASE を受け付ける（D-025）。親の鍵を新しく作ったときは
  // loadOrCreateRoot が印を消している
  g_ready = true;
  return CHIP_NO_ERROR;
}

void begin() {
  g_hasRoot = rootSaved();
  nvs_handle_t h;
  uint8_t done = 0;
  if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
  if (nvs_get_u8(h, "done", &done) == ESP_OK) g_done = done != 0;
  nvs_close(h);
}

CHIP_ERROR dropFabric() {
  if (!g_rootLoaded) {
    if (!rootSaved()) return CHIP_ERROR_NOT_FOUND;  // 親の鍵がない＝自分のファブリックを作ったことがない
    ReturnErrorOnFailure(loadOrCreateRoot());       // NVS にあるので読むだけ（作らない）
  }
  chip::Server& server = chip::Server::GetInstance();
  FabricTable& ft = server.GetFabricTable();
  FabricIndex found[CHIP_CONFIG_MAX_FABRICS];
  size_t n = 0;
  for (const FabricInfo& fi : ft) {
    if (n < CHIP_CONFIG_MAX_FABRICS && existingFabricMatches(ft, fi.GetFabricIndex())) found[n++] = fi.GetFabricIndex();
  }
  CHIP_ERROR err = CHIP_NO_ERROR;
  for (size_t i = 0; i < n; i++) {
    // FabricTable::Delete はセッションを閉じない（RemoveFabric の命令では、命令の側が閉じている）ので先に閉じる：
    // 接続の途中のもの（名前付けの FindOrEstablishSession など）→ 張れている CASE のセッション
    server.GetCASESessionManager()->ReleaseSessionsForFabric(found[i]);
    server.GetSecureSessionManager().ExpireAllSessionsForFabric(found[i]);
    // Delete は証明書・運用鍵・ファブリックの情報を消し、通知を受けた側が CASE の再開情報・IPK・ACL を消し、
    // このファブリックの ReadClient を張り直しなしで閉じる
    const CHIP_ERROR e = ft.Delete(found[i]);
    if (e != CHIP_NO_ERROR && err == CHIP_NO_ERROR) err = e;
  }
  nvs_handle_t h;
  if (nvs_open(NS, NVS_READWRITE, &h) == ESP_OK) {
    nvs_erase_key(h, "idx");
    nvs_commit(h);
    nvs_close(h);
  }
  g_ready = false;
  g_idx = kUndefinedFabricIndex;
  if (err != CHIP_NO_ERROR) return err;
  return n > 0 ? CHIP_NO_ERROR : CHIP_ERROR_NOT_FOUND;
}

bool forget(bool* needsReboot) {
  if (needsReboot) *needsReboot = false;  // 理由は room_fabric.h
  sensorsub::stop();
  bool ok = true;
  chip::DeviceLayer::PlatformMgr().LockChipStack();
  const bool haveFabric = g_rootLoaded || rootSaved();  // ない＝FabricTable に消すものがない（温度計なしの本体）
  if (haveFabric && !chip::Server::GetInstance().GetFailSafeContext().IsFailSafeFullyDisarmed()) {
    // 本体が Matter の登録の途中。FabricTable に保留中のデータがあり、Delete がそれを巻き戻しうる
    Serial.println("[ROOM] 温度計の登録を外せない：本体の Matter の登録の途中（終わってからやり直す）");
    ok = false;
  } else {
    const CHIP_ERROR e = dropFabric();
    if (e != CHIP_NO_ERROR && e != CHIP_ERROR_NOT_FOUND) {
      // 消しきれないうちに親の鍵を消すと、残ったファブリックを見分けられなくなるので NVS は残す
      Serial.printf("[ROOM] 自分のファブリックを消せない err=0x%lx\n", (unsigned long)e.AsInteger());
      ok = false;
    } else if (!eraseNvs()) {
      Serial.println("[ROOM] 温度計の登録の印（NVS の roomfab）を消せない");
      ok = false;
    } else {
      g_root.Clear();
      g_rootLoaded = false;
      g_fid = 0;
      g_rcacId = 0;
      ClearSecretData(g_ipk);
      g_done = false;
      g_lastOp = "";
      g_hasRoot = false;
      g_loc = kUndefinedFabricIndex;
    }
  }
  chip::DeviceLayer::PlatformMgr().UnlockChipStack();
  if (!ok) return false;
  roomtemp::reset();  // 室温を固定値に戻す（Matter の LocalTemperature にもすぐ出る）
  Serial.println("[ROOM] 温度計の登録を外した（次の登録では新しい鍵・新しい ID で自分のファブリックを作る）");
  return true;
}

bool commissionBusy() {
  chip::DeviceLayer::PlatformMgr().LockChipStack();
  const bool haveFabric = g_rootLoaded || rootSaved();
  const bool busy = haveFabric && !chip::Server::GetInstance().GetFailSafeContext().IsFailSafeFullyDisarmed();
  chip::DeviceLayer::PlatformMgr().UnlockChipStack();
  return busy;
}

bool ready() { return g_ready; }
bool registered() { return g_hasRoot; }

bool locate(FabricIndex* out) {
  if (!g_hasRoot || !out) return false;
  FabricTable& ft = chip::Server::GetInstance().GetFabricTable();
  if (g_loc != kUndefinedFabricIndex) {  // 前に見つけた番号が今も自分のものか（RAM だけで確かめる。毎回 NVS や証明書は読まない）
    const FabricInfo* fi = ft.FindFabricWithIndex(g_loc);
    if (fi && fi->GetFabricId() == g_fid && fi->GetNodeId() == OUR_NODE_ID) {
      *out = g_loc;
      return true;
    }
    g_loc = kUndefinedFabricIndex;
  }
  if (!g_rootLoaded && loadOrCreateRoot() != CHIP_NO_ERROR) return false;  // g_hasRoot なので、作らず読むだけ
  for (const FabricInfo& fi : ft) {
    if (existingFabricMatches(ft, fi.GetFabricIndex())) {
      g_loc = fi.GetFabricIndex();
      *out = g_loc;
      return true;
    }
  }
  return false;
}
const char* lastOp() { return g_lastOp; }
FabricIndex index() { return g_idx; }
FabricId fabricId() { return g_fid; }
ByteSpan ipk() { return ByteSpan(g_ipk); }

CHIP_ERROR rootCert(MutableByteSpan& outTlv) {
  if (!g_ready) return CHIP_ERROR_INCORRECT_STATE;
  return chip::Server::GetInstance().GetFabricTable().FetchRootCert(g_idx, outTlv);
}

CHIP_ERROR issueNoc(const P256PublicKey& subject, NodeId node, MutableByteSpan& outTlv) {
  if (!g_ready) return CHIP_ERROR_INCORRECT_STATE;
  return makeCert(false, &subject, node, outTlv);
}

void setSensorDone(bool done) {
  g_done = done;
  nvs_handle_t h;
  if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_u8(h, "done", done ? 1 : 0);
  nvs_commit(h);
  nvs_close(h);
}

bool sensorDone() { return g_done; }


}  // namespace roomfab
