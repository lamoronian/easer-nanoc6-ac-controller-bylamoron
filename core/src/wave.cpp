#include "irdef/wave.h"
#include <string>

namespace irdef {
namespace {

bool fail(Error& err, const char* code, const std::string& msg) {
  err.code = code;
  err.message = msg;
  return false;
}

// Within +-25% of `expected`: |actual - expected| * 4 <= expected.
bool near(uint32_t actual, int expected) {
  if (expected <= 0) return false;
  int64_t d = static_cast<int64_t>(actual) - expected;
  if (d < 0) d = -d;
  return d * 4 <= expected;
}

bool validOrder(const Timing& t) { return t.bit_order == "lsb" || t.bit_order == "msb"; }

bool timingFail(Error& err, size_t i, const char* what, int expected, uint32_t actual) {
  return fail(err, "timing",
              "interval " + std::to_string(i) + " (" + what + "): expected " + std::to_string(expected) +
                  " us +-25%, got " + std::to_string(actual) + " us");
}

}  // namespace

bool buildWave(const Timing& t, const Frames& frames, std::vector<uint32_t>& us, Error& err) {
  if (!validOrder(t))
    return fail(err, "unsupported", "bit_order '" + t.bit_order + "' is not supported (only 'lsb' or 'msb')");
  const bool msb = t.bit_order == "msb";
  if (frames.empty()) return fail(err, "length", "no frames to build");
  size_t bits = 0;
  for (const auto& f : frames) {
    if (f.empty()) return fail(err, "length", "a frame has no bytes");
    bits += f.size() * 8;
  }
  us.clear();
  us.reserve(t.preamble.size() + 1 + frames.size() * (t.header.size() + 1) + bits * 2 + 2);
  for (int v : t.preamble) us.push_back(static_cast<uint32_t>(v));
  if (!t.preamble.empty()) us.push_back(static_cast<uint32_t>(t.preamble_gap));
  for (size_t fi = 0; fi < frames.size(); ++fi) {
    if (fi > 0) us.push_back(static_cast<uint32_t>(t.frame_gap));
    for (int v : t.header) us.push_back(static_cast<uint32_t>(v));
    for (uint8_t byte : frames[fi]) {
      for (int b = 0; b < 8; ++b) {
        us.push_back(static_cast<uint32_t>(t.bit_mark));
        int shift = msb ? 7 - b : b;
        us.push_back(static_cast<uint32_t>(((byte >> shift) & 1) ? t.one_space : t.zero_space));
      }
    }
    us.push_back(static_cast<uint32_t>(t.bit_mark));
  }
  return true;
}

bool parseWave(const Timing& t, const uint32_t* us, size_t n, Frames& out, Error& err) {
  if (!validOrder(t))
    return fail(err, "unsupported", "bit_order '" + t.bit_order + "' is not supported (only 'lsb' or 'msb')");
  const bool msb = t.bit_order == "msb";
  out.clear();
  size_t i = 0;
  // Preamble (marks and spaces alternate, starting with a mark) and its gap.
  for (size_t k = 0; k < t.preamble.size(); ++k, ++i) {
    if (i >= n) return fail(err, "timing", "wave ended early in the preamble at interval " + std::to_string(i));
    if (!near(us[i], t.preamble[k])) return timingFail(err, i, "preamble", t.preamble[k], us[i]);
  }
  if (!t.preamble.empty()) {
    if (i >= n) return fail(err, "timing", "wave ended early before preamble_gap at interval " + std::to_string(i));
    if (!near(us[i], t.preamble_gap)) return timingFail(err, i, "preamble_gap", t.preamble_gap, us[i]);
    ++i;
  }
  for (;;) {  // one frame per iteration
    for (int h : t.header) {
      if (i >= n) return fail(err, "timing", "wave ended early in the header at interval " + std::to_string(i));
      if (!near(us[i], h)) return timingFail(err, i, "header", h, us[i]);
      ++i;
    }
    std::vector<uint8_t> frame;
    size_t bits = 0;
    uint8_t cur = 0;
    bool more = false;  // another frame follows
    for (;;) {
      if (i >= n) return fail(err, "timing", "wave ended early before a bit mark at interval " + std::to_string(i));
      if (!near(us[i], t.bit_mark)) return timingFail(err, i, "bit_mark", t.bit_mark, us[i]);
      ++i;
      if (i >= n) break;  // final mark; a missing trailing space is fine
      if (i + 1 >= n) break;  // last element is a trailing space (any length): not compared
      uint32_t s = us[i];
      if (near(s, t.zero_space)) {
        ++bits;
        if (bits % 8 == 0) { frame.push_back(cur); cur = 0; }
        ++i;
      } else if (near(s, t.one_space)) {
        cur = static_cast<uint8_t>(cur | (1u << (msb ? 7 - bits % 8 : bits % 8)));
        ++bits;
        if (bits % 8 == 0) { frame.push_back(cur); cur = 0; }
        ++i;
      } else if (near(s, t.frame_gap)) {
        more = true;  // i + 1 < n is guaranteed by the end-of-wave check above
        ++i;
        break;
      } else {
        return fail(err, "timing",
                    "interval " + std::to_string(i) + " (bit space): expected " + std::to_string(t.zero_space) +
                        ", " + std::to_string(t.one_space) + " or " + std::to_string(t.frame_gap) +
                        " us +-25%, got " + std::to_string(s) + " us");
      }
    }
    if (bits == 0 || bits % 8 != 0)
      return fail(err, "length", "frame " + std::to_string(out.size()) + " has " + std::to_string(bits) +
                                     " bits, which is not a positive multiple of 8");
    out.push_back(frame);
    if (!more) break;
  }
  return true;
}

}  // namespace irdef
