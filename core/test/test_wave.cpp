#include <cstdint>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include "irdef/codec.h"
#include "irdef/model.h"
#include "irdef/wave.h"
#include "minitest.h"

namespace {

using irdef::Error;
using irdef::Frames;
using irdef::Timing;

Timing testTiming() {
  Timing t;
  t.name = "t";
  t.header = {3000, 1500};
  t.bit_mark = 400;
  t.zero_space = 400;
  t.one_space = 1200;
  t.frame_gap = 20000;
  return t;
}

Timing daikinTiming() {  // timings.daikin from the format section
  Timing t;
  t.name = "daikin";
  t.carrier_hz = 38000;
  t.preamble = {441, 429, 441, 429, 441, 429, 441, 429, 441, 429, 441};
  t.preamble_gap = 25200;
  t.header = {3460, 1760};
  t.bit_mark = 430;
  t.zero_space = 450;
  t.one_space = 1310;
  t.frame_gap = 34800;
  t.bit_order = "lsb";
  return t;
}

std::vector<uint32_t> scaled(const std::vector<uint32_t>& v, double k) {
  std::vector<uint32_t> r;
  for (uint32_t x : v) r.push_back(static_cast<uint32_t>(x * k + 0.5));
  return r;
}

}  // namespace

TEST(wave_roundtrip) {
  Timing t = testTiming();
  Frames frames = {{0x11, 0xDA, 0x27, 0x00}, {0x22, 0x08, 0xFF, 0x00, 0x5A, 0xA5}};
  std::vector<uint32_t> us;
  Error e;
  ASSERT_TRUE(irdef::buildWave(t, frames, us, e));
  ASSERT_EQ(us.size() % 2, size_t(1));  // starts and ends with a mark
  ASSERT_EQ(us[0], uint32_t(3000));
  Frames back;
  ASSERT_TRUE(irdef::parseWave(t, us.data(), us.size(), back, e));
  ASSERT_TRUE(back == frames);
}

TEST(wave_roundtrip_with_preamble) {
  Timing t = daikinTiming();
  Frames frames = {{0x11, 0xDA, 0x27, 0x00, 0xC5, 0x00, 0x00, 0xD7}, {0x11, 0xDA, 0x27, 0x00, 0x42}};
  std::vector<uint32_t> us;
  Error e;
  ASSERT_TRUE(irdef::buildWave(t, frames, us, e));
  ASSERT_EQ(us[0], uint32_t(441));
  ASSERT_EQ(us[11], uint32_t(25200));
  Frames back;
  ASSERT_TRUE(irdef::parseWave(t, us.data(), us.size(), back, e));
  ASSERT_TRUE(back == frames);
}

TEST(wave_tolerance) {
  Timing t = testTiming();
  Frames frames = {{0x11, 0xDA, 0x27, 0x00}, {0x22, 0x08, 0xFF, 0x00}};
  std::vector<uint32_t> us;
  Error e;
  ASSERT_TRUE(irdef::buildWave(t, frames, us, e));
  std::vector<uint32_t> a = scaled(us, 1.2);
  Frames back;
  ASSERT_TRUE(irdef::parseWave(t, a.data(), a.size(), back, e));
  ASSERT_TRUE(back == frames);
  std::vector<uint32_t> b = scaled(us, 1.3);
  Frames none;
  ASSERT_TRUE(!irdef::parseWave(t, b.data(), b.size(), none, e));
  ASSERT_EQ(e.code, std::string("timing"));
}

TEST(wave_rejects_bad_input) {
  Timing t = testTiming();
  Frames frames = {{0x11, 0xDA}};
  std::vector<uint32_t> us;
  Error e;
  ASSERT_TRUE(irdef::buildWave(t, frames, us, e));
  Frames back;
  // truncated in the header
  ASSERT_TRUE(!irdef::parseWave(t, us.data(), 1, back, e));
  ASSERT_EQ(e.code, std::string("timing"));
  // truncated mid-frame: reads as a partial frame
  ASSERT_TRUE(!irdef::parseWave(t, us.data(), us.size() - 3, back, e));
  ASSERT_EQ(e.code, std::string("length"));
  // a bit space (index 3) that is neither zero, one nor frame_gap
  std::vector<uint32_t> bad = us;
  bad[3] = 700;
  ASSERT_TRUE(!irdef::parseWave(t, bad.data(), bad.size(), back, e));
  ASSERT_EQ(e.code, std::string("timing"));
  // a bit mark (index 4) out of tolerance
  bad = us;
  bad[4] = 900;
  ASSERT_TRUE(!irdef::parseWave(t, bad.data(), bad.size(), back, e));
  ASSERT_EQ(e.code, std::string("timing"));
  // not a multiple of 8 bits
  std::vector<uint32_t> odd(us.begin(), us.end() - 2);
  ASSERT_TRUE(!irdef::parseWave(t, odd.data(), odd.size(), back, e));
  ASSERT_EQ(e.code, std::string("length"));
  // empty
  ASSERT_TRUE(!irdef::parseWave(t, us.data(), 0, back, e));
  Frames noframes;
  ASSERT_TRUE(!irdef::buildWave(t, noframes, us, e));
  ASSERT_EQ(e.code, std::string("length"));
}

TEST(wave_msb_roundtrip) {
  Timing t = testTiming();
  t.bit_order = "msb";
  Frames frames = {{0x12, 0x80}};
  std::vector<uint32_t> us;
  Error e;
  ASSERT_TRUE(irdef::buildWave(t, frames, us, e));
  Frames back;
  ASSERT_TRUE(irdef::parseWave(t, us.data(), us.size(), back, e));
  ASSERT_TRUE(back == frames);
}

TEST(wave_msb_first_data_bit_is_bit7) {
  Frames frames = {{0x80}};
  std::vector<uint32_t> us;
  Error e;
  Timing t = testTiming();
  // header (2 intervals), then the first bit: mark at 2, space at 3.
  t.bit_order = "msb";
  ASSERT_TRUE(irdef::buildWave(t, frames, us, e));
  ASSERT_EQ(us[3], uint32_t(t.one_space));
  t.bit_order = "lsb";
  ASSERT_TRUE(irdef::buildWave(t, frames, us, e));
  ASSERT_EQ(us[3], uint32_t(t.zero_space));
}
TEST(arc469a19_command_wave) {
  std::ifstream f("models/daikin/arc469a19/captures.txt", std::ios::binary);
  ASSERT_TRUE(f.good());
  std::string line, found;
  while (std::getline(f, line))
    if (line.compare(0, 12, "46_clean_on|") == 0) found = line;
  ASSERT_TRUE(!found.empty());
  size_t p1 = found.find('|'), p2 = found.find('|', p1 + 1);
  ASSERT_TRUE(p2 != std::string::npos);
  std::string durations = found.substr(p2 + 1);
  while (!durations.empty() && (durations.back() == '\r' || durations.back() == '\n')) durations.pop_back();
  std::vector<uint32_t> us;
  std::stringstream ss(durations);
  std::string tok;
  while (std::getline(ss, tok, ',')) us.push_back(static_cast<uint32_t>(std::stoul(tok)));
  ASSERT_EQ(us.size(), size_t(143));
  Frames frames;
  Error e;
  ASSERT_TRUE(irdef::parseWave(daikinTiming(), us.data(), us.size(), frames, e));
  Frames expect = {{0x11, 0xDA, 0x27, 0x00, 0x84, 0x0C, 0x00, 0xA2}};
  ASSERT_TRUE(frames == expect);
}

TEST(wave_trailing_space) {
  Timing t = testTiming();
  Frames frames = {{0x11, 0xDA}, {0x22, 0x08}};
  std::vector<uint32_t> us;
  Error e;
  ASSERT_TRUE(irdef::buildWave(t, frames, us, e));
  const uint32_t trailing[] = {400, 1200, 20000, 90000, 5};
  for (uint32_t sp : trailing) {
    std::vector<uint32_t> w = us;
    w.push_back(sp);
    Frames back;
    ASSERT_TRUE(irdef::parseWave(t, w.data(), w.size(), back, e));
    ASSERT_TRUE(back == frames);
  }
}
