// sensor_commission.cpp — 関門 C3：温度計を自分のファブリックに追加登録する（説明は sensor_commission.h）
#include "sensor_commission.h"

#include <Arduino.h>
#include <app-common/zap-generated/cluster-objects.h>
#include <app/CASESessionManager.h>
#include <app/OperationalSessionSetup.h>
#include <app/server/Server.h>
#include <controller/InvokeInteraction.h>
#include <credentials/DeviceAttestationConstructor.h>
#include <platform/CHIPDeviceLayer.h>
#include <stdarg.h>
#include <string.h>
#include <transport/SessionHolder.h>

#include "room_fabric.h"
#include "sensor_pairing.h"

namespace sensorcomm {

namespace {

using namespace chip;
using namespace chip::app::Clusters;

constexpr uint16_t FAILSAFE_S = 120;
constexpr uint32_t GUARD_MS = 180000;
constexpr uint32_t CASE_RETRY_MS = 4000;
constexpr int CASE_TRIES = 8;  // 温度計が新しいファブリックの運用広告を出すまで少しかかる

portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;
volatile Step g_step = Step::Idle;
volatile Step g_failedAt = Step::Idle;
volatile int32_t g_error = 0;
uint32_t g_startMs = 0;
volatile uint32_t g_endMs = 0;
char g_why[64] = "";

// CHIP のタスクから loop へ渡すログ（小さな輪）
constexpr int LOG_N = 8;
char g_log[LOG_N][112];
volatile uint8_t g_logHead = 0, g_logTail = 0;

void note(const char* fmt, ...) {
  char buf[112];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  portENTER_CRITICAL(&g_mux);
  const uint8_t next = (uint8_t)((g_logHead + 1) % LOG_N);
  if (next != g_logTail) {
    memcpy(g_log[g_logHead], buf, sizeof(buf));
    g_logHead = next;
  }
  portEXIT_CRITICAL(&g_mux);
}

SessionHolder g_pase;
uint8_t g_nonce[32];
Crypto::P256PublicKey g_peerPub;
uint8_t g_certBuf[Credentials::kMaxCHIPCertLength];
volatile int g_caseTries = 0;
volatile bool g_caseRetryPending = false;
uint32_t g_caseRetryAt = 0;

void setStep(Step s) {
  g_step = s;
  note("[ROOM] 登録：%s", stepName(s));
}

void fail(CHIP_ERROR err, int32_t code, const char* why) {
  if (g_step == Step::Failed || g_step == Step::Done) return;
  portENTER_CRITICAL(&g_mux);
  g_failedAt = g_step;
  g_error = err != CHIP_NO_ERROR ? (int32_t)err.AsInteger() : code;
  strncpy(g_why, why, sizeof(g_why) - 1);
  g_why[sizeof(g_why) - 1] = 0;
  g_endMs = millis();
  portEXIT_CRITICAL(&g_mux);
  g_step = Step::Failed;
  g_pase.Release();
  note("[ROOM] 登録に失敗：%s（段=%s err=0x%lx）。温度計は失敗時の自動復帰で元に戻る", why, stepName(g_failedAt),
       (unsigned long)g_error);
}

void onInvokeError(CHIP_ERROR e) { fail(e, 0, "コマンドの応答が誤り"); }

template <typename Req>
void invokeOnPase(const Req& req,
                  typename Controller::TypedCommandCallback<typename Req::ResponseType>::OnSuccessCallbackType ok) {
  Optional<SessionHandle> s = g_pase.Get();
  if (!s.HasValue()) return fail(CHIP_ERROR_INCORRECT_STATE, 0, "PASE が切れた");
  const CHIP_ERROR e = Controller::InvokeCommandRequest(&chip::Server::GetInstance().GetExchangeManager(), s.Value(),
                                                        kRootEndpointId, req, ok, onInvokeError);
  if (e != CHIP_NO_ERROR) fail(e, 0, "コマンドを送れない");
}

void startCase();

void addNoc() {
  setStep(Step::Noc);
  MutableByteSpan noc(g_certBuf);
  CHIP_ERROR e = roomfab::issueNoc(g_peerPub, roomfab::SENSOR_NODE_ID, noc);
  if (e != CHIP_NO_ERROR) return fail(e, 0, "温度計の NOC を作れない");
  OperationalCredentials::Commands::AddNOC::Type req;
  req.NOCValue = noc;
  req.IPKValue = roomfab::ipk();
  req.caseAdminSubject = roomfab::OUR_NODE_ID;
  req.adminVendorId = static_cast<VendorId>(roomfab::ADMIN_VENDOR_ID);
  invokeOnPase(req, [](const app::ConcreteCommandPath&, const app::StatusIB&,
                       const OperationalCredentials::Commands::NOCResponse::DecodableType& r) {
    if (r.statusCode != OperationalCredentials::NodeOperationalCertStatusEnum::kOk)
      return fail(CHIP_NO_ERROR, (int32_t)r.statusCode, "AddNOC を断られた");
    note("[ROOM] 温度計に NOC を入れた（温度計の側のファブリック番号 %d）",
         r.fabricIndex.HasValue() ? (int)r.fabricIndex.Value() : -1);
    g_caseTries = 0;
    startCase();
  });
}

void addRoot() {
  setStep(Step::Root);
  MutableByteSpan rcac(g_certBuf);
  CHIP_ERROR e = roomfab::rootCert(rcac);
  if (e != CHIP_NO_ERROR) return fail(e, 0, "RCAC を読めない");
  OperationalCredentials::Commands::AddTrustedRootCertificate::Type req;
  req.rootCACertificate = rcac;
  invokeOnPase(req, [](const app::ConcreteCommandPath&, const app::StatusIB&, const app::DataModel::NullObjectType&) {
    addNoc();
  });
}

void csrRequest() {
  setStep(Step::Csr);
  Crypto::DRBG_get_bytes(g_nonce, sizeof(g_nonce));
  OperationalCredentials::Commands::CSRRequest::Type req;
  req.CSRNonce = ByteSpan(g_nonce);
  invokeOnPase(req, [](const app::ConcreteCommandPath&, const app::StatusIB&,
                       const OperationalCredentials::Commands::CSRResponse::DecodableType& r) {
    ByteSpan csr, nonce, v1, v2, v3;
    CHIP_ERROR e = Credentials::DeconstructNOCSRElements(r.NOCSRElements, csr, nonce, v1, v2, v3);
    if (e != CHIP_NO_ERROR) return fail(e, 0, "NOCSRElements が読めない");
    if (!nonce.data_equal(ByteSpan(g_nonce))) return fail(CHIP_ERROR_INVALID_ARGUMENT, 0, "CSR の nonce が違う");
    Crypto::P256PublicKey pk;
    e = Crypto::VerifyCertificateSigningRequest(csr.data(), csr.size(), pk);
    if (e != CHIP_NO_ERROR) return fail(e, 0, "CSR の署名が正しくない");
    g_peerPub = pk;
    addRoot();
  });
}

void armFailSafe() {
  setStep(Step::FailSafe);
  GeneralCommissioning::Commands::ArmFailSafe::Type req;
  req.expiryLengthSeconds = FAILSAFE_S;
  req.breadcrumb = 0;
  invokeOnPase(req, [](const app::ConcreteCommandPath&, const app::StatusIB&,
                       const GeneralCommissioning::Commands::ArmFailSafeResponse::DecodableType& r) {
    if (r.errorCode != GeneralCommissioning::CommissioningErrorEnum::kOk)
      return fail(CHIP_NO_ERROR, (int32_t)r.errorCode, "ArmFailSafe を断られた");
    csrRequest();
  });
}

void onCaseConnected(void*, Messaging::ExchangeManager& em, const SessionHandle& session) {
  if (g_step != Step::Case) return;
  setStep(Step::Complete);
  GeneralCommissioning::Commands::CommissioningComplete::Type req;
  const CHIP_ERROR e = Controller::InvokeCommandRequest(
      &em, session, kRootEndpointId, req,
      [](const app::ConcreteCommandPath&, const app::StatusIB&,
         const GeneralCommissioning::Commands::CommissioningCompleteResponse::DecodableType& r) {
        if (r.errorCode != GeneralCommissioning::CommissioningErrorEnum::kOk)
          return fail(CHIP_NO_ERROR, (int32_t)r.errorCode, "CommissioningComplete を断られた");
        roomfab::setSensorDone(true);
        g_pase.Release();
        g_endMs = millis();
        g_step = Step::Done;
        note("[ROOM] 温度計を自分のファブリックに登録した（関門 C3 通過）");
      },
      onInvokeError);
  if (e != CHIP_NO_ERROR) fail(e, 0, "CommissioningComplete を送れない");
}

void onCaseFailed(void*, const ScopedNodeId&, CHIP_ERROR err) {
  if (g_step != Step::Case) return;
  if (g_caseTries < CASE_TRIES) {
    note("[ROOM] CASE がまだ張れない（%d 回目、err=0x%lx）。少し待って再試行", (int)g_caseTries,
         (unsigned long)err.AsInteger());
    g_caseRetryAt = millis() + CASE_RETRY_MS;
    g_caseRetryPending = true;
    return;
  }
  fail(err, 0, "CASE が張れない");
}

Callback::Callback<OnDeviceConnected> g_onConnected(onCaseConnected, nullptr);
Callback::Callback<OnDeviceConnectionFailure> g_onConnFailed(onCaseFailed, nullptr);

void startCase() {
  if (g_step != Step::Case) setStep(Step::Case);
  g_caseTries = g_caseTries + 1;
  chip::Server::GetInstance().GetCASESessionManager()->FindOrEstablishSession(
      ScopedNodeId(roomfab::SENSOR_NODE_ID, roomfab::index()), &g_onConnected, &g_onConnFailed);
}

void startCaseOnChip(intptr_t) {
  if (g_step == Step::Case) startCase();
}

}  // namespace

const char* stepName(Step s) {
  switch (s) {
    case Step::Idle: return "idle";
    case Step::Pase: return "pase";
    case Step::Fabric: return "fabric";
    case Step::FailSafe: return "failsafe";
    case Step::Csr: return "csr";
    case Step::Root: return "root";
    case Step::Noc: return "noc";
    case Step::Case: return "case";
    case Step::Complete: return "complete";
    case Step::Done: return "done";
    case Step::Failed: return "failed";
  }
  return "?";
}

bool start(const char* code, size_t index, const char** why) {
  const Step s = g_step;
  if (s != Step::Idle && s != Step::Done && s != Step::Failed) {
    if (why) *why = "登録の最中";
    return false;
  }
  g_failedAt = Step::Idle;
  g_error = 0;
  g_why[0] = 0;
  g_startMs = millis();
  g_endMs = 0;
  g_caseRetryPending = false;
  g_step = Step::Pase;
  if (!sensorpair::startPase(code, index, why)) {
    g_step = Step::Idle;
    return false;
  }
  Serial.println("[ROOM] 温度計の登録を始める（PASE → 自分のファブリック → 証明書 → CASE → 完了）");
  return true;
}

namespace {
// PASE の通知の中で鍵の生成や送信をせず、いったん CHIP のタスクの仕事として積み直す
void continueOnChip(intptr_t) {
  if (g_step != Step::Pase) return;
  setStep(Step::Fabric);
  const CHIP_ERROR e = roomfab::ensure();
  if (e != CHIP_NO_ERROR) {
    note("[ROOM] 自分のファブリック：%s で失敗", roomfab::lastOp());
    return fail(e, 0, "自分のファブリックを作れない");
  }
  note("[ROOM] 自分のファブリック：番号 %u、ID %08lx%08lx", (unsigned)roomfab::index(),
       (unsigned long)(roomfab::fabricId() >> 32), (unsigned long)(roomfab::fabricId() & 0xFFFFFFFF));
  armFailSafe();
}
}  // namespace

void onPaseEstablished(const SessionHandle& session) {
  if (g_step != Step::Pase) return;
  if (!g_pase.Grab(session)) return fail(CHIP_ERROR_INCORRECT_STATE, 0, "PASE を持てない");
  DeviceLayer::PlatformMgr().ScheduleWork(continueOnChip, 0);
}

Status status() {
  Status s;
  portENTER_CRITICAL(&g_mux);
  s.step = g_step;
  s.failedAt = g_failedAt;
  s.error = g_error;
  s.elapsedMs = g_step == Step::Idle ? 0 : ((g_endMs ? g_endMs : millis()) - g_startMs);
  memcpy(s.why, g_why, sizeof(s.why));
  portEXIT_CRITICAL(&g_mux);
  s.sensorDone = roomfab::sensorDone();
  return s;
}

void poll() {
  while (g_logTail != g_logHead) {
    char line[112];
    portENTER_CRITICAL(&g_mux);
    memcpy(line, g_log[g_logTail], sizeof(line));
    g_logTail = (uint8_t)((g_logTail + 1) % LOG_N);
    portEXIT_CRITICAL(&g_mux);
    Serial.println(line);
  }
  const Step s = g_step;
  if (s == Step::Pase && sensorpair::status().state == sensorpair::State::Failed) {
    g_failedAt = Step::Pase;
    g_error = sensorpair::status().error;
    strncpy(g_why, "PASE が張れなかった", sizeof(g_why) - 1);
    g_endMs = millis();
    g_step = Step::Failed;
    Serial.println("[ROOM] 登録に失敗：PASE が張れなかった");
    return;
  }
  if (s == Step::Case && g_caseRetryPending && (int32_t)(millis() - g_caseRetryAt) >= 0) {
    g_caseRetryPending = false;
    DeviceLayer::PlatformMgr().ScheduleWork(startCaseOnChip, 0);
  }
  if (s != Step::Idle && s != Step::Done && s != Step::Failed && millis() - g_startMs > GUARD_MS) {
    DeviceLayer::PlatformMgr().LockChipStack();
    fail(CHIP_ERROR_TIMEOUT, 0, "時間切れ");
    DeviceLayer::PlatformMgr().UnlockChipStack();
  }
}

}  // namespace sensorcomm
