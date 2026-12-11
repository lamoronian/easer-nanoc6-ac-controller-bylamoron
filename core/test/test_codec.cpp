#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include "irdef/codec.h"
#include "irdef/model.h"
#include "minitest.h"

namespace {

using irdef::Decoded;
using irdef::Error;
using irdef::Frames;
using irdef::Model;
using irdef::State;

const Model& model() {
  static Model m;
  static bool loaded = false;
  if (!loaded) {
    std::ifstream f("core/test/fixtures/codec_model.json", std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    Error e;
    if (!irdef::loadModel(ss.str().c_str(), m, e)) {
      std::cerr << "cannot load codec_model.json: " << e.code << ": " << e.message << "\n";
      std::abort();
    }
    loaded = true;
  }
  return m;
}

State coolState() {
  State s;
  s["power"] = true;
  s["mode"] = std::string("cool");
  s["temp"] = int32_t(24);
  s["fan"] = std::string("auto");
  s["swing"] = true;
  s["on_timer"] = int32_t(90);
  return s;
}

State autoState() {
  State s;
  s["power"] = false;
  s["mode"] = std::string("auto");
  s["offset"] = int32_t(-3);
  s["fan"] = std::string("auto");
  s["swing"] = false;
  s["on_timer"] = int32_t(0);
  return s;
}

Frames encodeOk(const State& s) {
  Frames f;
  Error e;
  if (!irdef::encodeState(model(), s, f, e)) std::cerr << "encode failed: " << e.code << ": " << e.message << "\n";
  return f;
}

std::string encodeCode(const State& s) {
  Frames f;
  Error e;
  if (irdef::encodeState(model(), s, f, e)) return "";
  return e.code;
}

std::string decodeCode(const Frames& f) {
  Decoded d;
  Error e;
  if (irdef::decodeFrames(model(), f, d, e)) return "";
  return e.code;
}

using Bytes = std::vector<uint8_t>;

}  // namespace

TEST(roundtrip_state) {
  State s = coolState();
  Frames f = encodeOk(s);
  ASSERT_EQ(f.size(), size_t(2));
  ASSERT_EQ(f[0].size(), size_t(4));
  ASSERT_EQ(f[1].size(), size_t(10));
  Decoded d;
  Error e;
  ASSERT_TRUE(irdef::decodeFrames(model(), f, d, e));
  ASSERT_TRUE(!d.isCommand);
  ASSERT_TRUE(d.state == s);  // no "offset": its `when` (mode auto) does not hold
}

TEST(roundtrip_state_auto_mode) {
  State s = autoState();
  Frames f = encodeOk(s);
  Decoded d;
  Error e;
  ASSERT_TRUE(irdef::decodeFrames(model(), f, d, e));
  ASSERT_TRUE(d.state == s);  // no "temp"
  ASSERT_EQ(std::get<int32_t>(d.state.at("offset")), -3);
}

TEST(bool_uses_raw_on_value) {
  // swing has width 4 and on=15: logical true is raw 0xF in the high nibble of byte 2 of frame A.
  Frames f = encodeOk(coolState());
  ASSERT_EQ(f[0][2] >> 4, 0xF);
  State s = coolState();
  s["swing"] = false;
  ASSERT_EQ(encodeOk(s)[0][2] >> 4, 0);
}

TEST(signed_offset) {
  Frames f = encodeOk(autoState());
  ASSERT_EQ(f[1][4] & 0x1F, 0b11010);  // -3 * scale 2 = -6, 5-bit two's complement
  Decoded d;
  Error e;
  ASSERT_TRUE(irdef::decodeFrames(model(), f, d, e));
  ASSERT_EQ(std::get<int32_t>(d.state.at("offset")), -3);
}

TEST(present_absent) {
  State s = coolState();
  s["on_timer"] = int32_t(0);
  Frames f = encodeOk(s);
  ASSERT_EQ(f[1][1] & 0x02, 0);  // present_bit (bit 9) clear
  ASSERT_EQ(f[1][5], 0x00);
  ASSERT_EQ(f[1][6] & 0x0F, 0x06);  // 12-bit timer = 0x600
  Decoded d;
  Error e;
  ASSERT_TRUE(irdef::decodeFrames(model(), f, d, e));
  ASSERT_EQ(std::get<int32_t>(d.state.at("on_timer")), 0);
  // A set timer raises present_bit and writes the value.
  Frames g = encodeOk(coolState());
  ASSERT_EQ(g[1][1] & 0x02, 0x02);
  ASSERT_EQ(g[1][5], 90);
  ASSERT_EQ(g[1][6] & 0x0F, 0);
}

TEST(checksums) {
  Frames f = encodeOk(coolState());
  // Frame A (xor8): 0x11, 0x00, fan auto 0xA | swing 0xF<<4 = 0xFA, xor = 0xEB.
  ASSERT_TRUE((f[0] == Bytes{0x11, 0x00, 0xFA, 0xEB}));
  // Frame B (sum8): 0x22, 0x08|present 0x02, power 1 | cool 3<<4 = 0x31, temp 24*2 = 0x30, 0, 90, 0, 0, 0,
  // sum = 34 + 10 + 49 + 48 + 90 = 231 = 0xE7.
  ASSERT_TRUE((f[1] == Bytes{0x22, 0x0A, 0x31, 0x30, 0x00, 0x5A, 0x00, 0x00, 0x00, 0xE7}));
}

TEST(conditional_fixed) {
  // mode auto sets the conditional fixed bit 0x40 of frame B byte 1; cool does not.
  Frames a = encodeOk(autoState());
  ASSERT_EQ(a[1][1] & 0x40, 0x40);
  ASSERT_EQ(a[1][1] & 0x08, 0x08);
  Frames c = encodeOk(coolState());
  ASSERT_EQ(c[1][1] & 0x40, 0);
}

TEST(encode_rejects) {
  State s = coolState();
  s["temp"] = int32_t(40);
  ASSERT_EQ(encodeCode(s), "out_of_range");
  s["temp"] = int32_t(17);
  ASSERT_EQ(encodeCode(s), "out_of_range");
  s = coolState();
  s["mode"] = std::string("heat");
  s["temp"] = int32_t(31);  // heat range is 14..30
  ASSERT_EQ(encodeCode(s), "out_of_range");
  s["temp"] = int32_t(14);
  ASSERT_EQ(encodeCode(s), "");
  s = coolState();
  s.erase("fan");
  ASSERT_EQ(encodeCode(s), "missing_field");
  s = coolState();
  s.erase("temp");  // required because mode is cool
  ASSERT_EQ(encodeCode(s), "missing_field");
  s = coolState();
  s["mode"] = std::string("turbo");
  ASSERT_EQ(encodeCode(s), "bad_value");
  s = coolState();
  s["power"] = int32_t(1);
  ASSERT_EQ(encodeCode(s), "bad_type");
  s = coolState();
  s["nosuch"] = true;
  ASSERT_EQ(encodeCode(s), "unknown_field");
  s = autoState();
  s["offset"] = int32_t(6);  // max 5
  ASSERT_EQ(encodeCode(s), "out_of_range");
  s = coolState();
  s["on_timer"] = int32_t(4000);  // max 720 (would also fit 12 bits)
  ASSERT_EQ(encodeCode(s), "out_of_range");
  s = coolState();
  s["mode"] = std::string("auto");  // temp no longer applies and is ignored; offset is required
  ASSERT_EQ(encodeCode(s), "missing_field");
}

TEST(decode_rejects) {
  Frames good = encodeOk(coolState());
  Frames f = good;
  f[1][9] ^= 0x01;
  ASSERT_EQ(decodeCode(f), "checksum");
  f = good;
  f[1].resize(9);
  ASSERT_EQ(decodeCode(f), "length");
  f = good;
  f.pop_back();
  ASSERT_EQ(decodeCode(f), "length");
  // A different fixed byte, with the checksum fixed up so only `fixed` can fail.
  f = good;
  f[0][0] = 0x12;
  f[0][3] ^= 0x11 ^ 0x12;
  ASSERT_EQ(decodeCode(f), "fixed");
  // Conditional fixed (mode auto -> 0x40 must be set).
  f = encodeOk(autoState());
  f[1][1] &= ~0x40;
  f[1][9] = uint8_t(f[1][9] - 0x40);
  ASSERT_EQ(decodeCode(f), "fixed");
  // Unconditional masked fixed bit (0x08 of byte 1).
  f = good;
  f[1][1] &= ~0x08;
  f[1][9] = uint8_t(f[1][9] - 0x08);
  ASSERT_EQ(decodeCode(f), "fixed");
}

TEST(decode_rejects_field_values) {
  Frames good = encodeOk(coolState());
  Frames f = good;
  f[1][3] = 0x31;  // raw 49 is not a multiple of scale 2
  f[1][9] = uint8_t(f[1][9] + 1);
  ASSERT_EQ(decodeCode(f), "scale");
  f = good;
  f[1][2] = 0x51;  // mode raw 5 is not defined
  f[1][9] = uint8_t(f[1][9] + 0x20);
  ASSERT_EQ(decodeCode(f), "bad_value");
  f = good;
  f[0][2] = 0x7A;  // swing raw 7 is neither on (15) nor off (0)
  f[0][3] = uint8_t(0x11 ^ 0x7A);
  ASSERT_EQ(decodeCode(f), "bad_value");
}

TEST(command_roundtrip) {
  Frames f;
  Error e;
  ASSERT_TRUE(irdef::encodeCommand(model(), "clean", f, e));
  ASSERT_EQ(f.size(), size_t(1));
  // 0x11, 0xDA (fixed), 0x0C (set), 0, sum8 = 17 + 218 + 12 = 247 = 0xF7.
  ASSERT_TRUE((f[0] == Bytes{0x11, 0xDA, 0x0C, 0x00, 0xF7}));
  Decoded d;
  ASSERT_TRUE(irdef::decodeFrames(model(), f, d, e));
  ASSERT_TRUE(d.isCommand);
  ASSERT_EQ(d.command, "clean");
  ASSERT_TRUE(d.state.empty());
  ASSERT_TRUE(!irdef::encodeCommand(model(), "nosuch", f, e));
  ASSERT_EQ(e.code, "unknown_command");
  // A one-frame signal that matches no command is rejected with the state reading's error.
  Frames g = f;
  g[0][2] = 0x0D;
  g[0][4] = 0xF8;
  ASSERT_EQ(decodeCode(g), "length");
}

namespace {

// One 8-byte frame; bytes 1..5 hold fields and `checksum` is the checksum object text.
std::string rangeModel(const std::string& checksum) {
  return "{ \"schema\": 1, \"model\": \"r\", \"timings\": { \"t\": { \"carrier_hz\": 38000, \"header\": [3000, 1500],"
         " \"bit_mark\": 400, \"zero_space\": 400, \"one_space\": 1200 } },"
         " \"frames\": { \"R\": { \"length\": 8, \"checksum\": " + checksum + " } },"
         " \"state\": { \"frames\": [\"R\"], \"protocol\": { \"timing\": \"t\" } },"
         " \"fields\": {"
         " \"power\": { \"type\": \"bool\", \"frame\": \"R\", \"bit\": 8 },"
         " \"mode\": { \"type\": \"enum\", \"frame\": \"R\", \"bit\": 12, \"width\": 4, \"values\": { \"auto\": 0, \"cool\": 3 } },"
         " \"temp\": { \"type\": \"int\", \"frame\": \"R\", \"bit\": 16, \"width\": 8 },"
         " \"fan\": { \"type\": \"enum\", \"frame\": \"R\", \"bit\": 24, \"width\": 4, \"values\": { \"auto\": 0, \"low\": 1 } },"
         " \"x\": { \"type\": \"int\", \"frame\": \"R\", \"bit\": 32, \"width\": 8 },"
         " \"y\": { \"type\": \"int\", \"frame\": \"R\", \"bit\": 40, \"width\": 8 } } }";
}

State rangeState() {
  State s;
  s["power"] = true;
  s["mode"] = std::string("cool");
  s["temp"] = int32_t(77);
  s["fan"] = std::string("low");
  s["x"] = int32_t(0x5A);
  s["y"] = int32_t(0xC3);
  return s;
}

bool loadRange(const std::string& checksum, Model& m) {
  Error e;
  return irdef::loadModel(rangeModel(checksum).c_str(), m, e);
}

}  // namespace

TEST(checksum_range_xor) {
  Model m;
  ASSERT_TRUE(loadRange("{ \"type\": \"xor8\", \"at\": 7, \"from\": 2, \"to\": 5 }", m));
  Frames f;
  Error e;
  ASSERT_TRUE(irdef::encodeState(m, rangeState(), f, e));
  ASSERT_EQ(f.size(), size_t(1));
  ASSERT_EQ(f[0][7], uint8_t(f[0][2] ^ f[0][3] ^ f[0][4] ^ f[0][5]));
  // Decoding checks the same range: a change inside it is caught, a change outside it is not.
  Decoded d;
  Frames outside = f;
  outside[0][6] ^= 0xFF;
  ASSERT_TRUE(irdef::decodeFrames(m, outside, d, e));
  Frames inside = f;
  inside[0][3] ^= 0x01;
  ASSERT_TRUE(!irdef::decodeFrames(m, inside, d, e));
  ASSERT_EQ(e.code, "checksum");
}

TEST(checksum_range_checksum_first) {
  // The checksum byte sits before the bytes it covers (at 0, covering bytes 1..6).
  Model m;
  std::string cs = "{ \"type\": \"sum8\", \"at\": 0, \"from\": 1, \"to\": 6 }";
  std::string json = rangeModel(cs);
  // The fields live in bytes 1..5; byte 0 is the checksum.
  Error e;
  ASSERT_TRUE(irdef::loadModel(json.c_str(), m, e));
  Frames f;
  ASSERT_TRUE(irdef::encodeState(m, rangeState(), f, e));
  uint8_t sum = 0;
  for (int i = 1; i <= 6; ++i) sum = uint8_t(sum + f[0][i]);
  ASSERT_EQ(f[0][0], sum);
  Decoded d;
  ASSERT_TRUE(irdef::decodeFrames(m, f, d, e));
}

TEST(checksum_default_range_unchanged) {
  Model withKeys, without;
  ASSERT_TRUE(loadRange("{ \"type\": \"sum8\", \"at\": 7 }", without));
  ASSERT_TRUE(loadRange("{ \"type\": \"sum8\", \"at\": 7, \"from\": 0, \"to\": 6 }", withKeys));
  Frames a, b;
  Error e;
  ASSERT_TRUE(irdef::encodeState(without, rangeState(), a, e));
  ASSERT_TRUE(irdef::encodeState(withKeys, rangeState(), b, e));
  ASSERT_TRUE(a == b);
  uint8_t sum = 0;
  for (int i = 0; i < 7; ++i) sum = uint8_t(sum + a[0][i]);
  ASSERT_EQ(a[0][7], sum);  // bytes [0, at)
}
