// mattermap: Matter Room-AC configuration derived from a model, and AC state <-> Matter attribute conversion
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "app/ac_state.h"
#include "app/matter_map.h"
#include "irdef/model.h"
#include "minitest.h"

namespace {

using irdef::Error;
using irdef::Model;
using irdef::State;
using mattermap::Attrs;
using mattermap::Config;
using mattermap::HomeWrite;

const Model& arc() {
  static Model m;
  static bool loaded = false;
  if (!loaded) {
    std::ifstream f("build/arc469a19.json", std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    Error e;
    if (!irdef::loadModel(ss.str().c_str(), m, e)) {
      std::cerr << "cannot load build/arc469a19.json: " << e.code << ": " << e.message << "\n";
      std::abort();
    }
    loaded = true;
  }
  return m;
}

// No dry/fan mode, fan = auto/"1"/"2"/"3", temp has no `ranges`.
const char* kSmall = R"({
  "schema": 1, "model": "small",
  "timings": { "t": { "carrier_hz": 38000, "header": [3000, 1500], "bit_mark": 400,
                      "zero_space": 400, "one_space": 1200, "frame_gap": 20000, "bit_order": "lsb" } },
  "frames": { "A": { "length": 6, "checksum": { "type": "sum8" } } },
  "state": { "frames": ["A"], "protocol": { "timing": "t" } },
  "fields": {
    "power": { "type": "bool", "frame": "A", "bit": 8, "default": false },
    "mode":  { "type": "enum", "frame": "A", "bit": 12, "width": 4, "values": { "auto": 0, "cool": 3, "heat": 4 }, "default": "cool" },
    "temp":  { "type": "int", "frame": "A", "bit": 16, "width": 8, "min": 18, "max": 30, "default": 26 },
    "fan":   { "type": "enum", "frame": "A", "bit": 24, "width": 4, "values": { "auto": 10, "1": 1, "2": 2, "3": 3 }, "default": "auto" }
  }
})";

Config cfgOf(const Model& m) {
  Config c;
  Error e;
  if (!mattermap::buildConfig(m, c, e)) {
    std::cerr << "buildConfig: " << e.code << ": " << e.message << '\n';
    std::abort();
  }
  return c;
}

State stateOf(const Model& m, bool power, const char* mode, const char* fan, int temp = 26) {
  State s = acstate::initialState(m);
  s["power"] = power;
  s["mode"] = std::string(mode);
  s["fan"] = std::string(fan);
  s["temp"] = int32_t(temp);
  return s;
}

std::string str(const State& s, const char* k) { return std::get<std::string>(s.at(k)); }
int32_t num(const State& s, const char* k) { return std::get<int32_t>(s.at(k)); }
bool flag(const State& s, const char* k) { return std::get<bool>(s.at(k)); }

}  // namespace

TEST(config_arc469a19) {
  Config c = cfgOf(arc());
  ASSERT_TRUE(c.mode[0] && c.mode[1] && c.mode[2] && c.mode[3] && c.mode[4]);
  ASSERT_TRUE(c.coolTemp);
  ASSERT_TRUE(c.heatTemp);
  ASSERT_EQ(int(c.coolMin), 1800);
  ASSERT_EQ(int(c.coolMax), 3200);
  ASSERT_EQ(int(c.heatMin), 1400);
  ASSERT_EQ(int(c.heatMax), 3000);
  ASSERT_TRUE(c.fanAuto);
  ASSERT_EQ(c.speeds, (std::vector<std::string>{"1", "2", "3", "4", "5"}));
}

TEST(config_small_model) {
  Model m;
  Error e;
  ASSERT_TRUE(irdef::loadModel(kSmall, m, e));
  Config c = cfgOf(m);
  ASSERT_TRUE(c.mode[0]);
  ASSERT_TRUE(c.mode[1]);
  ASSERT_TRUE(c.mode[2]);
  ASSERT_TRUE(!c.mode[3]);
  ASSERT_TRUE(!c.mode[4]);
  ASSERT_TRUE(c.coolTemp && c.heatTemp);
  ASSERT_EQ(int(c.coolMin), 1800);
  ASSERT_EQ(int(c.coolMax), 3000);
  ASSERT_EQ(int(c.heatMin), 1800);
  ASSERT_EQ(int(c.heatMax), 3000);
  ASSERT_TRUE(c.fanAuto);
  ASSERT_EQ(c.speeds.size(), size_t(3));
  ASSERT_EQ(c.speeds, (std::vector<std::string>{"1", "2", "3"}));
}

TEST(config_wrong_field_kind_is_an_error) {
  Model m;
  Error e;
  ASSERT_TRUE(irdef::loadModel(kSmall, m, e));
  // The loader already insists on these types; buildConfig still refuses a hand-built model with the wrong kind.
  for (auto& f : m.fields)
    if (f.name == "temp") f.type = irdef::FieldType::Enum;
  Config c;
  ASSERT_TRUE(!mattermap::buildConfig(m, c, e));
  ASSERT_TRUE(!e.code.empty());
  ASSERT_TRUE(!e.message.empty());
}

TEST(to_attrs_quiet_is_speed_1) {
  const Model& m = arc();
  Config c = cfgOf(m);
  Attrs a = mattermap::toAttrs(c, stateOf(m, true, "cool", "quiet", 24));
  ASSERT_TRUE(a.on);
  ASSERT_EQ(int(a.systemMode), 3);
  ASSERT_EQ(int(a.speed), 1);
  ASSERT_EQ(int(a.fanMode), 1);  // Low
  ASSERT_EQ(int(a.coolSp), 2400);
  Attrs b = mattermap::toAttrs(c, stateOf(m, true, "heat", "5", 22));
  ASSERT_EQ(int(b.systemMode), 4);
  ASSERT_EQ(int(b.heatSp), 2200);
  ASSERT_EQ(int(b.speed), 5);
  ASSERT_EQ(int(b.fanMode), 3);  // High
  Attrs d = mattermap::toAttrs(c, stateOf(m, true, "dry", "auto"));
  ASSERT_EQ(int(d.systemMode), 8);
  ASSERT_EQ(int(d.fanMode), 5);  // Auto
  Attrs f = mattermap::toAttrs(c, stateOf(m, true, "fan", "3"));
  ASSERT_EQ(int(f.systemMode), 7);
  ASSERT_EQ(int(f.fanMode), 2);  // Medium
}

TEST(to_attrs_power_off_is_system_off) {
  const Model& m = arc();
  Config c = cfgOf(m);
  Attrs a = mattermap::toAttrs(c, stateOf(m, false, "cool", "auto"));
  ASSERT_TRUE(!a.on);
  ASSERT_EQ(int(a.systemMode), 0);
}

TEST(to_change_cool_setpoint) {
  const Model& m = arc();
  Config c = cfgOf(m);
  State cur = stateOf(m, true, "cool", "auto", 26);
  HomeWrite w;
  w.hasCoolSp = true;
  w.coolSp = 2449;
  State chg = mattermap::toChange(c, cur, w);
  ASSERT_EQ(num(chg, "temp"), 24);
  ASSERT_EQ(chg.size(), size_t(1));
}

TEST(to_change_setpoint_clamped) {
  const Model& m = arc();
  Config c = cfgOf(m);
  HomeWrite w;
  w.hasCoolSp = true;
  w.coolSp = 1000;
  ASSERT_EQ(num(mattermap::toChange(c, stateOf(m, true, "cool", "auto"), w), "temp"), 18);
  HomeWrite h;
  h.hasHeatSp = true;
  h.heatSp = 3500;
  ASSERT_EQ(num(mattermap::toChange(c, stateOf(m, true, "heat", "auto"), h), "temp"), 30);
}

TEST(to_change_setpoint_ignored_in_auto) {
  const Model& m = arc();
  Config c = cfgOf(m);
  HomeWrite w;
  w.hasCoolSp = true;
  w.coolSp = 2200;
  State chg = mattermap::toChange(c, stateOf(m, true, "auto", "auto"), w);
  ASSERT_TRUE(chg.count("temp") == 0);
  // Same when the write itself moves to a mode without temp (dry).
  HomeWrite d;
  d.hasMode = true;
  d.systemMode = 8;
  d.hasCoolSp = true;
  d.coolSp = 2200;
  State chg2 = mattermap::toChange(c, stateOf(m, true, "cool", "auto"), d);
  ASSERT_EQ(str(chg2, "mode"), std::string("dry"));
  ASSERT_TRUE(chg2.count("temp") == 0);
}

TEST(to_change_fan_mode_medium) {
  const Model& m = arc();
  Config c = cfgOf(m);
  State cur = stateOf(m, true, "cool", "auto");
  HomeWrite w;
  w.hasFanMode = true;
  w.fanMode = 2;
  ASSERT_EQ(str(mattermap::toChange(c, cur, w), "fan"), std::string("3"));
  w.fanMode = 1;
  ASSERT_EQ(str(mattermap::toChange(c, cur, w), "fan"), std::string("1"));
  w.fanMode = 3;
  ASSERT_EQ(str(mattermap::toChange(c, cur, w), "fan"), std::string("5"));
  w.fanMode = 5;
  ASSERT_EQ(str(mattermap::toChange(c, cur, w), "fan"), std::string("auto"));
  w.fanMode = 0;  // Off: the AC cannot stop its fan, so nothing changes
  ASSERT_TRUE(mattermap::toChange(c, cur, w).count("fan") == 0);
  HomeWrite sp;
  sp.hasSpeed = true;
  sp.speed = 4;
  ASSERT_EQ(str(mattermap::toChange(c, cur, sp), "fan"), std::string("4"));
  sp.speed = 9;  // out of range: clamped to N
  ASSERT_EQ(str(mattermap::toChange(c, cur, sp), "fan"), std::string("5"));
}

TEST(to_change_power_and_mode) {
  const Model& m = arc();
  Config c = cfgOf(m);
  State cur = stateOf(m, true, "cool", "auto");
  HomeWrite off;
  off.hasMode = true;
  off.systemMode = 0;
  State a = mattermap::toChange(c, cur, off);
  ASSERT_TRUE(!flag(a, "power"));
  ASSERT_TRUE(a.count("mode") == 0);  // the mode is remembered
  HomeWrite heat;
  heat.hasMode = true;
  heat.systemMode = 4;
  State b = mattermap::toChange(c, stateOf(m, false, "cool", "auto"), heat);
  ASSERT_TRUE(flag(b, "power"));
  ASSERT_EQ(str(b, "mode"), std::string("heat"));
  // OnOff alone follows OnOff; with a SystemMode write, SystemMode wins.
  HomeWrite on;
  on.hasOnOff = true;
  on.on = true;
  ASSERT_TRUE(flag(mattermap::toChange(c, stateOf(m, false, "cool", "auto"), on), "power"));
  HomeWrite both;
  both.hasOnOff = true;
  both.on = true;
  both.hasMode = true;
  both.systemMode = 0;
  ASSERT_TRUE(!flag(mattermap::toChange(c, cur, both), "power"));
  // A mode the model does not have is not set (power still follows).
  Model sm;
  Error e;
  ASSERT_TRUE(irdef::loadModel(kSmall, sm, e));
  Config sc = cfgOf(sm);
  HomeWrite dry;
  dry.hasMode = true;
  dry.systemMode = 8;
  State d = mattermap::toChange(sc, stateOf(sm, false, "cool", "auto"), dry);
  ASSERT_TRUE(d.count("mode") == 0);
}

TEST(to_change_then_acstate) {
  const Model& m = arc();
  Config c = cfgOf(m);
  State cur = stateOf(m, true, "cool", "auto", 32);  // cool allows up to 32
  // Heat with a 35 degree request: clamped to 30, and acstate::change accepts it (rules included).
  HomeWrite w;
  w.hasMode = true;
  w.systemMode = 4;
  w.hasHeatSp = true;
  w.heatSp = 3500;
  w.hasFanMode = true;
  w.fanMode = 3;
  State chg = mattermap::toChange(c, cur, w);
  ASSERT_EQ(num(chg, "temp"), 30);
  State out;
  Error e;
  ASSERT_TRUE(acstate::change(m, cur, chg, out, e));
  ASSERT_EQ(str(out, "mode"), std::string("heat"));
  ASSERT_EQ(num(out, "temp"), 30);
  ASSERT_EQ(str(out, "fan"), std::string("5"));
  // Every Matter-reachable value is accepted for every mode, at the extremes.
  for (int sm : {1, 3, 4, 7, 8}) {
    for (int sp : {-32768, 0, 1800, 2449, 3200, 32767}) {
      HomeWrite x;
      x.hasMode = true;
      x.systemMode = uint8_t(sm);
      x.hasCoolSp = x.hasHeatSp = true;
      x.coolSp = x.heatSp = int16_t(sp);
      State o;
      ASSERT_TRUE(acstate::change(m, cur, mattermap::toChange(c, cur, x), o, e));
    }
  }
}

// Only the mode is written in Home: the setpoint of the mode it moves to must be read from its attribute.
TEST(setpoint_to_read_on_mode_only_change) {
  const Model& m = arc();
  Config c = cfgOf(m);
  HomeWrite w;
  w.hasMode = true;
  w.systemMode = 3;  // Cool
  ASSERT_EQ(int(mattermap::setpointToRead(c, w)), int(mattermap::kReadCoolSp));
  w.systemMode = 4;  // Heat
  ASSERT_EQ(int(mattermap::setpointToRead(c, w)), int(mattermap::kReadHeatSp));
  // Modes without a setpoint, Off, and no mode write: nothing to read.
  for (uint8_t sys : {0, 1, 7, 8}) {
    w.systemMode = sys;
    ASSERT_EQ(int(mattermap::setpointToRead(c, w)), int(mattermap::kReadNone));
  }
  HomeWrite none;
  ASSERT_EQ(int(mattermap::setpointToRead(c, none)), int(mattermap::kReadNone));
  // The target mode's setpoint was written in the same batch: no need to read it.
  HomeWrite both;
  both.hasMode = true;
  both.systemMode = 3;
  both.hasCoolSp = true;
  both.coolSp = 2400;
  ASSERT_EQ(int(mattermap::setpointToRead(c, both)), int(mattermap::kReadNone));
  // Only the other mode's setpoint was written: still read the target's.
  HomeWrite other;
  other.hasMode = true;
  other.systemMode = 3;
  other.hasHeatSp = true;
  other.heatSp = 2000;
  ASSERT_EQ(int(mattermap::setpointToRead(c, other)), int(mattermap::kReadCoolSp));
}

TEST(mode_only_change_uses_target_mode_setpoint) {
  const Model& m = arc();
  Config c = cfgOf(m);
  // Heat 20 (cool setpoint attribute still 26) -> Home writes only SystemMode = Cool.
  State cur = stateOf(m, true, "heat", "auto", 20);
  HomeWrite w;
  w.hasMode = true;
  w.systemMode = 3;
  ASSERT_EQ(int(mattermap::setpointToRead(c, w)), int(mattermap::kReadCoolSp));
  w.hasCoolSp = true;  // what matter_app does after reading the cool attribute
  w.coolSp = 2600;
  State chg = mattermap::toChange(c, cur, w);
  ASSERT_EQ(str(chg, "mode"), std::string("cool"));
  ASSERT_EQ(num(chg, "temp"), 26);
  // And the reverse: Cool 26 (heat setpoint attribute 20) -> Heat.
  State cur2 = stateOf(m, true, "cool", "auto", 26);
  HomeWrite h;
  h.hasMode = true;
  h.systemMode = 4;
  ASSERT_EQ(int(mattermap::setpointToRead(c, h)), int(mattermap::kReadHeatSp));
  h.hasHeatSp = true;
  h.heatSp = 2000;
  State chg2 = mattermap::toChange(c, cur2, h);
  ASSERT_EQ(str(chg2, "mode"), std::string("heat"));
  ASSERT_EQ(num(chg2, "temp"), 20);
}

TEST(mode_only_change_to_setpointless_mode_adds_no_temp) {
  const Model& m = arc();
  Config c = cfgOf(m);
  State cur = stateOf(m, true, "cool", "auto", 24);
  for (uint8_t sys : {1, 7, 8}) {  // auto, fan only, dry
    HomeWrite w;
    w.hasMode = true;
    w.systemMode = sys;
    ASSERT_EQ(int(mattermap::setpointToRead(c, w)), int(mattermap::kReadNone));
    ASSERT_TRUE(mattermap::toChange(c, cur, w).count("temp") == 0);
  }
}

// ---- U1: the lowest band of the fan slider is `auto` ----

TEST(fan_percent_bands_with_auto) {
  const Model& m = arc();  // auto + "1".."5"
  Config c = cfgOf(m);
  ASSERT_TRUE(c.fanAuto);
  ASSERT_EQ(c.speeds.size(), size_t(5));
  using mattermap::FanPick;
  // 1..16 auto, 17..33 -> 1, 34..50 -> 2, 51..66 -> 3, 67..83 -> 4, 84..100 -> 5
  const int edges[6][2] = {{1, 16}, {17, 33}, {34, 50}, {51, 66}, {67, 83}, {84, 100}};
  for (int b = 0; b < 6; b++)
    for (int pct : {edges[b][0], edges[b][1]}) {
      FanPick p = mattermap::speedFromPercent(c, pct);
      if (b == 0) {
        ASSERT_EQ(int(p.kind), int(FanPick::kAuto));
      } else {
        ASSERT_EQ(int(p.kind), int(FanPick::kStep));
        ASSERT_EQ(int(p.step), b);
      }
    }
  ASSERT_EQ(int(mattermap::speedFromPercent(c, 1).kind), int(FanPick::kAuto));
  ASSERT_EQ(int(mattermap::speedFromPercent(c, 16).kind), int(FanPick::kAuto));
  ASSERT_EQ(int(mattermap::speedFromPercent(c, 17).step), 1);
  ASSERT_EQ(int(mattermap::speedFromPercent(c, 100).step), 5);
  // 0 (stop the fan), above 100 and null (0xFF) are ignored.
  ASSERT_EQ(int(mattermap::speedFromPercent(c, 0).kind), int(FanPick::kNone));
  ASSERT_EQ(int(mattermap::speedFromPercent(c, 101).kind), int(FanPick::kNone));
  ASSERT_EQ(int(mattermap::speedFromPercent(c, 255).kind), int(FanPick::kNone));
}

TEST(fan_percent_bands_without_auto_unchanged) {
  const Model& m = arc();
  Config c = cfgOf(m);
  c.fanAuto = false;
  using mattermap::FanPick;
  ASSERT_EQ(int(mattermap::speedFromPercent(c, 1).step), 1);
  ASSERT_EQ(int(mattermap::speedFromPercent(c, 20).step), 1);
  ASSERT_EQ(int(mattermap::speedFromPercent(c, 21).step), 2);
  ASSERT_EQ(int(mattermap::speedFromPercent(c, 100).step), 5);
  for (int pct = 1; pct <= 100; pct++) ASSERT_EQ(int(mattermap::speedFromPercent(c, pct).kind), int(FanPick::kStep));
  ASSERT_EQ(int(mattermap::speedFromPercent(c, 0).kind), int(FanPick::kNone));
  // A model with no numeric speeds has nothing to map to.
  Config none = c;
  none.speeds.clear();
  ASSERT_EQ(int(mattermap::speedFromPercent(none, 50).kind), int(FanPick::kNone));
}

TEST(fan_percent_round_trip) {
  const Model& m = arc();
  Config c = cfgOf(m);
  using mattermap::FanPick;
  for (int withAuto = 0; withAuto < 2; withAuto++) {
    c.fanAuto = withAuto == 1;
    // auto (only when the model has it) and speeds 1..5
    for (const char* fan : {"auto", "1", "2", "3", "4", "5"}) {
      const bool isAuto = std::string(fan) == "auto";
      if (isAuto && !c.fanAuto) continue;
      Attrs a = mattermap::toAttrs(c, stateOf(m, true, "cool", fan));
      const int pct = mattermap::percentOf(c, a);
      ASSERT_TRUE(pct >= 1 && pct <= 100);
      FanPick p = mattermap::speedFromPercent(c, pct);
      if (isAuto) {
        ASSERT_EQ(int(p.kind), int(FanPick::kAuto));
      } else {
        ASSERT_EQ(int(p.kind), int(FanPick::kStep));
        ASSERT_EQ(int(p.step), std::atoi(fan));
      }
    }
  }
  // Representative values with auto: auto 16, then 33, 50, 66, 83, 100.
  c.fanAuto = true;
  ASSERT_EQ(mattermap::percentOf(c, mattermap::toAttrs(c, stateOf(m, true, "cool", "auto"))), 16);
  const int want[5] = {33, 50, 66, 83, 100};
  const char* names[5] = {"1", "2", "3", "4", "5"};
  for (int i = 0; i < 5; i++)
    ASSERT_EQ(mattermap::percentOf(c, mattermap::toAttrs(c, stateOf(m, true, "cool", names[i]))), want[i]);
  // Without auto the values are unchanged: 20, 40, ... 100.
  c.fanAuto = false;
  for (int i = 0; i < 5; i++)
    ASSERT_EQ(mattermap::percentOf(c, mattermap::toAttrs(c, stateOf(m, true, "cool", names[i]))), (i + 1) * 20);
}

TEST(fan_percent_round_trip_small_model) {
  Model m;
  Error e;
  ASSERT_TRUE(irdef::loadModel(kSmall, m, e));  // auto + 1..3
  Config c = cfgOf(m);
  using mattermap::FanPick;
  for (const char* fan : {"auto", "1", "2", "3"}) {
    Attrs a = mattermap::toAttrs(c, stateOf(m, true, "cool", fan));
    FanPick p = mattermap::speedFromPercent(c, mattermap::percentOf(c, a));
    if (std::string(fan) == "auto") ASSERT_EQ(int(p.kind), int(FanPick::kAuto));
    else ASSERT_EQ(int(p.step), std::atoi(fan));
  }
}

TEST(set_fan_from_percent_fills_home_write) {
  const Model& m = arc();
  Config c = cfgOf(m);
  State cur = stateOf(m, true, "cool", "3");
  HomeWrite w;
  ASSERT_TRUE(mattermap::setFanFromPercent(c, 10, w));
  ASSERT_TRUE(w.hasFanMode && !w.hasSpeed);
  ASSERT_EQ(str(mattermap::toChange(c, cur, w), "fan"), std::string("auto"));
  HomeWrite w2;
  ASSERT_TRUE(mattermap::setFanFromPercent(c, 40, w2));
  ASSERT_TRUE(w2.hasSpeed && !w2.hasFanMode);
  ASSERT_EQ(str(mattermap::toChange(c, cur, w2), "fan"), std::string("2"));
  HomeWrite w3;
  ASSERT_TRUE(!mattermap::setFanFromPercent(c, 0, w3));
  ASSERT_TRUE(!w3.hasSpeed && !w3.hasFanMode);
}

// ---- U2: switching cool <-> heat uses the temperature remembered for the target mode ----

TEST(setpoint_memory_seed) {
  const Model& m = arc();
  Config c = cfgOf(m);
  mattermap::SetpointMemory mem = mattermap::seedMemory(c, stateOf(m, true, "cool", "auto", 24));
  ASSERT_TRUE(mem.hasCool && mem.hasHeat);
  ASSERT_EQ(int(mem.cool), 2400);  // the state's temp
  ASSERT_EQ(int(mem.heat), 2000);  // the attribute default of the other mode
  mattermap::SetpointMemory mem2 = mattermap::seedMemory(c, stateOf(m, true, "heat", "auto", 22));
  ASSERT_EQ(int(mem2.heat), 2200);
  ASSERT_EQ(int(mem2.cool), 2600);
  // Remember follows the state; other modes leave it alone.
  mattermap::remember(c, stateOf(m, true, "cool", "auto", 25), mem2);
  ASSERT_EQ(int(mem2.cool), 2500);
  ASSERT_EQ(int(mem2.heat), 2200);
  mattermap::remember(c, stateOf(m, true, "dry", "auto", 18), mem2);
  ASSERT_EQ(int(mem2.cool), 2500);
  ASSERT_EQ(int(mem2.heat), 2200);
  mattermap::remember(c, stateOf(m, false, "heat", "auto", 21), mem2);  // power off still has the mode's temp
  ASSERT_EQ(int(mem2.heat), 2100);
}

TEST(mode_switch_uses_remembered_setpoint) {
  const Model& m = arc();
  Config c = cfgOf(m);
  mattermap::SetpointMemory mem;
  mem.hasCool = mem.hasHeat = true;
  mem.cool = 2600;
  mem.heat = 2000;
  // Cool 26 -> Home writes mode=heat and heat=2600 (the previous mode's temperature): the memory says 20.
  State cur = stateOf(m, true, "cool", "auto", 26);
  HomeWrite w;
  w.hasMode = true;
  w.systemMode = 4;
  w.hasHeatSp = true;
  w.heatSp = 2600;
  mattermap::useRemembered(c, cur, mem, w);
  State chg = mattermap::toChange(c, cur, w);
  ASSERT_EQ(str(chg, "mode"), std::string("heat"));
  ASSERT_EQ(num(chg, "temp"), 20);
  // Heat 20 -> mode=cool and cool=2000 -> 26.
  State cur2 = stateOf(m, true, "heat", "auto", 20);
  HomeWrite h;
  h.hasMode = true;
  h.systemMode = 3;
  h.hasCoolSp = true;
  h.coolSp = 2000;
  mattermap::useRemembered(c, cur2, mem, h);
  ASSERT_EQ(num(mattermap::toChange(c, cur2, h), "temp"), 26);
  // Mode written alone (no setpoint in the batch) also gets the remembered one.
  HomeWrite only;
  only.hasMode = true;
  only.systemMode = 3;
  mattermap::useRemembered(c, cur2, mem, only);
  ASSERT_EQ(num(mattermap::toChange(c, cur2, only), "temp"), 26);
}

TEST(same_mode_write_keeps_written_setpoint) {
  const Model& m = arc();
  Config c = cfgOf(m);
  mattermap::SetpointMemory mem;
  mem.hasCool = mem.hasHeat = true;
  mem.cool = 2600;
  mem.heat = 2000;
  State cur = stateOf(m, true, "cool", "auto", 26);
  HomeWrite w;
  w.hasMode = true;
  w.systemMode = 3;  // same mode (e.g. power on)
  w.hasCoolSp = true;
  w.coolSp = 2400;
  mattermap::useRemembered(c, cur, mem, w);
  ASSERT_EQ(num(mattermap::toChange(c, cur, w), "temp"), 24);
  // A setpoint written alone (no SystemMode) is never replaced.
  HomeWrite sp;
  sp.hasCoolSp = true;
  sp.coolSp = 2300;
  mattermap::useRemembered(c, cur, mem, sp);
  ASSERT_EQ(num(mattermap::toChange(c, cur, sp), "temp"), 23);
}

TEST(mode_switch_to_setpointless_modes_adds_no_temp) {
  const Model& m = arc();
  Config c = cfgOf(m);
  mattermap::SetpointMemory mem;
  mem.hasCool = mem.hasHeat = true;
  mem.cool = 2600;
  mem.heat = 2000;
  State cur = stateOf(m, true, "cool", "auto", 24);
  for (uint8_t sys : {0, 1, 7, 8}) {  // off, auto, fan only, dry
    HomeWrite w;
    w.hasMode = true;
    w.systemMode = sys;
    mattermap::useRemembered(c, cur, mem, w);
    ASSERT_TRUE(!w.hasCoolSp && !w.hasHeatSp);
    ASSERT_TRUE(mattermap::toChange(c, cur, w).count("temp") == 0);
  }
}

TEST(mode_switch_without_memory_uses_written_value) {
  const Model& m = arc();
  Config c = cfgOf(m);
  mattermap::SetpointMemory none;  // nothing remembered
  State cur = stateOf(m, true, "cool", "auto", 26);
  HomeWrite w;
  w.hasMode = true;
  w.systemMode = 4;
  w.hasHeatSp = true;
  w.heatSp = 2300;
  mattermap::useRemembered(c, cur, none, w);
  ASSERT_EQ(num(mattermap::toChange(c, cur, w), "temp"), 23);
  // Only the other mode remembered: still the written value for the target.
  mattermap::SetpointMemory coolOnly;
  coolOnly.hasCool = true;
  coolOnly.cool = 2600;
  HomeWrite w2 = w;
  mattermap::useRemembered(c, cur, coolOnly, w2);
  ASSERT_EQ(num(mattermap::toChange(c, cur, w2), "temp"), 23);
}

TEST(fan_bands_limit_with_auto) {
  // A fan with auto and 100 speeds: buildConfig keeps 99 so that every band has a % of its own.
  std::string json = kSmall;
  const std::string oldFan = R"("fan":   { "type": "enum", "frame": "A", "bit": 24, "width": 4, "values": { "auto": 10, "1": 1, "2": 2, "3": 3 }, "default": "auto" })";
  std::string vals = R"("auto": 200)";
  for (int i = 1; i <= 100; i++) vals += ", \"" + std::to_string(i) + "\": " + std::to_string(i);
  const std::string newFan = R"("fan": { "type": "enum", "frame": "A", "bit": 24, "width": 8, "values": { )" + vals +
                             R"( }, "default": "auto" })";
  const size_t at = json.find(oldFan);
  ASSERT_TRUE(at != std::string::npos);
  json.replace(at, oldFan.size(), newFan);
  Model m;
  Error e;
  ASSERT_TRUE(irdef::loadModel(json.c_str(), m, e));
  Config c = cfgOf(m);
  ASSERT_TRUE(c.fanAuto);
  ASSERT_EQ(c.speeds.size(), size_t(99));
  using mattermap::FanPick;
  // auto + every one of the 99 speeds round-trips.
  Attrs a;
  a.fanMode = mattermap::kFanAuto;
  ASSERT_EQ(int(mattermap::speedFromPercent(c, mattermap::percentOf(c, a)).kind), int(FanPick::kAuto));
  for (int k = 1; k <= 99; k++) {
    Attrs s;
    s.fanMode = mattermap::kFanLow;
    s.speed = static_cast<uint8_t>(k);
    FanPick p = mattermap::speedFromPercent(c, mattermap::percentOf(c, s));
    ASSERT_EQ(int(p.kind), int(FanPick::kStep));
    ASSERT_EQ(int(p.step), k);
  }
  // Without auto, 100 speeds are fine.
  Config n = c;
  n.fanAuto = false;
  n.speeds.resize(100);
  for (int k = 1; k <= 100; k++) {
    Attrs s;
    s.fanMode = mattermap::kFanLow;
    s.speed = static_cast<uint8_t>(k);
    ASSERT_EQ(int(mattermap::speedFromPercent(n, mattermap::percentOf(n, s)).step), k);
  }
}
