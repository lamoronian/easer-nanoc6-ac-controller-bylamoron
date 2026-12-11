// sensor_pairing.cpp — PASE を張る（説明は sensor_pairing.h）
#include "sensor_pairing.h"

#include <Arduino.h>
#include <app/server/Server.h>
#include <inet/IPAddress.h>
#include <messaging/ReliableMessageProtocolConfig.h>
#include <platform/CHIPDeviceLayer.h>
#include <protocols/secure_channel/PASESession.h>
#include <protocols/secure_channel/SessionEstablishmentDelegate.h>
#include <string.h>
#include <transport/raw/PeerAddress.h>

#include "../app/setup_code.h"
#include "sensor_commission.h"
#include "sensor_discovery.h"

namespace sensorpair {

namespace {

// PASE 全体の見張り。MRP の再送で失敗は CHIP が知らせてくるが、念のため
constexpr uint32_t GUARD_MS = 90000;

portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;
volatile State g_state = State::Idle;
volatile int32_t g_error = 0;
volatile int g_stage = -1;
volatile bool g_reported = true;
uint32_t g_startMs = 0;
volatile uint32_t g_endMs = 0;
char g_target[48] = "";
char g_why[64] = "";
uint16_t g_port = 0;
uint32_t g_passcode = 0;  // CHIP のタスクに渡すまでの間だけ持つ

chip::PASESession g_pase;

void finish(State s, int32_t err, int stage, const char* why) {
  portENTER_CRITICAL(&g_mux);
  g_state = s;
  g_error = err;
  g_stage = stage;
  g_endMs = millis();
  g_reported = false;
  strncpy(g_why, why ? why : "", sizeof(g_why) - 1);
  g_why[sizeof(g_why) - 1] = 0;
  portEXIT_CRITICAL(&g_mux);
}

class Delegate : public chip::SessionEstablishmentDelegate {
 public:
  void OnSessionEstablishmentError(CHIP_ERROR err, chip::SessionEstablishmentStage stage) override {
    finish(State::Failed, (int32_t)err.AsInteger(), (int)stage, "PASE が張れなかった");
  }
  void OnSessionEstablished(const chip::SessionHandle& session) override {
    finish(State::Ok, 0, -1, "");
    sensorcomm::onPaseEstablished(session);  // このセッションの上で登録を続ける
  }
};
Delegate g_delegate;

void startOnChip(intptr_t) {
  chip::Inet::IPAddress addr;
  if (!chip::Inet::IPAddress::FromString(g_target, addr)) {
    g_passcode = 0;
    return finish(State::Failed, 0, -1, "アドレスが読めない");
  }
  chip::Server& srv = chip::Server::GetInstance();
  const chip::Transport::PeerAddress peer =
      chip::Transport::PeerAddress::UDP(addr, g_port, chip::Inet::InterfaceId::Null());
  chip::Optional<chip::SessionHandle> session =
      srv.GetSecureSessionManager().CreateUnauthenticatedSession(peer, chip::GetDefaultMRPConfig());
  if (!session.HasValue()) {
    g_passcode = 0;
    return finish(State::Failed, 0, -1, "セッションを作れない（表が満杯）");
  }
  g_pase.Clear();
  chip::Messaging::ExchangeContext* ec = srv.GetExchangeManager().NewContext(session.Value(), &g_pase);
  if (!ec) {
    g_passcode = 0;
    return finish(State::Failed, 0, -1, "交換を開けない");
  }
  // 交換はここで PASESession に渡る（成功・失敗とも PASESession が閉じる）
  const CHIP_ERROR e =
      g_pase.Pair(srv.GetSecureSessionManager(), g_passcode, chip::GetLocalMRPConfig(), ec, &g_delegate);
  g_passcode = 0;
  if (e != CHIP_NO_ERROR) finish(State::Failed, (int32_t)e.AsInteger(), -1, "Pair を始められない");
}

}  // namespace

bool startPase(const char* code, size_t index, const char** why) {
  static char reason[64];
  auto no = [&](const char* r) {
    strncpy(reason, r, sizeof(reason) - 1);
    reason[sizeof(reason) - 1] = 0;
    if (why) *why = reason;
    return false;
  };
  if (g_state == State::Running) return no("PASE を試している最中");
  setupcode::Parsed p;
  const setupcode::Error ce = setupcode::parseManual(code, p);
  if (ce != setupcode::Error::Ok) return no(setupcode::errorName(ce));
  sensordisc::Found f[sensordisc::MAX_FOUND];
  const size_t n = sensordisc::results(f, sensordisc::MAX_FOUND);
  if (n == 0) return no("先に「温度計を探す」で見つける");
  if (index >= n) return no("その番号の機器はない");
  const sensordisc::Found& t = f[index];
  // discriminator が取れていれば、コードの短い discriminator と照らし合わせる（D-017：取れないことが多い）
  if (t.discriminator >= 0 && ((t.discriminator >> 8) & 0xF) != p.shortDiscriminator)
    return no("コードとこの機器の discriminator が合わない");
  strncpy(g_target, t.address, sizeof(g_target) - 1);
  g_target[sizeof(g_target) - 1] = 0;
  g_port = t.port;
  g_passcode = p.passcode;
  g_why[0] = 0;
  g_error = 0;
  g_stage = -1;
  g_startMs = millis();
  g_endMs = 0;
  g_reported = true;
  g_state = State::Running;
  // PBKDF2 の計算は CHIP のタスクで行う。IDLE はもともとタスク WDT に入っていない（disableCore0WDT が
  // 「外せない」と返した）ので、見張りは触らない。実機の TIMMERFLOTTE では PASE 全体で約 1.5 秒（D-019）
  // コードから取り出した値（passcode・短い discriminator）はログに出さない
  Serial.printf("[PASE] 始める：%s port=%u（探索の %u 件目）\n", g_target, g_port, (unsigned)index);
  chip::DeviceLayer::PlatformMgr().ScheduleWork(startOnChip, 0);
  if (why) *why = "";
  return true;
}

Status status() {
  Status s;
  portENTER_CRITICAL(&g_mux);
  s.state = g_state;
  s.error = g_error;
  s.stage = g_stage;
  s.elapsedMs = (g_state == State::Running ? millis() : g_endMs) - g_startMs;
  if (g_state == State::Idle) s.elapsedMs = 0;
  memcpy(s.target, g_target, sizeof(s.target));
  memcpy(s.why, g_why, sizeof(s.why));
  portEXIT_CRITICAL(&g_mux);
  return s;
}

void poll() {
  if (g_state == State::Running && millis() - g_startMs > GUARD_MS) {
    // CHIP から知らせが来ない。PASESession は次に始めるときに Clear する
    finish(State::Failed, 0, -1, "時間切れ（知らせが来ない）");
  }
  if (g_reported) return;
  g_reported = true;
  const Status s = status();
  if (s.state == State::Ok) {
    Serial.printf("[PASE] 張れた：%s（%lu ms）。登録へ進む\n", s.target, (unsigned long)s.elapsedMs);
  } else {
    Serial.printf("[PASE] 失敗：%s err=0x%lx stage=%d（%lu ms）\n", s.why, (unsigned long)s.error, s.stage,
                  (unsigned long)s.elapsedMs);
  }
}

}  // namespace sensorpair
