#include <string>
#include "irdef/model.h"
#include "minitest.h"

namespace {

const char* kPower = R"("power": { "type": "bool", "frame": "B", "bit": 0 })";
const char* kMode = R"("mode": { "type": "enum", "frame": "B", "bit": 4, "width": 4,
  "values": { "auto": 0, "dry": 2, "cool": 3, "heat": 4, "fan": 6 } })";
const char* kTemp = R"("temp": { "type": "int", "frame": "B", "bit": 8, "width": 8 })";
const char* kFan = R"("fan": { "type": "enum", "frame": "B", "bit": 16, "width": 4,
  "values": { "auto": 0, "low": 1, "high": 3 } })";

// A valid definition: one 6-byte frame (sum8 in the last byte) and the four required fields.
std::string def(const std::string& fields, const std::string& frameExtra = "") {
  return std::string(R"({ "schema": 1, "model": "t",
  "timings": { "t": { "carrier_hz": 38000, "header": [3000, 1500], "bit_mark": 400,
                      "zero_space": 400, "one_space": 1200 } },
  "frames": { "B": { "length": 6, "checksum": { "type": "sum8" })") + frameExtra + R"( } },
  "state": { "frames": ["B"], "protocol": { "timing": "t" } },
  "fields": { )" + fields + " } }";
}

std::string basic(const std::string& extra = "") {
  std::string f = std::string(kPower) + "," + kMode + "," + kTemp + "," + kFan;
  if (!extra.empty()) f += "," + extra;
  return def(f);
}

bool load(const std::string& json, irdef::Model& m, irdef::Error& e) {
  return irdef::loadModel(json.c_str(), m, e);
}

std::string codeOf(const std::string& json, std::string* msg = nullptr) {
  irdef::Model m;
  irdef::Error e;
  if (load(json, m, e)) return "";
  if (msg) *msg = e.message;
  return e.code;
}

}  // namespace

TEST(load_minimal) {
  irdef::Model m;
  irdef::Error e;
  ASSERT_TRUE(load(basic(), m, e));
  ASSERT_EQ(m.name, std::string("t"));
  ASSERT_TRUE(m.field("temp") != nullptr);
  ASSERT_EQ(m.field("temp")->scale, 1);
  ASSERT_EQ(m.field("power")->width, 1);
  ASSERT_EQ(m.field("power")->on, 1);
  ASSERT_EQ(m.field("power")->off, 0);
  ASSERT_EQ(m.field("mode")->values.size(), (size_t)5);
  ASSERT_TRUE(m.frame("B") != nullptr);
  ASSERT_EQ(m.frame("B")->length, 6);
  ASSERT_EQ(m.frame("B")->checksum.type, std::string("sum8"));
  ASSERT_TRUE(m.timing("t") != nullptr);
  ASSERT_EQ(m.timing("t")->carrier_hz, 38000);
  ASSERT_EQ(m.timing("t")->bit_order, std::string("lsb"));
  ASSERT_EQ(m.state.frames.size(), (size_t)1);
  ASSERT_EQ(m.state.protocol.timing, std::string("t"));
  ASSERT_TRUE(m.field("nothing") == nullptr);
}

TEST(unknown_key) {
  std::string msg;
  std::string bad = def(std::string(kPower) + "," + kMode + "," +
                        R"("temp": { "type": "int", "frame": "B", "bit": 8, "width": 8, "widht": 4 },)" + kFan);
  ASSERT_EQ(codeOf(bad, &msg), std::string("unknown_key"));
  ASSERT_TRUE(msg.find("widht") != std::string::npos);
  // Also rejected at the top level and in a frame.
  ASSERT_EQ(codeOf(R"({"schema":1,"model":"t","bogus":1})"), std::string("unknown_key"));
  ASSERT_EQ(codeOf(def(std::string(kPower) + "," + kMode + "," + kTemp + "," + kFan, R"(, "lenght": 3)")),
            std::string("unknown_key"));
}

TEST(overlap) {
  // power at bit 4 collides with mode (bits 4..7): no when, so both can hold.
  std::string f = std::string(R"("power": { "type": "bool", "frame": "B", "bit": 4 },)") + kMode + "," + kTemp + "," + kFan;
  std::string msg;
  ASSERT_EQ(codeOf(def(f), &msg), std::string("overlap"));
  ASSERT_TRUE(msg.find("power") != std::string::npos);
  ASSERT_TRUE(msg.find("mode") != std::string::npos);
}

TEST(overlap_exclusive_when) {
  // temp and offset share bits 24..31, but their conditions on mode cannot both hold.
  std::string t = R"("temp": { "type": "int", "frame": "B", "bit": 24, "width": 8, "when": { "mode": ["cool", "heat"] } })";
  std::string o = R"("offset": { "type": "int", "frame": "B", "bit": 24, "width": 8, "when": { "mode": ["fan"] } })";
  irdef::Model m;
  irdef::Error e;
  ASSERT_TRUE(load(def(std::string(kPower) + "," + kMode + "," + t + "," + kFan + "," + o), m, e));
  // Overlapping value sets are still an error.
  std::string o2 = R"("offset": { "type": "int", "frame": "B", "bit": 24, "width": 8, "when": { "mode": ["heat", "fan"] } })";
  ASSERT_EQ(codeOf(def(std::string(kPower) + "," + kMode + "," + t + "," + kFan + "," + o2)), std::string("overlap"));
}

TEST(overlap_present_bit) {
  std::string kaimin = R"("kaimin": { "type": "int", "frame": "B", "bit": 24, "width": 8, "present_bit": 1 })";
  std::string timer = R"("on_timer": { "type": "int", "frame": "B", "bit": 24, "width": 8, "when": { "kaimin": [0] } })";
  irdef::Model m;
  irdef::Error e;
  ASSERT_TRUE(load(basic(kaimin + "," + timer), m, e));
  // Topological order: kaimin comes before on_timer.
  size_t iK = 99, iT = 99;
  for (size_t i = 0; i < m.fields.size(); ++i) {
    if (m.fields[i].name == "kaimin") iK = i;
    if (m.fields[i].name == "on_timer") iT = i;
  }
  ASSERT_TRUE(iK < iT);
  // Without present_bit, kaimin writes its zeros over on_timer's bits.
  std::string kaimin2 = R"("kaimin": { "type": "int", "frame": "B", "bit": 24, "width": 8 })";
  ASSERT_EQ(codeOf(basic(kaimin2 + "," + timer)), std::string("overlap"));
  // The present_bit itself is always written.
  std::string timer2 = R"("on_timer": { "type": "int", "frame": "B", "bit": 1, "width": 1, "when": { "kaimin": [0] } })";
  ASSERT_EQ(codeOf(basic(kaimin + "," + timer2)), std::string("overlap"));
}

TEST(overlap_checksum_and_fixed) {
  // Byte 5 (bits 40..47) is the checksum.
  std::string onSum = R"("swing": { "type": "bool", "frame": "B", "bit": 44 })";
  ASSERT_EQ(codeOf(basic(onSum)), std::string("overlap"));
  // A fixed byte over a field.
  std::string fixedOver = R"(, "fixed": [ { "byte": 1, "value": 1 } ])";
  ASSERT_EQ(codeOf(def(std::string(kPower) + "," + kMode + "," + kTemp + "," + kFan, fixedOver)), std::string("overlap"));
  // A masked fixed that avoids the field bits is fine.
  std::string fixedOk = R"(, "fixed": [ { "byte": 3, "value": 128, "mask": 128 }, { "byte": 4, "value": 5 } ])";
  irdef::Model m;
  irdef::Error e;
  ASSERT_TRUE(load(def(std::string(kPower) + "," + kMode + "," + kTemp + "," + kFan, fixedOk), m, e));
  ASSERT_EQ(m.frame("B")->fixed.size(), (size_t)2);
  ASSERT_EQ(m.frame("B")->fixed[0].mask, 128);
  ASSERT_EQ(m.frame("B")->fixed[1].mask, 255);
}

TEST(missing_required) {
  std::string msg;
  ASSERT_EQ(codeOf(def(std::string(kPower) + "," + kMode + "," + kTemp), &msg), std::string("missing_required"));
  ASSERT_TRUE(msg.find("fan") != std::string::npos);
}

TEST(bad_mode_name) {
  std::string badMode = R"("mode": { "type": "enum", "frame": "B", "bit": 4, "width": 4,
    "values": { "auto": 0, "aircon": 3 } })";
  std::string msg;
  ASSERT_EQ(codeOf(def(std::string(kPower) + "," + badMode + "," + kTemp + "," + kFan), &msg), std::string("bad_mode_name"));
  ASSERT_TRUE(msg.find("aircon") != std::string::npos);
}

TEST(when_cycle) {
  std::string a = R"("a": { "type": "bool", "frame": "B", "bit": 24, "when": { "b": [1] } })";
  std::string b = R"("b": { "type": "bool", "frame": "B", "bit": 25, "when": { "a": [1] } })";
  ASSERT_EQ(codeOf(basic(a + "," + b)), std::string("when_cycle"));
  std::string self = R"("a": { "type": "bool", "frame": "B", "bit": 24, "when": { "a": [1] } })";
  ASSERT_EQ(codeOf(basic(self)), std::string("when_cycle"));
}

TEST(unknown_field) {
  std::string msg;
  std::string a = R"("a": { "type": "bool", "frame": "B", "bit": 24, "when": { "zzz": [1] } })";
  ASSERT_EQ(codeOf(basic(a), &msg), std::string("unknown_field"));
  ASSERT_TRUE(msg.find("zzz") != std::string::npos);
}

TEST(bit_out_of_frame) {
  std::string msg;
  std::string a = R"("a": { "type": "int", "frame": "B", "bit": 44, "width": 8 })";
  // 6 bytes = 48 bits; 44 + 8 exceeds it.
  ASSERT_EQ(codeOf(basic(a), &msg), std::string("out_of_frame"));
  ASSERT_TRUE(msg.find("a") != std::string::npos);
  std::string p = R"("a": { "type": "int", "frame": "B", "bit": 24, "width": 4, "present_bit": 48 })";
  ASSERT_EQ(codeOf(basic(p)), std::string("out_of_frame"));
}

TEST(full_format_load) {
  const char* json = R"({
    "schema": 1, "model": "x",
    "meta": { "maker": "M", "ac": ["A1"] },
    "labels": { "streamer": { "ja": "s", "en": "Streamer" } },
    "timings": { "t": { "carrier_hz": 38000, "preamble": [441, 429], "preamble_gap": 25200,
      "header": [3460, 1760], "bit_mark": 430, "zero_space": 450, "one_space": 1310,
      "frame_gap": 34800, "bit_order": "msb" } },
    "frames": {
      "A": { "length": 10, "checksum": { "type": "xor8", "at": 9 },
             "fixed": [ { "byte": 0, "value": 17 }, { "byte": 5, "value": 8, "mask": 8 },
                        { "byte": 6, "value": 128, "when": { "mode": ["auto", "dry"] } } ] },
      "C": { "length": 3 } },
    "state": { "frames": ["A"], "protocol": { "library": "DAIKIN312" } },
    "commands": { "clean": { "frame": "C", "protocol": { "timing": "t" }, "set": [ { "byte": 1, "value": 12 } ] } },
    "fields": {
      "power": { "type": "bool", "frame": "A", "bit": 8 },
      "mode": { "type": "enum", "frame": "A", "bit": 12, "width": 4,
                "values": { "auto": 0, "dry": 2, "cool": 3, "heat": 4, "fan": 6 } },
      "temp": { "type": "int", "frame": "A", "bit": 16, "width": 8, "scale": 2, "signed": true,
                "min": 18, "max": 32, "ranges": { "heat": [14, 30] }, "when": { "mode": ["cool", "heat", "fan"] } },
      "fan": { "type": "enum", "frame": "A", "bit": 24, "width": 4, "values": { "auto": 0, "low": 1 } },
      "swing": { "type": "bool", "frame": "A", "bit": 28, "width": 4, "on": 15 },
      "odekake": { "type": "bool", "frame": "A", "bit": 32 },
      "on_timer": { "type": "int", "frame": "A", "bit": 56, "width": 12, "min": 0, "max": 720,
                    "present_bit": 33, "absent": 1536 }
    },
    "rules": [
      { "when": { "odekake": true }, "set": { "temp": 32, "fan": "auto", "swing": false } },
      { "exclusive": ["odekake", "on_timer"] }
    ] })";
  irdef::Model m;
  irdef::Error e;
  ASSERT_TRUE(load(json, m, e));
  ASSERT_EQ(e.message, std::string(""));
  ASSERT_EQ(m.timing("t")->bit_order, std::string("msb"));
  ASSERT_EQ(m.timing("t")->preamble.size(), (size_t)2);
  ASSERT_EQ(m.frame("A")->checksum.at, 9);
  ASSERT_EQ(m.frame("A")->fixed[2].when.size(), (size_t)1);
  ASSERT_EQ(m.state.protocol.library, std::string("DAIKIN312"));
  ASSERT_EQ(m.commands.size(), (size_t)1);
  ASSERT_EQ(m.commands[0].set[0].value, 12);
  const irdef::Field* t = m.field("temp");
  ASSERT_TRUE(t->is_signed);
  ASSERT_EQ(t->scale, 2);
  ASSERT_TRUE(t->has_min && t->has_max);
  ASSERT_EQ(t->ranges.size(), (size_t)1);
  ASSERT_EQ(t->ranges[0].mode, std::string("heat"));
  ASSERT_EQ(t->ranges[0].min, 14);
  ASSERT_EQ(t->when[0].field, std::string("mode"));
  ASSERT_EQ(t->when[0].values.size(), (size_t)3);
  ASSERT_EQ(t->when[0].values[1].num, 4);  // heat resolved to its raw value
  ASSERT_EQ(m.field("swing")->on, 15);
  ASSERT_EQ(m.field("on_timer")->present_bit, 33);
  ASSERT_TRUE(m.field("on_timer")->has_absent);
  ASSERT_EQ(m.field("on_timer")->absent, 1536);
  ASSERT_EQ(m.rules.size(), (size_t)2);
  ASSERT_TRUE(!m.rules[0].exclusive);
  ASSERT_EQ(m.rules[0].when[0].field, std::string("odekake"));
  ASSERT_EQ(m.rules[0].set.size(), (size_t)3);
  ASSERT_EQ(m.rules[0].set[1].field, std::string("fan"));
  ASSERT_EQ(m.rules[0].set[1].value.num, 0);
  ASSERT_TRUE(m.rules[1].exclusive);
  ASSERT_EQ(m.rules[1].fields.size(), (size_t)2);
  ASSERT_TRUE(m.meta_json.find("maker") != std::string::npos);
  ASSERT_TRUE(m.labels_json.find("Streamer") != std::string::npos);
}

TEST(other_errors) {
  // Syntax error.
  ASSERT_EQ(codeOf("{"), std::string("bad_json"));
  // Missing top-level key.
  ASSERT_EQ(codeOf(R"({"schema":1,"model":"t"})"), std::string("missing_key"));
  // Unknown frame / timing.
  std::string badFrame = basic(R"("a": { "type": "bool", "frame": "Z", "bit": 24 })");
  ASSERT_EQ(codeOf(badFrame), std::string("unknown_frame"));
  std::string badTiming = basic();
  badTiming.replace(badTiming.find("\"timing\": \"t\""), 13, "\"timing\": \"q\"");
  ASSERT_EQ(codeOf(badTiming), std::string("unknown_timing"));
  // Wrong type for a required field.
  std::string badType = def(std::string(R"("power": { "type": "int", "frame": "B", "bit": 0, "width": 2 },)") +
                            kMode + "," + kTemp + "," + kFan);
  ASSERT_EQ(codeOf(badType), std::string("bad_type"));
  // Non-integer where an integer is required.
  std::string badBit = basic(R"("a": { "type": "bool", "frame": "B", "bit": "x" })");
  ASSERT_EQ(codeOf(badBit), std::string("bad_type"));
}

TEST(overlap_present_bit_with_absent) {
  // With `absent`, a zero value still writes its bits, so no exemption.
  std::string kaimin = R"("kaimin": { "type": "int", "frame": "B", "bit": 24, "width": 8, "present_bit": 1, "absent": 5 })";
  std::string timer = R"("on_timer": { "type": "int", "frame": "B", "bit": 24, "width": 8, "when": { "kaimin": [0] } })";
  ASSERT_EQ(codeOf(basic(kaimin + "," + timer)), std::string("overlap"));
}

TEST(bool_values_are_logical) {
  std::string swing = R"("swing": { "type": "bool", "frame": "B", "bit": 24, "width": 4, "on": 15 })";
  std::string dep = R"("dep": { "type": "bool", "frame": "B", "bit": 28, "when": { "swing": [true] } })";
  std::string json = basic(swing + "," + dep).replace(0, 0, "");
  json.insert(json.rfind("}"), R"(, "rules": [ { "when": { "mode": ["cool"] }, "set": { "swing": true } } ])");
  irdef::Model m;
  irdef::Error e;
  ASSERT_TRUE(load(json, m, e));
  ASSERT_EQ(m.rules[0].set[0].value.num, 1);
  ASSERT_EQ(m.field("dep")->when[0].values[0].num, 1);
}

TEST(default_bool) {
  irdef::Model m;
  irdef::Error e;
  std::string f = std::string(R"("power": { "type": "bool", "frame": "B", "bit": 0, "default": true },)") + kMode + "," +
                  kTemp + "," + kFan;
  ASSERT_TRUE(load(def(f), m, e));
  ASSERT_TRUE(m.field("power")->has_default);
  ASSERT_EQ(m.field("power")->default_value.num, 1);
}

TEST(default_enum) {
  irdef::Model m;
  irdef::Error e;
  std::string mode = R"("mode": { "type": "enum", "frame": "B", "bit": 4, "width": 4, "default": "cool",
    "values": { "auto": 0, "dry": 2, "cool": 3, "heat": 4, "fan": 6 } })";
  ASSERT_TRUE(load(def(std::string(kPower) + "," + mode + "," + kTemp + "," + kFan), m, e));
  ASSERT_TRUE(m.field("mode")->has_default);
  ASSERT_TRUE(m.field("mode")->default_value.is_name);
  ASSERT_EQ(m.field("mode")->default_value.name, std::string("cool"));
  ASSERT_EQ(m.field("mode")->default_value.num, 3);
}

TEST(default_enum_unknown) {
  std::string mode = R"("mode": { "type": "enum", "frame": "B", "bit": 4, "width": 4, "default": "turbo",
    "values": { "auto": 0, "dry": 2, "cool": 3, "heat": 4, "fan": 6 } })";
  ASSERT_EQ(codeOf(def(std::string(kPower) + "," + mode + "," + kTemp + "," + kFan)), std::string("bad_value"));
}

TEST(default_int_out_of_range) {
  std::string temp = R"("temp": { "type": "int", "frame": "B", "bit": 8, "width": 8, "min": 18, "max": 32, "default": 40 })";
  ASSERT_EQ(codeOf(def(std::string(kPower) + "," + kMode + "," + temp + "," + kFan)), std::string("out_of_range"));
  std::string ok = R"("temp": { "type": "int", "frame": "B", "bit": 8, "width": 8, "min": 18, "max": 32, "default": 26 })";
  irdef::Model m;
  irdef::Error e;
  ASSERT_TRUE(load(def(std::string(kPower) + "," + kMode + "," + ok + "," + kFan), m, e));
  ASSERT_EQ(m.field("temp")->default_value.num, 26);
}

TEST(default_wrong_type) {
  std::string power = R"("power": { "type": "bool", "frame": "B", "bit": 0, "default": "x" })";
  ASSERT_EQ(codeOf(def(power + "," + kMode + "," + kTemp + "," + kFan)), std::string("bad_type"));
}

TEST(default_absent) {
  irdef::Model m;
  irdef::Error e;
  ASSERT_TRUE(load(basic(), m, e));
  ASSERT_TRUE(!m.field("power")->has_default);
  ASSERT_TRUE(!m.field("temp")->has_default);
}

namespace {

// An 8-byte frame with the given `checksum` object and the required fields (bytes 0..2).
std::string rangeDef(const std::string& checksum) {
  return R"({ "schema": 1, "model": "t",
  "timings": { "t": { "carrier_hz": 38000, "header": [3000, 1500], "bit_mark": 400,
                      "zero_space": 400, "one_space": 1200 } },
  "frames": { "B": { "length": 8, "checksum": )" + checksum + R"( } },
  "state": { "frames": ["B"], "protocol": { "timing": "t" } },
  "fields": { )" + std::string(kPower) + "," + kMode + "," + kTemp + "," + kFan + " } }";
}

}  // namespace

TEST(checksum_range_load) {
  irdef::Model m;
  irdef::Error e;
  ASSERT_TRUE(load(rangeDef(R"({ "type": "xor8", "at": 7, "from": 2, "to": 5 })"), m, e));
  ASSERT_EQ(m.frame("B")->checksum.from, 2);
  ASSERT_EQ(m.frame("B")->checksum.to, 5);
  ASSERT_TRUE(load(rangeDef(R"({ "type": "xor8", "at": 7 })"), m, e));
  ASSERT_EQ(m.frame("B")->checksum.from, 0);
  ASSERT_EQ(m.frame("B")->checksum.to, -1);
}

TEST(checksum_range_must_not_cover_checksum) {
  std::string msg;
  ASSERT_EQ(codeOf(rangeDef(R"({ "type": "sum8", "at": 7, "from": 0, "to": 7 })"), &msg), std::string("bad_value"));
  ASSERT_TRUE(msg.find("checksum") != std::string::npos);
  // The checksum byte inside the range is also wrong when it is not last.
  ASSERT_EQ(codeOf(rangeDef(R"({ "type": "sum8", "at": 3, "from": 1, "to": 5 })")), std::string("bad_value"));
  // But a range that stays clear of it is fine, before or after it.
  ASSERT_EQ(codeOf(rangeDef(R"({ "type": "sum8", "at": 3, "from": 4, "to": 7 })")), std::string(""));
}

TEST(checksum_from_after_to) {
  ASSERT_EQ(codeOf(rangeDef(R"({ "type": "sum8", "at": 7, "from": 5, "to": 2 })")), std::string("bad_value"));
}

TEST(checksum_to_out_of_frame) {
  ASSERT_EQ(codeOf(rangeDef(R"({ "type": "sum8", "at": 7, "from": 0, "to": 8 })")), std::string("bad_value"));
  ASSERT_EQ(codeOf(rangeDef(R"({ "type": "sum8", "at": 7, "from": 9, "to": 9 })")), std::string("bad_value"));
}
