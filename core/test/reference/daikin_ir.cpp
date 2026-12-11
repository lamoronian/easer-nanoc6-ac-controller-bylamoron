// 比べるためだけの写し: 元のファーム（m5nanoC6_ac_remote）の firmware/ac_remote/src/daikin/daikin_ir.cpp（変更しない）
// daikin_ir.cpp — ダイキン ARC469A19 の信号の組み立てと読み取り（意味は docs/p1_capture.md 4〜6 章）
#include "daikin_ir.h"

#include <string.h>

namespace daikin {

namespace {

const uint8_t HEAD[4] = {0x11, 0xDA, 0x27, 0x00};

// フレーム B
constexpr uint8_t B5_FIXED = 0x08;
constexpr uint8_t B5_POWER = 0x01, B5_ON_TIMER = 0x02, B5_OFF_TIMER = 0x04;
constexpr uint8_t B6_OFFSET_BASE = 0xC0;  // 自動・ドライ：0xC0 ｜ (補正×2 の下位 5 bit)
constexpr uint8_t B7_OFFSET_MODE = 0x80;  // 自動・ドライで立つ
constexpr uint8_t B8_SWING = 0x0F;
constexpr uint8_t B13_ODEKAKE = 0x80;
constexpr uint8_t B15_FIXED = 0xC1;
constexpr uint8_t B16_FIXED = 0x80, B16_STREAMER = 0x10, B16_KAIMIN = 0x20;
// フレーム A
constexpr uint8_t A4_ID = 0x01;
constexpr uint8_t A8_FIXED = 0x08, A8_KAZENAISU = 0x10;
// フレーム C
constexpr uint8_t C4_ID = 0x84;

bool usesOffset(Mode m) { return m == Mode::Auto || m == Mode::Dry; }

uint8_t fanCode(Fan f) {
  switch (f) {
    case Fan::Auto: return 0xA;
    case Fan::Quiet: return 0xB;
    default: return (uint8_t)(3 + ((uint8_t)f - (uint8_t)Fan::L1));  // 1〜5 段＝3〜7
  }
}

bool fanFromCode(uint8_t c, Fan* f) {
  if (c == 0xA) { *f = Fan::Auto; return true; }
  if (c == 0xB) { *f = Fan::Quiet; return true; }
  if (c >= 3 && c <= 7) { *f = (Fan)((uint8_t)Fan::L1 + (c - 3)); return true; }
  return false;
}

bool modeValid(uint8_t m) { return m == 0 || m == 2 || m == 3 || m == 4 || m == 6; }

struct WaveWriter {
  uint32_t* out;
  size_t cap, n;
  bool ok;
  void put(uint32_t v) {
    if (n < cap) out[n] = v; else ok = false;
    n++;
  }
  void preamble(const Timing& t) {
    for (int i = 0; i < 6; i++) {
      put(t.preMark);
      if (i < 5) put(t.preSpace);
    }
  }
  void frame(const uint8_t* p, size_t len, const Timing& t) {
    put(t.hdrMark);
    put(t.hdrSpace);
    for (size_t i = 0; i < len; i++) {
      for (int b = 0; b < 8; b++) {
        put(t.bitMark);
        put((p[i] >> b) & 1 ? t.oneSpace : t.zeroSpace);
      }
    }
    put(t.bitMark);  // 最後の mark
  }
};

}  // namespace

bool State::operator==(const State& o) const {
  return power == o.power && mode == o.mode && tempC == o.tempC && offset == o.offset && fan == o.fan &&
         swing == o.swing && onTimerMin == o.onTimerMin && offTimerMin == o.offTimerMin && kaiminH == o.kaiminH &&
         odekake == o.odekake && streamer == o.streamer && kazenaisu == o.kazenaisu;
}

uint8_t checksum(const uint8_t* p, size_t n) {
  uint8_t s = 0;
  for (size_t i = 0; i < n; i++) s += p[i];
  return s;
}

void encodeFrameA(const State& s, uint8_t a[FRAME_A_LEN]) {
  memset(a, 0, FRAME_A_LEN);
  memcpy(a, HEAD, 4);
  a[4] = A4_ID;
  a[8] = A8_FIXED | (s.kazenaisu ? A8_KAZENAISU : 0);
  a[FRAME_A_LEN - 1] = checksum(a, FRAME_A_LEN - 1);
}

void encodeFrameB(const State& s, uint8_t b[FRAME_B_LEN]) {
  memset(b, 0, FRAME_B_LEN);
  memcpy(b, HEAD, 4);
  const bool onTimer = s.kaiminH == 0 && s.onTimerMin > 0;  // 快眠は入タイマーの欄を使い、印は立てない
  const bool offTimer = s.offTimerMin > 0;
  b[5] = (uint8_t)((uint8_t)s.mode << 4) | B5_FIXED | (offTimer ? B5_OFF_TIMER : 0) | (onTimer ? B5_ON_TIMER : 0) |
         (s.power ? B5_POWER : 0);
  if (usesOffset(s.mode)) {
    b[6] = B6_OFFSET_BASE | (uint8_t)((s.offset * 2) & 0x1F);
    b[7] = B7_OFFSET_MODE;
  } else {
    b[6] = (uint8_t)(s.tempC * 2);
  }
  b[8] = (uint8_t)(fanCode(s.fan) << 4) | (s.swing ? B8_SWING : 0);
  const uint16_t on = s.kaiminH ? (uint16_t)(s.kaiminH * 60) : (onTimer ? s.onTimerMin : TIMER_UNSET);
  const uint16_t off = offTimer ? s.offTimerMin : TIMER_UNSET;
  b[10] = (uint8_t)(on & 0xFF);
  b[11] = (uint8_t)(((on >> 8) & 0x0F) | ((off & 0x0F) << 4));
  b[12] = (uint8_t)(off >> 4);
  b[13] = s.odekake ? B13_ODEKAKE : 0;
  b[15] = B15_FIXED;
  b[16] = B16_FIXED | (s.streamer ? B16_STREAMER : 0) | (s.kaiminH ? B16_KAIMIN : 0);
  b[FRAME_B_LEN - 1] = checksum(b, FRAME_B_LEN - 1);
}

void encodeCommand(Command c, uint8_t p[FRAME_C_LEN]) {
  memset(p, 0, FRAME_C_LEN);
  memcpy(p, HEAD, 4);
  p[4] = C4_ID;
  p[5] = (uint8_t)c;
  p[FRAME_C_LEN - 1] = checksum(p, FRAME_C_LEN - 1);
}

bool decodeState(const uint8_t a[FRAME_A_LEN], const uint8_t b[FRAME_B_LEN], State* out) {
  if (memcmp(a, HEAD, 4) || a[4] != A4_ID || checksum(a, FRAME_A_LEN - 1) != a[FRAME_A_LEN - 1]) return false;
  if (memcmp(b, HEAD, 4) || b[4] != 0x00 || checksum(b, FRAME_B_LEN - 1) != b[FRAME_B_LEN - 1]) return false;
  const uint8_t mode = b[5] >> 4;
  Fan fan;
  if (!modeValid(mode) || !fanFromCode(b[8] >> 4, &fan)) return false;

  State s;
  s.kazenaisu = a[8] & A8_KAZENAISU;
  s.power = b[5] & B5_POWER;
  s.mode = (Mode)mode;
  if (b[7] & B7_OFFSET_MODE) {
    int v = b[6] & 0x1F;
    if (v & 0x10) v -= 0x20;  // 5 bit の 2 の補数
    s.offset = (int8_t)(v / 2);
  } else {
    s.tempC = b[6] / 2;
  }
  s.fan = fan;
  s.swing = (b[8] & 0x0F) == B8_SWING;
  const uint16_t on = (uint16_t)(b[10] | ((b[11] & 0x0F) << 8));
  const uint16_t off = (uint16_t)((b[11] >> 4) | (b[12] << 4));
  if (b[16] & B16_KAIMIN) s.kaiminH = (uint8_t)(on / 60);
  else if (b[5] & B5_ON_TIMER) s.onTimerMin = on;
  if (b[5] & B5_OFF_TIMER) s.offTimerMin = off;
  s.odekake = b[13] & B13_ODEKAKE;
  s.streamer = b[16] & B16_STREAMER;
  *out = s;
  return true;
}

bool decodeCommand(const uint8_t c[FRAME_C_LEN], Command* out) {
  if (memcmp(c, HEAD, 4) || c[4] != C4_ID || checksum(c, FRAME_C_LEN - 1) != c[FRAME_C_LEN - 1]) return false;
  if (c[5] != (uint8_t)Command::InternalClean && c[5] != (uint8_t)Command::SignReset) return false;
  *out = (Command)c[5];
  return true;
}

size_t buildStateWave(const State& s, uint32_t* out, size_t cap, const Timing& t) {
  uint8_t a[FRAME_A_LEN], b[FRAME_B_LEN];
  encodeFrameA(s, a);
  encodeFrameB(s, b);
  WaveWriter w{out, cap, 0, true};
  w.preamble(t);
  w.put(t.gapPre);
  w.frame(a, sizeof(a), t);
  w.put(t.gapFrame);
  w.frame(b, sizeof(b), t);
  return w.ok ? w.n : 0;
}

size_t buildCommandWave(Command c, uint32_t* out, size_t cap, const Timing& t) {
  uint8_t p[FRAME_C_LEN];
  encodeCommand(c, p);
  WaveWriter w{out, cap, 0, true};
  w.preamble(t);
  w.put(t.gapPre);
  w.frame(p, sizeof(p), t);
  return w.ok ? w.n : 0;
}

bool decodeWave(const uint32_t* us, size_t n, DecodedWave* out) {
  constexpr uint32_t GAP_US = 10000, HDR_MARK_US = 2500, ONE_SPACE_US = 800;
  DecodedWave d;
  size_t start = 0;
  for (size_t i = 0; i < n; i++) {
    const bool space = i % 2 == 1;
    const bool last = i == n - 1;
    if (!((space && us[i] > GAP_US) || last)) continue;
    const size_t end = last ? i : i - 1;  // 区切りの space は含めない
    // ヘッダを探す
    size_t h = SIZE_MAX;
    for (size_t k = start; k <= end; k += 2) {
      if (us[k] > HDR_MARK_US) { h = k; break; }
    }
    if (h != SIZE_MAX && d.frames < 3) {
      uint8_t* p = d.bytes[d.frames];
      size_t bit = 0;
      for (size_t k = h + 2; k + 1 <= end && bit < 24 * 8; k += 2, bit++) {
        if (us[k + 1] > ONE_SPACE_US) p[bit / 8] |= (uint8_t)(1 << (bit % 8));
      }
      d.len[d.frames] = (uint8_t)(bit / 8);
      d.frames++;
    }
    start = i + 1;
  }
  *out = d;
  return d.frames > 0;
}

const char* modeName(Mode m) {
  switch (m) {
    case Mode::Auto: return "auto";
    case Mode::Dry: return "dry";
    case Mode::Cool: return "cool";
    case Mode::Heat: return "heat";
    case Mode::AirClean: return "air_clean";
  }
  return "?";
}

const char* fanName(Fan f) {
  static const char* names[] = {"auto", "quiet", "1", "2", "3", "4", "5"};
  return (uint8_t)f < 7 ? names[(uint8_t)f] : "?";
}

}  // namespace daikin
