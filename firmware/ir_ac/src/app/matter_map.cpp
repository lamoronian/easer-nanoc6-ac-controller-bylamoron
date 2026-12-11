#include "matter_map.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <variant>

namespace mattermap {

namespace {

using irdef::Field;
using irdef::FieldType;

const char* const kModeNames[5] = {"auto", "cool", "heat", "dry", "fan"};
const uint8_t kModeSys[5] = {kSysAuto, kSysCool, kSysHeat, kSysDry, kSysFanOnly};

bool setErr(irdef::Error& e, const char* code, const std::string& msg) {
  e.code = code;
  e.message = msg;
  return false;
}

bool isNumber(const std::string& s) {
  if (s.empty() || s.size() > 3) return false;
  for (char ch : s)
    if (!std::isdigit(static_cast<unsigned char>(ch))) return false;
  return true;
}

// Does `f` apply while mode == modeName? Only the `mode` term of `when` is looked at.
bool appliesIn(const Field& f, const char* modeName) {
  if (f.when.empty()) return true;
  for (const auto& t : f.when) {
    if (t.field != "mode") continue;
    bool hit = false;
    for (const auto& v : t.values)
      if (v.is_name && v.name == modeName) hit = true;
    if (!hit) return false;
  }
  return true;
}

// Range (0.01 degC) of `temp` in a mode: the mode's `ranges` entry, else min/max.
bool rangeOf(const Field& f, const char* modeName, int16_t& lo, int16_t& hi) {
  long long mn = f.min, mx = f.max;
  bool have = f.has_min && f.has_max;
  for (const auto& r : f.ranges)
    if (r.mode == modeName) {
      mn = r.min;
      mx = r.max;
      have = true;
    }
  if (!have) return false;
  lo = static_cast<int16_t>(mn * 100);
  hi = static_cast<int16_t>(mx * 100);
  return true;
}

int modeIndex(const std::string& name) {
  for (int i = 0; i < 5; i++)
    if (name == kModeNames[i]) return i;
  return -1;
}

const std::string* strOf(const irdef::State& s, const char* k) {
  auto it = s.find(k);
  return it == s.end() ? nullptr : std::get_if<std::string>(&it->second);
}

int speedIndexOf(const Config& c, const std::string& fan) {  // 1..N, or 0
  for (size_t i = 0; i < c.speeds.size(); i++)
    if (c.speeds[i] == fan) return static_cast<int>(i) + 1;
  return 0;
}

int16_t clamp16(int v, int lo, int hi) { return static_cast<int16_t>(v < lo ? lo : v > hi ? hi : v); }

// 0.01 degC -> whole degrees, 0.5 rounds up (also below zero).
int roundDegrees(int centi) {
  int q = centi / 100, r = centi % 100;
  if (r < 0) {
    r += 100;
    q -= 1;
  }
  return r >= 50 ? q + 1 : q;
}

}  // namespace

bool buildConfig(const irdef::Model& m, Config& out, irdef::Error& err) {
  const Field* power = m.field("power");
  const Field* mode = m.field("mode");
  const Field* temp = m.field("temp");
  const Field* fan = m.field("fan");
  const struct {
    const Field* f;
    const char* name;
    FieldType type;
  } need[4] = {{power, "power", FieldType::Bool}, {mode, "mode", FieldType::Enum},
               {temp, "temp", FieldType::Int},    {fan, "fan", FieldType::Enum}};
  for (const auto& n : need) {
    if (!n.f) return setErr(err, "missing_field", std::string("the model has no field `") + n.name + "`");
    if (n.f->type != n.type) return setErr(err, "wrong_type", std::string("field `") + n.name + "` has the wrong type");
  }

  Config c;
  for (int i = 0; i < 5; i++) c.mode[i] = mode->enumValue(kModeNames[i]) != nullptr;
  c.coolTemp = c.mode[1] && appliesIn(*temp, "cool") && rangeOf(*temp, "cool", c.coolMin, c.coolMax);
  c.heatTemp = c.mode[2] && appliesIn(*temp, "heat") && rangeOf(*temp, "heat", c.heatMin, c.heatMax);
  c.fanAuto = fan->enumValue("auto") != nullptr;
  for (const auto& v : fan->values)
    if (isNumber(v.name)) c.speeds.push_back(v.name);
  std::sort(c.speeds.begin(), c.speeds.end(), [](const std::string& a, const std::string& b) {
    return std::atoi(a.c_str()) < std::atoi(b.c_str());
  });
  // The percent bands (speeds + auto) must fit in 100 so each band has a % of its own: with `auto`, at most 99 speeds.
  if (c.fanAuto && c.speeds.size() > 99) c.speeds.resize(99);
  out = c;
  return true;
}

Attrs toAttrs(const Config& c, const irdef::State& s) {
  Attrs a;
  auto pw = s.find("power");
  const bool* p = pw == s.end() ? nullptr : std::get_if<bool>(&pw->second);
  a.on = p && *p;
  const std::string* mode = strOf(s, "mode");
  const int mi = mode ? modeIndex(*mode) : -1;
  a.systemMode = !a.on ? kSysOff : mi >= 0 ? kModeSys[mi] : kSysCool;

  // Setpoints: the active mode's temp, else a default inside the range.
  a.coolSp = c.coolTemp ? clamp16(2600, c.coolMin, c.coolMax) : 2600;
  a.heatSp = c.heatTemp ? clamp16(2000, c.heatMin, c.heatMax) : 2000;
  auto tp = s.find("temp");
  const int32_t* t = tp == s.end() ? nullptr : std::get_if<int32_t>(&tp->second);
  if (t) {
    if (mi == 1 && c.coolTemp) a.coolSp = clamp16(*t * 100, c.coolMin, c.coolMax);
    if (mi == 2 && c.heatTemp) a.heatSp = clamp16(*t * 100, c.heatMin, c.heatMax);
  }

  const std::string* fan = strOf(s, "fan");
  if (fan && *fan == "auto" && c.fanAuto) {
    a.fanMode = kFanAuto;
    a.speed = 0;
  } else {
    const int n = static_cast<int>(c.speeds.size());
    int sp = fan ? speedIndexOf(c, *fan) : 0;
    if (sp < 1) sp = 1;  // quiet and the like are shown as speed 1
    a.speed = static_cast<uint8_t>(sp);
    const int pct = n > 0 ? sp * 100 / n : 100;
    a.fanMode = pct <= 33 ? kFanLow : pct <= 66 ? kFanMedium : kFanHigh;
  }
  return a;
}

ReadSetpoint setpointToRead(const Config& c, const HomeWrite& w) {
  if (!w.hasMode) return kReadNone;
  if (w.systemMode == kSysCool && c.mode[1] && c.coolTemp && !w.hasCoolSp) return kReadCoolSp;
  if (w.systemMode == kSysHeat && c.mode[2] && c.heatTemp && !w.hasHeatSp) return kReadHeatSp;
  return kReadNone;
}

irdef::State toChange(const Config& c, const irdef::State& cur, const HomeWrite& w) {
  irdef::State chg;

  // Power: SystemMode written -> it decides (Off = stop, anything else = run); OnOff alone -> OnOff.
  if (w.hasMode) chg["power"] = w.systemMode != kSysOff;
  else if (w.hasOnOff) chg["power"] = w.on;

  // Mode: anything but Off, if the model has it. (Off keeps the previous mode.)
  int mi = -1;
  if (const std::string* curMode = strOf(cur, "mode")) mi = modeIndex(*curMode);
  if (w.hasMode && w.systemMode != kSysOff) {
    for (int i = 0; i < 5; i++)
      if (kModeSys[i] == w.systemMode && c.mode[i]) {
        chg["mode"] = std::string(kModeNames[i]);
        mi = i;
      }
  }

  // Setpoint of the mode the state ends up in; rounded to degrees and clamped to that mode's range.
  if (mi == 1 && c.coolTemp && w.hasCoolSp)
    chg["temp"] = static_cast<int32_t>(clamp16(roundDegrees(w.coolSp), c.coolMin / 100, c.coolMax / 100));
  else if (mi == 2 && c.heatTemp && w.hasHeatSp)
    chg["temp"] = static_cast<int32_t>(clamp16(roundDegrees(w.heatSp), c.heatMin / 100, c.heatMax / 100));

  // Fan: the one written last (speed wins if both are given).
  const int n = static_cast<int>(c.speeds.size());
  if (w.hasSpeed) {
    if (w.speed > 0 && n > 0) chg["fan"] = c.speeds[std::min<int>(w.speed, n) - 1];
  } else if (w.hasFanMode) {
    if (w.fanMode == kFanAuto) {
      if (c.fanAuto) chg["fan"] = std::string("auto");
    } else if (n > 0) {
      if (w.fanMode == kFanLow) chg["fan"] = c.speeds[0];
      else if (w.fanMode == kFanMedium) chg["fan"] = c.speeds[(n + 1) / 2 - 1];
      else if (w.fanMode == kFanHigh) chg["fan"] = c.speeds[n - 1];
      // Off: the AC cannot stop its fan, so nothing changes.
    }
  }
  return chg;
}

namespace {
// Number of bands the percent range is cut into: speeds, plus one for auto.
int bandCount(const Config& c) { return static_cast<int>(c.speeds.size()) + (c.fanAuto ? 1 : 0); }
}  // namespace

FanPick speedFromPercent(const Config& c, int pct) {
  FanPick p;
  const int n = static_cast<int>(c.speeds.size());
  if (n < 1 || pct < 1 || pct > 100) return p;
  const int bands = bandCount(c);
  const int band = (pct * bands + 99) / 100;  // 1..bands
  if (c.fanAuto && band == 1) {
    p.kind = FanPick::kAuto;
  } else {
    p.kind = FanPick::kStep;
    p.step = static_cast<uint8_t>(c.fanAuto ? band - 1 : band);
  }
  return p;
}

bool setFanFromPercent(const Config& c, int pct, HomeWrite& w) {
  const FanPick p = speedFromPercent(c, pct);
  if (p.kind == FanPick::kAuto) {
    w.hasFanMode = true;
    w.fanMode = kFanAuto;
    return true;
  }
  if (p.kind == FanPick::kStep) {
    w.hasSpeed = true;
    w.speed = p.step;
    return true;
  }
  return false;
}

uint8_t percentOf(const Config& c, const Attrs& a) {
  const int n = static_cast<int>(c.speeds.size());
  if (n < 1) return 0;
  const int bands = bandCount(c);
  int band;  // 1..bands
  if (c.fanAuto) band = a.fanMode == kFanAuto ? 1 : std::min<int>(std::max<int>(a.speed, 1), n) + 1;
  else band = std::min<int>(std::max<int>(a.speed, 1), n);
  return static_cast<uint8_t>(band >= bands ? 100 : band * 100 / bands);
}

SetpointMemory seedMemory(const Config& c, const irdef::State& s) {
  const Attrs a = toAttrs(c, s);
  SetpointMemory m;
  m.hasCool = c.coolTemp;
  m.hasHeat = c.heatTemp;
  m.cool = a.coolSp;
  m.heat = a.heatSp;
  return m;
}

void remember(const Config& c, const irdef::State& s, SetpointMemory& mem) {
  const std::string* mode = strOf(s, "mode");
  const int mi = mode ? modeIndex(*mode) : -1;
  auto tp = s.find("temp");
  const int32_t* t = tp == s.end() ? nullptr : std::get_if<int32_t>(&tp->second);
  if (!t) return;
  if (mi == 1 && c.coolTemp) {
    mem.hasCool = true;
    mem.cool = clamp16(*t * 100, c.coolMin, c.coolMax);
  } else if (mi == 2 && c.heatTemp) {
    mem.hasHeat = true;
    mem.heat = clamp16(*t * 100, c.heatMin, c.heatMax);
  }
}

void useRemembered(const Config& c, const irdef::State& cur, const SetpointMemory& mem, HomeWrite& w) {
  if (!w.hasMode) return;
  const std::string* curMode = strOf(cur, "mode");
  const int ci = curMode ? modeIndex(*curMode) : -1;
  if (w.systemMode == kSysCool && c.mode[1] && c.coolTemp && ci != 1 && mem.hasCool) {
    w.hasCoolSp = true;
    w.coolSp = mem.cool;
  } else if (w.systemMode == kSysHeat && c.mode[2] && c.heatTemp && ci != 2 && mem.hasHeat) {
    w.hasHeatSp = true;
    w.heatSp = mem.heat;
  }
}

}  // namespace mattermap
