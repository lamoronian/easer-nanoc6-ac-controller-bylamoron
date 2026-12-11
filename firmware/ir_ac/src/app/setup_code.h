// setupcode: parser of the Matter manual pairing code (11 / 21 digits, spec 5.1.4). No Arduino / Matter SDK
// dependency (built on the PC too). The code and passcode are secret: this parser prints and logs nothing, and
// callers must never log them.
//
// Layout:
//   digit 1       : (VID/PID present << 2) | (short discriminator >> 2)
//   digits 2-6    : ((short discriminator & 3) << 14) | (low 14 bits of the passcode)
//   digits 7-10   : high 13 bits of the passcode
//   (21 digits)   : digits 11-15 = VID, digits 16-20 = PID
//   last digit    : Verhoeff check digit
// '-' and ' ' are skipped. Forbidden passcodes are judged by pairingrules::validPasscode.
#pragma once
#include <stdint.h>

namespace setupcode {

struct Parsed {
  uint32_t passcode = 0;
  uint8_t shortDiscriminator = 0;  // 4 bits (the top 4 bits of the long discriminator)
  bool hasVidPid = false;
  uint16_t vendorId = 0;
  uint16_t productId = 0;
};

enum class Error { Ok, Length, NotDigit, Check, Passcode, VidPidFlag };

// On Ok fills `out`; on any other result `out` is left untouched.
Error parseManual(const char* text, Parsed& out);
const char* errorName(Error e);

}  // namespace setupcode
