// setupcode: parser of the Matter manual pairing code (11 / 21 digits).
// Security: no pairing code is written as a literal here. Every code is built at run time from its parts
// (passcode, discriminator, VID/PID) plus a Verhoeff check digit computed by makeCode() below.
#include <cstdint>
#include <cstdio>
#include <string>

#include "app/pairing_rules.h"
#include "app/setup_code.h"
#include "minitest.h"

namespace {

const int D[10][10] = {{0, 1, 2, 3, 4, 5, 6, 7, 8, 9}, {1, 2, 3, 4, 0, 6, 7, 8, 9, 5}, {2, 3, 4, 0, 1, 7, 8, 9, 5, 6},
                       {3, 4, 0, 1, 2, 8, 9, 5, 6, 7}, {4, 0, 1, 2, 3, 9, 5, 6, 7, 8}, {5, 9, 8, 7, 6, 0, 4, 3, 2, 1},
                       {6, 5, 9, 8, 7, 1, 0, 4, 3, 2}, {7, 6, 5, 9, 8, 2, 1, 0, 4, 3}, {8, 7, 6, 5, 9, 3, 2, 1, 0, 4},
                       {9, 8, 7, 6, 5, 4, 3, 2, 1, 0}};
const int P[8][10] = {{0, 1, 2, 3, 4, 5, 6, 7, 8, 9}, {1, 5, 7, 6, 2, 8, 3, 0, 9, 4}, {5, 8, 0, 3, 7, 9, 6, 1, 4, 2},
                      {8, 9, 1, 6, 0, 4, 3, 5, 2, 7}, {9, 4, 5, 3, 1, 2, 6, 8, 7, 0}, {4, 2, 8, 6, 5, 7, 3, 9, 0, 1},
                      {2, 7, 9, 3, 8, 0, 6, 4, 1, 5}, {7, 0, 4, 6, 9, 1, 3, 2, 5, 8}};
const int INV[10] = {0, 4, 3, 2, 1, 5, 6, 7, 8, 9};

std::string withCheck(const std::string& body) {
  int c = 0;
  const int n = (int)body.size();
  for (int i = 0; i < n; i++) c = D[c][P[(i + 1) % 8][body[n - 1 - i] - '0']];
  return body + (char)('0' + INV[c]);
}

std::string fmt(const char* f, unsigned a) {
  char b[16];
  std::snprintf(b, sizeof b, f, a);
  return b;
}

// Raw fields (no range checks) -> digits with a correct check digit.
std::string makeRaw(unsigned first, unsigned c2, unsigned c3, bool vidPid = false, unsigned vid = 0, unsigned pid = 0) {
  std::string body = fmt("%01u", first) + fmt("%05u", c2) + fmt("%04u", c3);
  if (vidPid) body += fmt("%05u", vid) + fmt("%05u", pid);
  return withCheck(body);
}

// Proper code from passcode / short discriminator (/ VID, PID), as the spec lays it out.
std::string makeCode(uint32_t passcode, unsigned shortDisc, bool vidPid = false, unsigned vid = 0, unsigned pid = 0) {
  const unsigned first = ((vidPid ? 1u : 0u) << 2) | (shortDisc >> 2);
  const unsigned c2 = ((shortDisc & 3) << 14) | (passcode & 0x3FFF);
  return makeRaw(first, c2, passcode >> 14, vidPid, vid, pid);
}

// Splits `s` with `sep` after the 4th and 7th digit (the printed 4-3-4 form).
std::string grouped(const std::string& s, char sep) { return s.substr(0, 4) + sep + s.substr(4, 3) + sep + s.substr(7); }

setupcode::Error parse(const std::string& s, setupcode::Parsed& p) { return setupcode::parseManual(s.c_str(), p); }

}  // namespace

TEST(parses_11_digit_code) {
  setupcode::Parsed p;
  ASSERT_TRUE(parse(makeCode(47382915, 9), p) == setupcode::Error::Ok);
  ASSERT_TRUE(p.passcode == 47382915);
  ASSERT_TRUE(p.shortDiscriminator == 9);
  ASSERT_TRUE(!p.hasVidPid);
}

TEST(parses_21_digit_code_with_vid_pid) {
  setupcode::Parsed p;
  ASSERT_TRUE(parse(makeCode(62840719, 6, true, 4417, 603), p) == setupcode::Error::Ok);
  ASSERT_TRUE(p.passcode == 62840719);
  ASSERT_TRUE(p.shortDiscriminator == 6);
  ASSERT_TRUE(p.hasVidPid);
  ASSERT_TRUE(p.vendorId == 4417);
  ASSERT_TRUE(p.productId == 603);
  // The largest VID / PID still fit.
  ASSERT_TRUE(parse(makeCode(62840719, 6, true, 65535, 65535), p) == setupcode::Error::Ok);
  ASSERT_TRUE(p.vendorId == 65535 && p.productId == 65535);
}

TEST(skips_hyphens_and_spaces) {
  const std::string code = makeCode(31415926, 12);
  setupcode::Parsed p;
  ASSERT_TRUE(parse(grouped(code, '-'), p) == setupcode::Error::Ok && p.passcode == 31415926);
  ASSERT_TRUE(parse(grouped(code, ' '), p) == setupcode::Error::Ok && p.passcode == 31415926);
  ASSERT_TRUE(parse(" " + code + "- ", p) == setupcode::Error::Ok && p.shortDiscriminator == 12);
  const std::string wide = makeCode(31415926, 12, true, 4417, 603);
  ASSERT_TRUE(parse(wide.substr(0, 5) + "-" + wide.substr(5, 8) + " " + wide.substr(13), p) == setupcode::Error::Ok);
  ASSERT_TRUE(p.hasVidPid && p.vendorId == 4417);
}

TEST(round_trips_many_passcodes_and_discriminators) {
  int rounds = 0;
  for (uint32_t pc = 1; pc < 99999999; pc += 1234567) {
    if (!pairingrules::validPasscode(pc)) continue;
    for (unsigned sd = 0; sd < 16; sd++) {
      setupcode::Parsed p;
      const bool ok = parse(makeCode(pc, sd), p) == setupcode::Error::Ok && p.passcode == pc &&
                      p.shortDiscriminator == sd && !p.hasVidPid;
      ASSERT_TRUE(ok);
      const bool ok21 = parse(makeCode(pc, sd, true, (unsigned)(pc & 0xFFFF), (unsigned)(sd * 4001)), p) ==
                            setupcode::Error::Ok &&
                        p.passcode == pc && p.shortDiscriminator == sd && p.hasVidPid &&
                        p.vendorId == (uint16_t)(pc & 0xFFFF) && p.productId == (uint16_t)(sd * 4001);
      ASSERT_TRUE(ok21);
      rounds++;
    }
  }
  ASSERT_TRUE(rounds > 100);
}

TEST(rejects_wrong_length) {
  setupcode::Parsed p;
  const std::string code = makeCode(47382915, 9);
  ASSERT_TRUE(parse(code.substr(0, 10), p) == setupcode::Error::Length);
  ASSERT_TRUE(parse(code + "0", p) == setupcode::Error::Length);
  ASSERT_TRUE(parse("", p) == setupcode::Error::Length);
  ASSERT_TRUE(parse("-- --", p) == setupcode::Error::Length);
  ASSERT_TRUE(setupcode::parseManual(nullptr, p) == setupcode::Error::Length);
  // 12..20 digits are neither form; more than 21 never overruns.
  const std::string wide = makeCode(47382915, 9, true, 4417, 603);
  ASSERT_TRUE(parse(wide.substr(0, 20), p) == setupcode::Error::Length);
  ASSERT_TRUE(parse(wide + "0", p) == setupcode::Error::Length);
  ASSERT_TRUE(parse(wide + wide, p) == setupcode::Error::Length);
}

TEST(rejects_non_digits) {
  setupcode::Parsed p;
  std::string code = makeCode(47382915, 9);
  code[4] = 'a';
  ASSERT_TRUE(parse(code, p) == setupcode::Error::NotDigit);
  ASSERT_TRUE(parse(makeCode(47382915, 9) + "x", p) == setupcode::Error::NotDigit);
  ASSERT_TRUE(parse("MT:" + makeCode(47382915, 9), p) == setupcode::Error::NotDigit);
}

TEST(check_digit_catches_typos_and_swaps) {
  setupcode::Parsed p;
  const std::string code = makeCode(47382915, 9);
  // Every single-digit change is caught.
  for (size_t i = 0; i < code.size(); i++) {
    for (char c = '0'; c <= '9'; c++) {
      if (c == code[i]) continue;
      std::string bad = code;
      bad[i] = c;
      ASSERT_TRUE(parse(bad, p) == setupcode::Error::Check);
    }
  }
  // Swapping two different neighbours is caught.
  for (size_t i = 0; i + 1 < code.size(); i++) {
    if (code[i] == code[i + 1]) continue;
    std::string bad = code;
    bad[i] = code[i + 1];
    bad[i + 1] = code[i];
    ASSERT_TRUE(parse(bad, p) == setupcode::Error::Check);
  }
}

TEST(rejects_forbidden_passcodes) {
  setupcode::Parsed p;
  const uint32_t forbidden[] = {0,        11111111, 22222222, 33333333, 44444444, 55555555,
                                66666666, 77777777, 88888888, 99999999, 12345678, 87654321};
  for (uint32_t pc : forbidden) ASSERT_TRUE(parse(makeCode(pc, 5), p) == setupcode::Error::Passcode);
  // Representable in 27 bits but above the largest passcode.
  ASSERT_TRUE(parse(makeCode(134217727, 5), p) == setupcode::Error::Passcode);
  // The edges of the valid range are accepted.
  ASSERT_TRUE(parse(makeCode(1, 5), p) == setupcode::Error::Ok && p.passcode == 1);
  ASSERT_TRUE(parse(makeCode(99999998, 5), p) == setupcode::Error::Ok && p.passcode == 99999998);
}

TEST(rejects_out_of_range_fields) {
  setupcode::Parsed p;
  // Field 2 above 16 bits, field 3 above 13 bits (check digit is correct, so the range check is what fails).
  ASSERT_TRUE(parse(makeRaw(1, 65536, 100), p) == setupcode::Error::Passcode);
  ASSERT_TRUE(parse(makeRaw(1, 100, 8192), p) == setupcode::Error::Passcode);
}

TEST(vid_pid_flag_must_match_length) {
  setupcode::Parsed p;
  // 11 digits but the VID/PID bit is set; 21 digits but the bit is clear.
  ASSERT_TRUE(parse(makeRaw(4 | 1, 1000, 100), p) == setupcode::Error::VidPidFlag);
  ASSERT_TRUE(parse(makeRaw(1, 1000, 100, true, 4417, 603), p) == setupcode::Error::VidPidFlag);
  // First digit above 7 is not a valid form.
  ASSERT_TRUE(parse(makeRaw(8, 1000, 100), p) == setupcode::Error::VidPidFlag);
  // VID or PID above 16 bits.
  ASSERT_TRUE(parse(makeRaw(4, 1000, 100, true, 65536, 603), p) == setupcode::Error::VidPidFlag);
  ASSERT_TRUE(parse(makeRaw(4, 1000, 100, true, 4417, 65536), p) == setupcode::Error::VidPidFlag);
}

TEST(failed_parse_leaves_output_untouched) {
  setupcode::Parsed p;
  ASSERT_TRUE(parse(makeCode(47382915, 9), p) == setupcode::Error::Ok);
  ASSERT_TRUE(parse(makeCode(11111111, 3), p) == setupcode::Error::Passcode);
  ASSERT_TRUE(p.passcode == 47382915 && p.shortDiscriminator == 9);
}

TEST(error_names_are_distinct_and_nonempty) {
  const setupcode::Error all[] = {setupcode::Error::Ok,       setupcode::Error::Length,   setupcode::Error::NotDigit,
                                  setupcode::Error::Check,    setupcode::Error::Passcode, setupcode::Error::VidPidFlag};
  for (size_t i = 0; i < 6; i++) {
    ASSERT_TRUE(setupcode::errorName(all[i]) != nullptr && setupcode::errorName(all[i])[0] != 0);
    for (size_t j = i + 1; j < 6; j++) ASSERT_TRUE(std::string(setupcode::errorName(all[i])) != setupcode::errorName(all[j]));
  }
}
