// setup_code.cpp: parses the manual pairing code (see setup_code.h). Prints nothing.
#include "setup_code.h"

#include "pairing_rules.h"

namespace setupcode {

namespace {

const uint8_t VD[10][10] = {
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9}, {1, 2, 3, 4, 0, 6, 7, 8, 9, 5}, {2, 3, 4, 0, 1, 7, 8, 9, 5, 6},
    {3, 4, 0, 1, 2, 8, 9, 5, 6, 7}, {4, 0, 1, 2, 3, 9, 5, 6, 7, 8}, {5, 9, 8, 7, 6, 0, 4, 3, 2, 1},
    {6, 5, 9, 8, 7, 1, 0, 4, 3, 2}, {7, 6, 5, 9, 8, 2, 1, 0, 4, 3}, {8, 7, 6, 5, 9, 3, 2, 1, 0, 4},
    {9, 8, 7, 6, 5, 4, 3, 2, 1, 0}};
const uint8_t VP[8][10] = {
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9}, {1, 5, 7, 6, 2, 8, 3, 0, 9, 4}, {5, 8, 0, 3, 7, 9, 6, 1, 4, 2},
    {8, 9, 1, 6, 0, 4, 3, 5, 2, 7}, {9, 4, 5, 3, 1, 2, 6, 8, 7, 0}, {4, 2, 8, 6, 5, 7, 3, 9, 0, 1},
    {2, 7, 9, 3, 8, 0, 6, 4, 1, 5}, {7, 0, 4, 6, 9, 1, 3, 2, 5, 8}};

// 検査数字を含めた全体が正しければ true
bool verhoeffOk(const char* d, int n) {
  int c = 0;
  for (int i = 0; i < n; i++) c = VD[c][VP[i % 8][d[n - 1 - i] - '0']];
  return c == 0;
}

uint32_t num(const char* d, int from, int len) {
  uint32_t v = 0;
  for (int i = 0; i < len; i++) v = v * 10 + (uint32_t)(d[from + i] - '0');
  return v;
}

}  // namespace

Error parseManual(const char* text, Parsed& out) {
  char d[22];
  int n = 0;
  if (!text) return Error::Length;
  for (const char* s = text; *s; s++) {
    if (*s == '-' || *s == ' ') continue;
    if (*s < '0' || *s > '9') return Error::NotDigit;
    if (n >= 21) return Error::Length;
    d[n++] = *s;
  }
  if (n != 11 && n != 21) return Error::Length;
  if (!verhoeffOk(d, n)) return Error::Check;
  const uint32_t first = (uint32_t)(d[0] - '0');
  const bool vidPid = (first >> 2) & 1;
  if (first > 7 || vidPid != (n == 21)) return Error::VidPidFlag;
  const uint32_t c2 = num(d, 1, 5);
  const uint32_t c3 = num(d, 6, 4);
  if (c2 > 0xFFFF || c3 > 0x1FFF) return Error::Passcode;
  Parsed p;
  p.hasVidPid = vidPid;
  p.shortDiscriminator = (uint8_t)(((first & 3) << 2) | (c2 >> 14));
  p.passcode = (c2 & 0x3FFF) | (c3 << 14);
  if (!pairingrules::validPasscode(p.passcode)) return Error::Passcode;
  if (vidPid) {
    const uint32_t vid = num(d, 10, 5), pid = num(d, 15, 5);
    if (vid > 0xFFFF || pid > 0xFFFF) return Error::VidPidFlag;
    p.vendorId = (uint16_t)vid;
    p.productId = (uint16_t)pid;
  }
  out = p;
  return Error::Ok;
}

const char* errorName(Error e) {
  switch (e) {
    case Error::Ok: return "ok";
    case Error::Length: return "桁数が 11 でも 21 でもない";
    case Error::NotDigit: return "数字以外が入っている";
    case Error::Check: return "検査数字が合わない（打ち間違い）";
    case Error::Passcode: return "passcode が正しくない";
    case Error::VidPidFlag: return "1 桁目と桁数が合わない";
  }
  return "?";
}

}  // namespace setupcode
