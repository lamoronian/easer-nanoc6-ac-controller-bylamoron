// acstate: the state of one loaded model (ARC469A19 from build/arc469a19.json, plus small inline models)
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "app/ac_state.h"
#include "irdef/model.h"
#include "minitest.h"

namespace {

using irdef::Error;
using irdef::Model;
using irdef::State;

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

bool load(const char* json, Model& m, Error& e) {
  bool ok = irdef::loadModel(json, m, e);
  if (!ok) std::cerr << "loadModel: " << e.code << ": " << e.message << '\n';
  return ok;
}

std::string str(const State& s, const char* k) { return std::get<std::string>(s.at(k)); }
int32_t num(const State& s, const char* k) { return std::get<int32_t>(s.at(k)); }
bool flag(const State& s, const char* k) { return std::get<bool>(s.at(k)); }

State make(const char* mode) {
  State s;
  s["mode"] = std::string(mode);
  return s;
}

// A small model with no `default` anywhere.
const char* kNoDefault = R"({
  "schema": 1, "model": "nodefault",
  "timings": { "t": { "carrier_hz": 38000, "header": [3000, 1500], "bit_mark": 400,
                      "zero_space": 400, "one_space": 1200, "frame_gap": 20000, "bit_order": "lsb" } },
  "frames": { "A": { "length": 6, "checksum": { "type": "sum8" } } },
  "state": { "frames": ["A"], "protocol": { "timing": "t" } },
  "fields": {
    "power": { "type": "bool", "frame": "A", "bit": 8 },
    "mode":  { "type": "enum", "frame": "A", "bit": 12, "width": 4, "values": { "auto": 0, "cool": 3 } },
    "temp":  { "type": "int", "frame": "A", "bit": 16, "width": 8, "min": 18, "max": 30 },
    "fan":   { "type": "enum", "frame": "A", "bit": 24, "width": 4, "values": { "auto": 10, "low": 3 } },
    "level": { "type": "int", "frame": "A", "bit": 32, "width": 8 }
  }
})";

// A model whose state uses a library protocol (no timings needed).
const char* kLibrary = R"({
  "schema": 1, "model": "lib",
  "frames": { "A": { "length": 6 } },
  "state": { "frames": ["A"], "protocol": { "library": "DAIKIN312" } },
  "fields": {
    "power": { "type": "bool", "frame": "A", "bit": 8 },
    "mode":  { "type": "enum", "frame": "A", "bit": 12, "width": 4, "values": { "auto": 0, "cool": 3 } },
    "temp":  { "type": "int", "frame": "A", "bit": 16, "width": 8, "min": 18, "max": 30 },
    "fan":   { "type": "enum", "frame": "A", "bit": 24, "width": 4, "values": { "auto": 10, "low": 3 } }
  }
})";

}  // namespace

TEST(initial_state_uses_defaults) {
  const Model& m = arc();
  State s = acstate::initialState(m);
  ASSERT_EQ(str(s, "mode"), std::string("cool"));
  ASSERT_EQ(num(s, "temp"), 26);
  ASSERT_EQ(flag(s, "streamer"), true);
  ASSERT_EQ(num(s, "offset"), 0);
  // Every field has a value, including the ones hidden in the initial mode (offset: auto/dry only) and the
  // present_bit fields (on_timer, kaimin, off_timer), and the initial state can be sent.
  ASSERT_EQ(s.size(), m.fields.size());
  for (const auto& f : m.fields) ASSERT_TRUE(s.count(f.name) == 1);
  ASSERT_EQ(num(s, "on_timer"), 0);
  ASSERT_EQ(num(s, "kaimin"), 0);
  ASSERT_EQ(num(s, "off_timer"), 0);
  std::vector<uint32_t> us;
  Error e;
  ASSERT_TRUE(acstate::waveOf(m, s, us, e));
  ASSERT_TRUE(!us.empty());
}

TEST(initial_state_fallbacks) {
  Model m;
  Error e;
  ASSERT_TRUE(load(kNoDefault, m, e));
  State s = acstate::initialState(m);
  ASSERT_EQ(flag(s, "power"), false);
  ASSERT_EQ(str(s, "mode"), m.field("mode")->values.front().name);
  ASSERT_EQ(num(s, "temp"), 18);   // 0 clamped up to min
  ASSERT_EQ(num(s, "level"), 0);   // no min/max: 0
}

TEST(change_keeps_hidden_fields) {
  const Model& m = arc();
  State cur = acstate::initialState(m);
  State chg;
  chg["offset"] = int32_t(3);  // offset is shown only in auto/dry, so go to auto first
  State step1;
  Error e;
  ASSERT_TRUE(acstate::change(m, cur, make("auto"), step1, e));
  State step2;
  ASSERT_TRUE(acstate::change(m, step1, chg, step2, e));
  ASSERT_EQ(num(step2, "offset"), 3);
  ASSERT_EQ(num(step2, "temp"), 26);
  // Back to cool and on to auto again: offset and temp stay.
  State cool;
  ASSERT_TRUE(acstate::change(m, step2, make("cool"), cool, e));
  State out;
  ASSERT_TRUE(acstate::change(m, cool, make("auto"), out, e));
  ASSERT_EQ(str(out, "mode"), std::string("auto"));
  ASSERT_EQ(num(out, "offset"), 3);
  ASSERT_EQ(num(out, "temp"), 26);
  ASSERT_EQ(out.size(), m.fields.size());
  std::vector<uint32_t> us;
  ASSERT_TRUE(acstate::waveOf(m, out, us, e));
}

TEST(change_back_to_cool_keeps_temp) {
  const Model& m = arc();
  State cur = acstate::initialState(m);
  State autoS, back;
  Error e;
  ASSERT_TRUE(acstate::change(m, cur, make("auto"), autoS, e));
  ASSERT_TRUE(acstate::change(m, autoS, make("cool"), back, e));
  ASSERT_EQ(str(back, "mode"), std::string("cool"));
  ASSERT_EQ(num(back, "temp"), 26);
}

TEST(change_out_of_range_is_error) {
  const Model& m = arc();
  State cur = acstate::initialState(m);
  State chg, out;
  chg["temp"] = int32_t(40);
  Error e;
  ASSERT_TRUE(!acstate::change(m, cur, chg, out, e));
  ASSERT_EQ(e.code, std::string("out_of_range"));
}

TEST(wave_roundtrip) {
  const Model& m = arc();
  State cur = acstate::initialState(m);
  State chg, want;
  chg["power"] = true;
  chg["temp"] = int32_t(24);
  Error e;
  ASSERT_TRUE(acstate::change(m, cur, chg, want, e));
  std::vector<uint32_t> us;
  ASSERT_TRUE(acstate::waveOf(m, want, us, e));
  State heard;
  std::string command;
  ASSERT_TRUE(acstate::hear(m, acstate::initialState(m), us.data(), us.size(), heard, command) ==
              acstate::Heard::State);
  ASSERT_TRUE(heard == want);
}

TEST(command_roundtrip) {
  const Model& m = arc();
  std::vector<uint32_t> us;
  Error e;
  ASSERT_TRUE(acstate::commandWave(m, "clean", us, e));
  State cur = acstate::initialState(m), heard;
  std::string command;
  ASSERT_TRUE(acstate::hear(m, cur, us.data(), us.size(), heard, command) == acstate::Heard::Command);
  ASSERT_EQ(command, std::string("clean"));
  ASSERT_TRUE(heard == cur);
  ASSERT_TRUE(!acstate::commandWave(m, "nope", us, e));
  ASSERT_EQ(e.code, std::string("unknown_command"));
}

TEST(hear_garbage_is_unknown) {
  const Model& m = arc();
  State cur = acstate::initialState(m), heard;
  cur["temp"] = int32_t(22);
  std::vector<uint32_t> us;
  for (int i = 0; i < 80; ++i) us.push_back(static_cast<uint32_t>(100 + (i * 37) % 900));
  std::string command;
  ASSERT_TRUE(acstate::hear(m, cur, us.data(), us.size(), heard, command) == acstate::Heard::Unknown);
  ASSERT_TRUE(heard == cur);
  ASSERT_TRUE(acstate::hear(m, cur, us.data(), 0, heard, command) == acstate::Heard::Unknown);
  ASSERT_TRUE(heard == cur);
}

TEST(from_json_rejects_foreign_state) {
  const Model& m = arc();
  State s = acstate::initialState(m);
  std::string json = acstate::toJson(s);
  State back;
  ASSERT_TRUE(acstate::fromJson(m, json.c_str(), back));
  ASSERT_TRUE(back == s);
  // A field of another model.
  std::string foreign = json;
  foreign.insert(foreign.size() - 1, ",\"turbo\":true");
  ASSERT_TRUE(!acstate::fromJson(m, foreign.c_str(), back));
  // A missing field, a wrong type, an unknown enum name, and broken JSON.
  ASSERT_TRUE(!acstate::fromJson(m, "{\"power\":true}", back));
  std::string wrongType = json;
  size_t p = wrongType.find("\"temp\":26");
  ASSERT_TRUE(p != std::string::npos);
  wrongType.replace(p, 9, "\"temp\":\"26\"");
  ASSERT_TRUE(!acstate::fromJson(m, wrongType.c_str(), back));
  std::string badEnum = json;
  p = badEnum.find("\"mode\":\"cool\"");
  ASSERT_TRUE(p != std::string::npos);
  badEnum.replace(p, 13, "\"mode\":\"turbo\"");
  ASSERT_TRUE(!acstate::fromJson(m, badEnum.c_str(), back));
  ASSERT_TRUE(!acstate::fromJson(m, "not json", back));
  ASSERT_TRUE(!acstate::fromJson(m, "[]", back));
}

TEST(check_model_rejects_library) {
  Error e;
  ASSERT_TRUE(acstate::checkModel(arc(), e));
  Model lib;
  ASSERT_TRUE(load(kLibrary, lib, e));
  ASSERT_TRUE(!acstate::checkModel(lib, e));
  ASSERT_EQ(e.code, std::string("unsupported"));
  std::vector<uint32_t> us;
  ASSERT_TRUE(!acstate::waveOf(lib, acstate::initialState(lib), us, e));
  ASSERT_EQ(e.code, std::string("unsupported"));
  // A timing model whose `fan` was dropped after loading (the loader itself already requires it).
  Model nofan;
  ASSERT_TRUE(load(kNoDefault, nofan, e));
  ASSERT_TRUE(acstate::checkModel(nofan, e));
  for (size_t i = 0; i < nofan.fields.size(); ++i)
    if (nofan.fields[i].name == "fan") { nofan.fields.erase(nofan.fields.begin() + i); break; }
  ASSERT_TRUE(!acstate::checkModel(nofan, e));
  ASSERT_EQ(e.code, std::string("missing_field"));
}

TEST(from_json_rejects_out_of_range) {
  const Model& m = arc();
  // A stored state is restorable only if it can be encoded: the bounds are those of the state's own mode.
  auto restore = [&](const char* mode, int temp, State& back) {
    State s = acstate::initialState(m);
    s["mode"] = std::string(mode);
    s["temp"] = int32_t(temp);
    std::string json = acstate::toJson(s);
    return acstate::fromJson(m, json.c_str(), back);
  };
  State back;
  ASSERT_TRUE(!restore("cool", 40, back));
  ASSERT_TRUE(!restore("cool", 14, back));  // heat's range only
  ASSERT_TRUE(!restore("heat", 32, back));  // cool's range only
  ASSERT_TRUE(restore("heat", 14, back));
  ASSERT_EQ(num(back, "temp"), 14);
  std::vector<uint32_t> us;
  Error e;
  ASSERT_TRUE(acstate::waveOf(m, back, us, e));
  // `temp` is hidden in auto: an out-of-range hidden value is kept, not rejected.
  ASSERT_TRUE(restore("auto", 14, back));
  ASSERT_EQ(num(back, "temp"), 14);
  ASSERT_TRUE(acstate::waveOf(m, back, us, e));
}

TEST(check_model_rejects_wrong_field_types) {
  // `temp` as bool, `power` as enum: loadModel accepts them, the firmware cannot run them (Matter would not start).
  Error e;
  auto retype = [&](const char* field, irdef::FieldType t) {
    Model m = arc();
    for (auto& f : m.fields)
      if (f.name == field) f.type = t;
    return m;
  };
  ASSERT_TRUE(acstate::checkModel(arc(), e));
  Model badTemp = retype("temp", irdef::FieldType::Bool);
  ASSERT_TRUE(!acstate::checkModel(badTemp, e));
  ASSERT_EQ(e.code, std::string("unsupported"));
  Model badPower = retype("power", irdef::FieldType::Enum);
  ASSERT_TRUE(!acstate::checkModel(badPower, e));
  ASSERT_EQ(e.code, std::string("unsupported"));
  Model badMode = retype("mode", irdef::FieldType::Int);
  ASSERT_TRUE(!acstate::checkModel(badMode, e));
  ASSERT_EQ(e.code, std::string("unsupported"));
  Model badFan = retype("fan", irdef::FieldType::Bool);
  ASSERT_TRUE(!acstate::checkModel(badFan, e));
  ASSERT_EQ(e.code, std::string("unsupported"));
}

TEST(enum_name_of_number) {
  const Model& m = arc();
  const irdef::Field* fan = m.field("fan");
  ASSERT_TRUE(fan != nullptr);
  std::string name;
  ASSERT_TRUE(acstate::enumNameOfNumber(*fan, 3, name));
  ASSERT_EQ(name, std::string("3"));
  ASSERT_TRUE(!acstate::enumNameOfNumber(*fan, 9, name));  // no value named "9"
  ASSERT_TRUE(!acstate::enumNameOfNumber(*fan, -1, name));
  const irdef::Field* mode = m.field("mode");
  ASSERT_TRUE(!acstate::enumNameOfNumber(*mode, 3, name));  // modes are named, not numbered
}
