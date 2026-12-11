// roomtemp: the single entry point for the room temperature shown to Matter (Thermostat LocalTemperature).
// The value comes from one of several sources (fixed 25.00 degC, manual, a Matter thermometer bound via
// Binding, a Grove sensor). Never null: Apple Home marks the accessory "No Response" when it is null, so
// a fixed value is shown whenever no source has a fresh reading.
// No Arduino / Matter SDK dependency: time is passed in (nowMs), and logging is the listener's job.
#pragma once
#include <cstdint>

namespace roomtemp {

enum class Source : uint8_t { Fixed, Manual, MatterBinding, Grove };

constexpr int16_t FIXED_CENTI_C = 2500;      // 25.00 degC
constexpr uint32_t STALE_MS = 3600000;       // no update for 1 hour -> back to the fixed value

struct Reading {
  int16_t centiC;  // 0.01 degC
  Source src;
  uint32_t atMs;   // when it was received (caller's clock). 0 for the fixed value
};

// Called only when the value or the source changes.
using Listener = void (*)(const Reading&);
void setListener(Listener l);

const char* sourceName(Source s);  // "fixed" / "manual" / "matter_binding" / "grove"

// Takes a reading. Returns false (and ignores it) when outside -2000..6000 (-20.00..60.00 degC).
bool submit(Source src, int16_t centiC, uint32_t nowMs);
// Back to the fixed value when a non-fixed reading is older than STALE_MS (unsigned subtraction, wrap safe).
void poll(uint32_t nowMs);
// Back to the fixed value (e.g. the thermometer was removed). Notifies like any other change.
void reset();

Reading current();
int16_t centiC();  // current().centiC; what matter_app.cpp reads

}  // namespace roomtemp
