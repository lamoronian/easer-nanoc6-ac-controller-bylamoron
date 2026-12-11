// irdef libproto: bridge to an IR library (IRremoteESP8266) for whole-message protocols. C++17.
// The core only sees this interface; the PC build uses hostLibProto() (libproto_host.cpp) and the
// firmware supplies its own implementation.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace irdef {

struct LibProto {
  // Builds the durations (microseconds, starting with a mark, alternating mark/space, no trailing
  // space) of `bytes` for the library protocol `proto` (e.g. "DAIKIN312"). False if unsupported.
  virtual bool encode(const std::string& proto, const std::vector<uint8_t>& bytes, std::vector<uint32_t>& us) = 0;
  // Reads durations (starting with a mark) as protocol `proto`. False if they are not that protocol.
  virtual bool decode(const std::string& proto, const uint32_t* us, size_t n, std::vector<uint8_t>& bytes) = 0;
  virtual ~LibProto() = default;
};

// PC implementation on IRsendTest / IRrecv; the protocol is chosen with strToDecodeType.
LibProto& hostLibProto();

}  // namespace irdef
