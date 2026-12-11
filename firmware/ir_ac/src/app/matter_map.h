// mattermap: the Matter Room-AC configuration (Thermostat + FanControl) derived from a model, and conversion
// between the AC state and Matter attribute values. No Arduino / Matter SDK dependency (built on the PC too).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "irdef/codec.h"
#include "irdef/model.h"

namespace mattermap {

// Matter values.
constexpr uint8_t kSysOff = 0, kSysAuto = 1, kSysCool = 3, kSysHeat = 4, kSysFanOnly = 7, kSysDry = 8;
constexpr uint8_t kFanOff = 0, kFanLow = 1, kFanMedium = 2, kFanHigh = 3, kFanAuto = 5;

struct Config {
  bool mode[5] = {false, false, false, false, false};  // auto, cool, heat, dry, fan: does the model have it
  bool coolTemp = false, heatTemp = false;             // does `temp` apply in cool / heat
  int16_t coolMin = 0, coolMax = 0, heatMin = 0, heatMax = 0;  // 0.01 degC
  bool fanAuto = false;                                 // the model's fan has `auto`
  std::vector<std::string> speeds;                      // value names of speeds 1..N (names that are numbers)
};

// Needs power (bool), mode (enum), temp (int), fan (enum). Error codes: missing_field, wrong_type.
bool buildConfig(const irdef::Model& m, Config& c, irdef::Error& err);

struct Attrs {
  bool on = false;
  uint8_t systemMode = kSysOff;
  // Setpoints in 0.01 degC. In a mode that does not use one (or without temp), a default clamped to the range:
  // the caller should only write the setpoint of the active mode.
  int16_t coolSp = 0, heatSp = 0;
  uint8_t fanMode = kFanAuto;
  uint8_t speed = 0;  // 1..N; 0 while the fan is auto
};

// power false -> SystemMode Off. A fan value that is not a number (e.g. `quiet`) is speed 1.
Attrs toAttrs(const Config& c, const irdef::State& s);

struct HomeWrite {
  bool hasOnOff = false;
  bool on = false;
  bool hasMode = false;
  uint8_t systemMode = 0;
  bool hasCoolSp = false;
  int16_t coolSp = 0;
  bool hasHeatSp = false;
  int16_t heatSp = 0;
  bool hasFanMode = false;
  uint8_t fanMode = 0;
  bool hasSpeed = false;
  uint8_t speed = 0;
};

// The change to hand to acstate::change. SystemMode written: it decides power and mode (Off = power off, mode
// kept); OnOff alone decides power. Fan: the caller sets only the one written last (if both are set, speed wins).
// Setpoints are rounded to degrees (0.5 up) and clamped to the range of the mode the state ends up in; nothing is
// set where `temp` is not used.
irdef::State toChange(const Config& c, const irdef::State& cur, const HomeWrite& w);

// Which setpoint attribute the caller must read to complete `w`. When Home writes only SystemMode (cool / heat)
// and not that mode's setpoint, the state must take the setpoint attribute's current value (the old firmware did
// this too); otherwise it would keep the previous mode's temperature. The caller reads the attribute, sets
// hasCoolSp / hasHeatSp and the value, then calls toChange.
enum ReadSetpoint { kReadNone = 0, kReadCoolSp = 1, kReadHeatSp = 2 };
ReadSetpoint setpointToRead(const Config& c, const HomeWrite& w);

// ---- Fan slider (PercentSetting) <-> auto / speed ----
// With `auto` and N >= 1 speeds, the percent range is cut into N+1 bands of equal width (band b = ceil(pct*(N+1)/100)):
// the lowest is auto, the others are speeds 1..N. Without `auto` it is N bands (speed = ceil(pct*N/100)).
// 0 (stop the fan), above 100 and null are ignored (kNone), as is a model with no numeric speeds.
struct FanPick {
  enum Kind { kNone = 0, kAuto = 1, kStep = 2 };
  Kind kind = kNone;
  uint8_t step = 0;  // 1..N when kind == kStep
};
FanPick speedFromPercent(const Config& c, int pct);

// Fills `w` from a PercentSetting value: auto -> hasFanMode / kFanAuto, a speed -> hasSpeed. false (w untouched)
// when the value is ignored.
bool setFanFromPercent(const Config& c, int pct, HomeWrite& w);

// The PercentSetting / PercentCurrent value for a state: the top of its band (auto: the top of the auto band,
// speed k: the top of band k; speed N is 100). speedFromPercent maps it back to the same auto / speed.
// 0 when the model has no numeric speeds.
uint8_t percentOf(const Config& c, const Attrs& a);

// ---- Setpoint memory: the last setpoint of cool and heat (0.01 degC) ----
// Home writes the previous mode's temperature into the target mode's setpoint when it switches mode. When
// the SystemMode written is cool / heat and differs from the state's mode, useRemembered replaces the written
// setpoint of the target mode (or adds it) with the remembered one. Same-mode writes, setpoint-only writes and other
// modes are left alone; without a remembered value the written one stays.
struct SetpointMemory {
  bool hasCool = false, hasHeat = false;
  int16_t cool = 0, heat = 0;
};
// At start: the state's temp for its own mode, the attribute default (toAttrs) for the other one.
SetpointMemory seedMemory(const Config& c, const irdef::State& s);
// After the state became `s`: updates the entry of the mode `s` is in (if it uses temp).
void remember(const Config& c, const irdef::State& s, SetpointMemory& mem);
void useRemembered(const Config& c, const irdef::State& cur, const SetpointMemory& mem, HomeWrite& w);

}  // namespace mattermap
