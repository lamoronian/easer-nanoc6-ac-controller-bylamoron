#include "pairing_rules.h"

namespace pairingrules {

bool validPasscode(uint32_t passcode) {
  if (passcode < 1 || passcode > 99999998u) return false;
  if (passcode % 11111111u == 0) return false;  // 11111111 .. 88888888 (00000000 and 99999999 are out of range)
  return passcode != 12345678u && passcode != 87654321u;
}

void pick(uint32_t (*rnd)(), uint32_t& passcode, uint16_t& discriminator) {
  uint32_t p;
  do {
    p = rnd() % 100000000u;  // the slight bias of the modulo does not matter here
  } while (!validPasscode(p));
  passcode = p;
  discriminator = static_cast<uint16_t>(rnd() & 0xFFFu);
}

}  // namespace pairingrules
