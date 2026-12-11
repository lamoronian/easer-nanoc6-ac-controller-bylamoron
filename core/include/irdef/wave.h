// irdef wave: byte frames <-> pulse-distance durations. C++17, no Arduino dependency.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>
#include "irdef/codec.h"
#include "irdef/model.h"

namespace irdef {

// Builds the durations (microseconds) of `frames` for `timing`. The result starts with a mark and
// alternates mark/space: preamble (if any), preamble_gap, then each frame (header, bits, final
// bit_mark), frames separated by frame_gap. Each byte is sent from bit 0 up ("lsb") or from bit 7 down
// ("msb"). Error codes: unsupported (bit_order other than "lsb" or "msb"), length (no frames, or an empty frame).
bool buildWave(const Timing& timing, const Frames& frames, std::vector<uint32_t>& us, Error& err);

// Reads durations (starting with a mark) back into frames. Every compared interval must be within
// +-25% of its expected value. A final space after the last mark is not compared. Error codes:
// unsupported (bit_order other than "lsb" or "msb"), timing (an interval is out of tolerance, or the wave ends
// early), length (a frame's bit count is not a multiple of 8, or there are no frames).
bool parseWave(const Timing& timing, const uint32_t* us, size_t n, Frames& out, Error& err);

}  // namespace irdef
