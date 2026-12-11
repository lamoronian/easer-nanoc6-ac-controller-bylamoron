// acstate: holds the air-conditioner state of one loaded model. No Arduino dependency (built on the PC too).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "irdef/codec.h"
#include "irdef/model.h"

namespace acstate {

// A value for every field: the model's `default`, else bool false / first enum value / int 0 clamped to min..max.
irdef::State initialState(const irdef::Model& m);

// applyChange(cur, chg) laid over cur. Fields the result lacks (their `when` does not hold) keep cur's value.
// `out` always has every field (a field cur lacks gets its initial value). `out` is untouched on failure.
bool change(const irdef::Model& m, const irdef::State& cur, const irdef::State& chg, irdef::State& out,
            irdef::Error& err);

// encodeState + buildWave with state.protocol.timing. A `library` model gives err.code == "unsupported".
bool waveOf(const irdef::Model& m, const irdef::State& s, std::vector<uint32_t>& us, irdef::Error& err);

// encodeCommand + buildWave with the command's timing.
bool commandWave(const irdef::Model& m, const std::string& name, std::vector<uint32_t>& us, irdef::Error& err);

enum class Heard { State, Command, Unknown };

// parseWave + decodeFrames. A state signal: the fields read are laid over cur into out. A command: its name goes
// to `command`, out = cur. Anything unreadable: Unknown, out = cur.
Heard hear(const irdef::Model& m, const irdef::State& cur, const uint32_t* us, size_t n, irdef::State& out,
           std::string& command);

std::string toJson(const irdef::State& s);

// false (out untouched) on invalid JSON, a field the model does not have, a wrong type or unknown enum name,
// a field the JSON lacks, or a state encodeState refuses (e.g. an int out of range for its own mode). The caller then falls back to initialState.
bool fromJson(const irdef::Model& m, const char* json, irdef::State& out);

// Can this firmware handle the model: state and every command use `timing`, power/mode/temp/fan exist with the
// types the firmware needs (bool / enum / int / enum), and the Matter configuration can be built from it
// (mattermap::buildConfig).
// Error codes: unsupported (also for a wrong field type), missing_field.
bool checkModel(const irdef::Model& m, irdef::Error& err);

// A JSON number given for an enum field (e.g. `fan` = 3): the value named with its decimal text ("3"), if the
// field has one. false otherwise (including negative numbers).
bool enumNameOfNumber(const irdef::Field& f, int32_t n, std::string& name);

}  // namespace acstate
