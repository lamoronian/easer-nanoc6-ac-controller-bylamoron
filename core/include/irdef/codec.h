// irdef codec: logical state <-> byte frames, driven by a loaded Model. C++17, no Arduino dependency.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <variant>
#include <vector>
#include "irdef/model.h"

namespace irdef {

// A field's logical value: bool -> true/false (NOT the raw on/off), int -> the integer before `scale`,
// enum -> the value's name. Beware: build enum values as std::string("cool"); a bare "cool" literal
// would select the bool alternative.
using Value = std::variant<bool, int32_t, std::string>;
using State = std::map<std::string, Value>;
using Frames = std::vector<std::vector<uint8_t>>;

// Builds the frames of `model.state` (in `state.frames` order) from `state`. Fields whose `when` does not
// hold are ignored; every other field must be present. Error codes: unknown_field, missing_field,
// bad_type, bad_value, out_of_range.
bool encodeState(const Model& model, const State& state, Frames& out, Error& err);

// Builds the single frame of a command: the frame's unconditional fixed bits, the command's `set` bytes,
// then the checksum. Error codes: unknown_command.
bool encodeCommand(const Model& model, const std::string& name, Frames& out, Error& err);

struct Decoded {
  bool isCommand = false;
  std::string command;  // set when isCommand
  State state;          // set when !isCommand; fields whose `when` does not hold are absent
};

// Reads frames as a state signal; if that fails and there is one frame, tries each command in order.
// On failure the error is the state reading's. Error codes: length, checksum, fixed, scale, bad_value.
bool decodeFrames(const Model& model, const Frames& frames, Decoded& out, Error& err);

}  // namespace irdef
