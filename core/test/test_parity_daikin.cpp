// Parity: the definition-driven core must build exactly the bytes the old firmware encoder builds.
// The reference copy (core/test/reference/daikin_ir.*) is kept only for this comparison.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
#include "irdef/codec.h"
#include "irdef/model.h"
#include "minitest.h"
#include "reference/daikin_ir.h"

namespace {

std::string hex(const uint8_t* p, size_t n) {
  std::string s;
  char buf[4];
  for (size_t i = 0; i < n; i++) {
    std::snprintf(buf, sizeof buf, "%02X", p[i]);
    if (i) s += ' ';
    s += buf;
  }
  return s;
}

struct ModeCase {
  const char* name;
  daikin::Mode mode;
};
struct FanCase {
  const char* name;
  daikin::Fan fan;
};
struct Extra {
  const char* label;
  int onTimer, offTimer, kaimin;
  bool odekake, kazenaisu, streamer;
};

}  // namespace

TEST(parity_arc469a19) {
  std::ifstream f("build/arc469a19.json", std::ios::binary);
  ASSERT_TRUE(f.good());
  std::stringstream ss;
  ss << f.rdbuf();
  irdef::Model model;
  irdef::Error err;
  const bool loaded = irdef::loadModel(ss.str().c_str(), model, err);
  if (!loaded) std::cerr << "loadModel: " << err.code << ": " << err.message << "\n";
  ASSERT_TRUE(loaded);

  const ModeCase modes[] = {{"auto", daikin::Mode::Auto}, {"dry", daikin::Mode::Dry}, {"cool", daikin::Mode::Cool},
                            {"heat", daikin::Mode::Heat}, {"fan", daikin::Mode::AirClean}};
  const FanCase fans[] = {{"auto", daikin::Fan::Auto}, {"quiet", daikin::Fan::Quiet}, {"1", daikin::Fan::L1},
                          {"2", daikin::Fan::L2},     {"3", daikin::Fan::L3},         {"4", daikin::Fan::L4},
                          {"5", daikin::Fan::L5}};
  const Extra extras[] = {{"none", 0, 0, 0, false, false, true},
                          {"on_timer 90", 90, 0, 0, false, false, true},
                          {"off_timer 540", 0, 540, 0, false, false, true},
                          {"kaimin 3", 0, 0, 3, false, false, true},
                          {"odekake", 0, 0, 0, true, false, true},
                          {"kazenaisu+streamer off", 0, 0, 0, false, true, false}};

  size_t compared = 0;
  for (bool power : {false, true}) {
    for (const ModeCase& m : modes) {
      const bool offsetMode = m.mode == daikin::Mode::Auto || m.mode == daikin::Mode::Dry;
      // Temperatures: the mode's range (min, middle (integer), max); offsets -5, 0, +5 in auto/dry.
      std::vector<int> temps;
      if (offsetMode) temps = {-5, 0, 5};
      else if (m.mode == daikin::Mode::Heat) temps = {14, 22, 30};
      else temps = {18, 25, 32};
      for (int t : temps) {
        for (const FanCase& fc : fans) {
          for (bool swing : {false, true}) {
            for (const Extra& x : extras) {
              daikin::State o;
              o.power = power;
              o.mode = m.mode;
              if (offsetMode) o.offset = (int8_t)t; else o.tempC = (uint8_t)t;
              o.fan = fc.fan;
              o.swing = swing;
              o.onTimerMin = (uint16_t)x.onTimer;
              o.offTimerMin = (uint16_t)x.offTimer;
              o.kaiminH = (uint8_t)x.kaimin;
              o.odekake = x.odekake;
              o.streamer = x.streamer;
              o.kazenaisu = x.kazenaisu;

              irdef::State s;
              s["power"] = power;
              s["mode"] = std::string(m.name);
              if (offsetMode) s["offset"] = int32_t(t); else s["temp"] = int32_t(t);
              s["fan"] = std::string(fc.name);
              s["swing"] = swing;
              s["on_timer"] = int32_t(x.onTimer);
              s["off_timer"] = int32_t(x.offTimer);
              s["kaimin"] = int32_t(x.kaimin);
              s["odekake"] = x.odekake;
              s["streamer"] = x.streamer;
              s["kazenaisu"] = x.kazenaisu;

              uint8_t a[daikin::FRAME_A_LEN], b[daikin::FRAME_B_LEN];
              daikin::encodeFrameA(o, a);
              daikin::encodeFrameB(o, b);
              irdef::Frames frames;
              irdef::Error e;
              const bool ok = irdef::encodeState(model, s, frames, e);
              const bool same = ok && frames.size() == 2 && frames[0].size() == sizeof a &&
                                frames[1].size() == sizeof b &&
                                std::equal(frames[0].begin(), frames[0].end(), a) &&
                                std::equal(frames[1].begin(), frames[1].end(), b);
              if (!same) {
                std::cerr << "MISMATCH power=" << power << " mode=" << m.name << (offsetMode ? " offset=" : " temp=")
                          << t << " fan=" << fc.name << " swing=" << swing << " extra=" << x.label << "\n";
                if (!ok) {
                  std::cerr << "  encodeState failed: " << e.code << ": " << e.message << "\n";
                } else {
                  std::cerr << "  old A: " << hex(a, sizeof a) << "\n  new A: "
                            << hex(frames[0].data(), frames[0].size()) << "\n  old B: " << hex(b, sizeof b)
                            << "\n  new B: " << hex(frames[1].data(), frames[1].size()) << "\n";
                }
                ASSERT_TRUE(same);
              }
              compared++;
            }
          }
        }
      }
    }
  }
  std::cout << "parity_arc469a19: compared " << compared << " combinations\n";
  ASSERT_TRUE(compared == 2520);
}
