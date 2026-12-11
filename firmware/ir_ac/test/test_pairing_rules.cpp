// pairingrules: Matter setup passcode / discriminator rules (spec 5.1.7.1) and the picker that draws them
#include <cstdint>

#include "app/pairing_rules.h"
#include "minitest.h"

namespace {

// A "random" source that replays a fixed list (the last value repeats).
const uint32_t* g_seq = nullptr;
int g_len = 0, g_pos = 0, g_calls = 0;

uint32_t replay() {
  g_calls++;
  const uint32_t v = g_seq[g_pos < g_len ? g_pos : g_len - 1];
  g_pos++;
  return v;
}

void setSeq(const uint32_t* seq, int len) {
  g_seq = seq;
  g_len = len;
  g_pos = 0;
  g_calls = 0;
}

}  // namespace

TEST(valid_passcode_rejects_forbidden) {
  const uint32_t forbidden[] = {0,        11111111, 22222222, 33333333, 44444444, 55555555, 66666666,
                                77777777, 88888888, 99999999, 12345678, 87654321, 100000000, 0xFFFFFFFFu};
  for (uint32_t p : forbidden) ASSERT_TRUE(!pairingrules::validPasscode(p));
  const uint32_t ok[] = {1, 20202021, 12345679, 99999998, 34970112};
  for (uint32_t p : ok) ASSERT_TRUE(pairingrules::validPasscode(p));
}

TEST(pick_retries_until_valid) {
  // First draw is 11111111 (forbidden): the picker must draw again and use the second value.
  const uint32_t seq[] = {11111111u, 24681357u, 0x123u};
  setSeq(seq, 3);
  uint32_t pin = 0;
  uint16_t disc = 0xFFFF;
  pairingrules::pick(replay, pin, disc);
  ASSERT_EQ(pin, 24681357u);
  ASSERT_TRUE(pairingrules::validPasscode(pin));
  ASSERT_EQ(disc, (uint16_t)0x123);
  ASSERT_EQ(g_calls, 3);
}

TEST(pick_discriminator_range) {
  // Whatever the source returns, the discriminator is 0..4095 (12 bits).
  const uint32_t seqs[][2] = {{24681357u, 0xFFFFFFFFu}, {24681357u, 4096u}, {24681357u, 0u}, {24681357u, 0x80000FFFu}};
  for (const auto& s : seqs) {
    setSeq(s, 2);
    uint32_t pin = 0;
    uint16_t disc = 0xFFFF;
    pairingrules::pick(replay, pin, disc);
    ASSERT_TRUE(disc <= 4095);
    ASSERT_EQ(disc, (uint16_t)(s[1] & 0xFFFu));
  }
}
