#include "room_temp.h"

namespace roomtemp {

namespace {

constexpr int16_t kMinCentiC = -2000;
constexpr int16_t kMaxCentiC = 6000;

Reading g_cur = {FIXED_CENTI_C, Source::Fixed, 0};
Listener g_listener = nullptr;

void set(const Reading& r) {
  const bool changed = r.centiC != g_cur.centiC || r.src != g_cur.src;
  g_cur = r;
  if (changed && g_listener) g_listener(r);
}

}  // namespace

const char* sourceName(Source s) {
  switch (s) {
    case Source::Fixed: return "fixed";
    case Source::Manual: return "manual";
    case Source::MatterBinding: return "matter_binding";
    case Source::Grove: return "grove";
  }
  return "?";
}

void setListener(Listener l) { g_listener = l; }

bool submit(Source src, int16_t centiC, uint32_t nowMs) {
  if (centiC < kMinCentiC || centiC > kMaxCentiC) return false;  // not a plausible room temperature
  set({centiC, src, nowMs});
  return true;
}

void poll(uint32_t nowMs) {
  if (g_cur.src != Source::Fixed && nowMs - g_cur.atMs > STALE_MS) {
    set({FIXED_CENTI_C, Source::Fixed, 0});
  }
}

void reset() { set({FIXED_CENTI_C, Source::Fixed, 0}); }

Reading current() { return g_cur; }

int16_t centiC() { return g_cur.centiC; }

}  // namespace roomtemp
