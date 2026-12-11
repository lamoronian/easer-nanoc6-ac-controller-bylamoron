// panel.cpp — 青 LED と G9 ボタン（説明は panel.h）
#include "panel.h"

#include <Arduino.h>

#include "../../build_config.h"
#include "../ac/ac_controller.h"
#include "../matter/matter_app.h"

namespace panel {

namespace {

constexpr uint32_t DEBOUNCE_MS = 30;
constexpr uint32_t WARN_MS = 3000;     // ここから警告の点滅
constexpr uint32_t RESET_MS = 5000;    // ここで登録を消す
constexpr uint32_t TX_FLASH_MS = 80;
constexpr uint32_t STATUS_POLL_MS = 1000;  // LED の模様を Matter の状態に合わせる間隔

enum class Pattern : uint8_t { Off, Slow, Fast, Warn, Waiting };

Pattern g_pattern = Pattern::Slow;
bool g_waiting = false;
uint32_t g_txFlashUntil = 0;
uint32_t g_lastStatusMs = 0;
bool g_rawPressed = false, g_pressed = false;
uint32_t g_rawChangedMs = 0, g_pressedAtMs = 0;
bool g_warned = false, g_done = false;

// 5 秒押し：保存待ちの状態を書き出してから、Matter の登録を消して再起動する（Matter が動いていなければ何もしない）
void onLongPress() {
  if (!matterapp::started()) {
    Serial.println("[BTN] Matter が動いていない（機種定義の待ち）ので、何もしない");
    return;
  }
  acctl::flush();
  matterapp::decommission();
}

void led(bool on) { digitalWrite(BLUE_LED_GPIO, (on == LED_ACTIVE_HIGH) ? HIGH : LOW); }

bool blink(uint32_t now, uint32_t periodMs) { return (now / (periodMs / 2)) % 2 == 0; }

// 機種定義の待ち：0.5 秒点灯・0.5 秒消灯を 2 回、そのあと 1 秒休む（3 秒周期）
bool waitingPhase(uint32_t now) {
  const uint32_t t = now % 3000;
  return t < 500 || (t >= 1000 && t < 1500);
}

void updateLed(uint32_t now) {
  if (now < g_txFlashUntil) { led(true); return; }
  switch (g_pattern) {
    case Pattern::Off: led(false); break;
    case Pattern::Slow: led(blink(now, 1000)); break;
    case Pattern::Fast: led(blink(now, 200)); break;
    case Pattern::Warn: led(blink(now, 80)); break;
    case Pattern::Waiting: led(waitingPhase(now)); break;
  }
}

void onButton(uint32_t now) {
  const bool raw = digitalRead(BUTTON_GPIO) == (BUTTON_ACTIVE_LOW ? LOW : HIGH);
  if (raw != g_rawPressed) {
    g_rawPressed = raw;
    g_rawChangedMs = now;
  }
  if (now - g_rawChangedMs < DEBOUNCE_MS || raw == g_pressed) {
    // 押し続けている間の時間による動き
    if (g_pressed && !g_done) {
      const uint32_t held = now - g_pressedAtMs;
      if (held >= RESET_MS) {
        g_done = true;
        Serial.println("[BTN] 5 秒押し：Matter の登録を消します");
        onLongPress();
      } else if (held >= WARN_MS && !g_warned) {
        g_warned = true;
        Serial.println("[BTN] 3 秒押し：このまま 5 秒で登録を消す（離すと取消）");
      }
    }
    return;
  }
  g_pressed = raw;
  if (raw) {
    g_pressedAtMs = now;
    g_warned = false;
    g_done = false;
  } else {
    const uint32_t held = now - g_pressedAtMs;
    if (g_warned && !g_done) Serial.println("[BTN] 取消（5 秒より前に離した）");
    else if (held < WARN_MS) {
      if (matterapp::started()) {
        const matterapp::Status s = matterapp::status();
        Serial.printf("[BTN] 短押し：commissioned=%d thread=%d role=%s subs=%d\n", s.commissioned, s.thread, s.role,
                      s.subsActive);
      } else {
        Serial.println("[BTN] 短押し：Matter は動いていない");
      }
    }
    g_warned = false;
  }
}

}  // namespace

void begin() {
  pinMode(BLUE_LED_GPIO, OUTPUT);
  led(false);
  pinMode(BUTTON_GPIO, BUTTON_ACTIVE_LOW ? INPUT_PULLUP : INPUT_PULLDOWN);
}

void loop() {
  const uint32_t now = millis();
  onButton(now);
  // 待ちのあいだは待ちの模様。Matter が動いていれば、その状態（未登録・Thread なし・つながっている）に合わせる
  if (!g_waiting && matterapp::started() && now - g_lastStatusMs >= STATUS_POLL_MS) {
    g_lastStatusMs = now;
    const matterapp::Status s = matterapp::status();
    g_pattern = !s.commissioned ? Pattern::Slow : (s.thread ? Pattern::Off : Pattern::Fast);
  }
  updateLed(now);
  if (g_pressed && g_warned) led(blink(now, 80));
}

void flashTx() { g_txFlashUntil = millis() + TX_FLASH_MS; }

void setWaiting(bool waiting) {
  g_waiting = waiting;
  g_pattern = waiting ? Pattern::Waiting : Pattern::Slow;
}

}  // namespace panel
