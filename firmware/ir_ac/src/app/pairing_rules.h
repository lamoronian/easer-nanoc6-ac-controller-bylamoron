// pairingrules: the rules for a Matter setup passcode and discriminator, and a picker that draws them from a random
// source. No Arduino / Matter SDK dependency (built on the PC too). The values themselves are secret: never log them.
#pragma once
#include <cstdint>

namespace pairingrules {

// 1..99999998 and not one of 00000000, 11111111, ..., 99999999, 12345678, 87654321 (Matter spec 5.1.7.1).
bool validPasscode(uint32_t passcode);

// Draws the passcode first (rnd() % 100000000, drawn again until validPasscode), then the discriminator
// (rnd() & 0xFFF, i.e. 0..4095).
void pick(uint32_t (*rnd)(), uint32_t& passcode, uint16_t& discriminator);

}  // namespace pairingrules
