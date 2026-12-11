#include "ac_state.h"

#include <ArduinoJson.h>

#include "irdef/rules.h"
#include "matter_map.h"
#include "irdef/wave.h"

#include <algorithm>

namespace acstate {

namespace {

using irdef::Error;
using irdef::Field;
using irdef::FieldType;
using irdef::Model;
using irdef::State;

bool fail(Error& e, const char* code, const std::string& msg) {
  e.code = code;
  e.message = msg;
  return false;
}

irdef::Value initialValue(const Field& f) {
  switch (f.type) {
    case FieldType::Bool:
      return f.has_default ? f.default_value.num != 0 : false;
    case FieldType::Enum: {
      if (f.has_default) {
        for (const auto& v : f.values)
          if (v.raw == f.default_value.num) return v.name;
      }
      return f.values.empty() ? std::string() : f.values.front().name;
    }
    case FieldType::Int: {
      long long v = f.has_default ? f.default_value.num : 0;
      if (!f.has_default) {
        if (f.has_min && v < f.min) v = f.min;
        if (f.has_max && v > f.max) v = f.max;
      }
      return static_cast<int32_t>(v);
    }
  }
  return false;
}

// Distinct timings the model can send: the state's first, then each command's.
std::vector<const irdef::Timing*> timingsOf(const Model& m) {
  std::vector<const irdef::Timing*> v;
  auto add = [&](const std::string& name) {
    const irdef::Timing* t = m.timing(name);
    if (t && std::find(v.begin(), v.end(), t) == v.end()) v.push_back(t);
  };
  add(m.state.protocol.timing);
  for (const auto& c : m.commands) add(c.protocol.timing);
  return v;
}

}  // namespace

irdef::State initialState(const Model& m) {
  State s;
  for (const auto& f : m.fields) s[f.name] = initialValue(f);
  return s;
}

bool change(const Model& m, const State& cur, const State& chg, State& out, Error& err) {
  State base = initialState(m);
  for (const auto& kv : cur) base[kv.first] = kv.second;  // cur wins over the initial values
  State res;
  if (!irdef::applyChange(m, base, chg, res, err)) return false;
  for (const auto& kv : res) base[kv.first] = kv.second;
  out = std::move(base);
  return true;
}

bool waveOf(const Model& m, const State& s, std::vector<uint32_t>& us, Error& err) {
  if (!m.state.protocol.library.empty() || m.state.protocol.timing.empty())
    return fail(err, "unsupported", "state.protocol must be a timing, not a library");
  const irdef::Timing* t = m.timing(m.state.protocol.timing);
  if (!t) return fail(err, "unsupported", "unknown timing '" + m.state.protocol.timing + "'");
  irdef::Frames frames;
  if (!irdef::encodeState(m, s, frames, err)) return false;
  return irdef::buildWave(*t, frames, us, err);
}

bool commandWave(const Model& m, const std::string& name, std::vector<uint32_t>& us, Error& err) {
  const irdef::Command* cmd = nullptr;
  for (const auto& c : m.commands)
    if (c.name == name) cmd = &c;
  if (!cmd) return fail(err, "unknown_command", "unknown command '" + name + "'");
  const irdef::Timing* t = cmd->protocol.timing.empty() ? nullptr : m.timing(cmd->protocol.timing);
  if (!t) return fail(err, "unsupported", "command '" + name + "' does not use a timing");
  irdef::Frames frames;
  if (!irdef::encodeCommand(m, name, frames, err)) return false;
  return irdef::buildWave(*t, frames, us, err);
}

Heard hear(const Model& m, const State& cur, const uint32_t* us, size_t n, State& out, std::string& command) {
  out = cur;
  for (const irdef::Timing* t : timingsOf(m)) {
    irdef::Frames frames;
    Error e;
    if (!irdef::parseWave(*t, us, n, frames, e)) continue;
    irdef::Decoded d;
    if (!irdef::decodeFrames(m, frames, d, e)) continue;
    if (d.isCommand) {
      command = d.command;
      return Heard::Command;
    }
    for (const auto& kv : d.state) out[kv.first] = kv.second;
    return Heard::State;
  }
  return Heard::Unknown;
}

std::string toJson(const State& s) {
  JsonDocument doc;
  JsonObject o = doc.to<JsonObject>();
  for (const auto& kv : s) {
    if (const bool* b = std::get_if<bool>(&kv.second)) o[kv.first] = *b;
    else if (const int32_t* i = std::get_if<int32_t>(&kv.second)) o[kv.first] = *i;
    else o[kv.first] = std::get<std::string>(kv.second);
  }
  std::string out;
  serializeJson(doc, out);
  return out;
}

bool fromJson(const Model& m, const char* json, State& out) {
  if (!json) return false;
  JsonDocument doc;
  if (deserializeJson(doc, json) != DeserializationError::Ok) return false;
  if (!doc.is<JsonObjectConst>()) return false;
  JsonObjectConst o = doc.as<JsonObjectConst>();
  for (JsonPairConst kv : o)
    if (!m.field(kv.key().c_str())) return false;  // a field of another model
  State s;
  for (const auto& f : m.fields) {
    JsonVariantConst v = o[f.name];
    if (v.isNull()) return false;
    switch (f.type) {
      case FieldType::Bool:
        if (!v.is<bool>()) return false;
        s[f.name] = v.as<bool>();
        break;
      case FieldType::Int: {
        if (!v.is<int32_t>()) return false;
        const int32_t n = v.as<int32_t>();
        s[f.name] = n;
        break;
      }
      case FieldType::Enum: {
        if (!v.is<const char*>()) return false;
        std::string name = v.as<const char*>();
        if (!f.enumValue(name)) return false;
        s[f.name] = name;
        break;
      }
    }
  }
  // Restorable means encodable: the stored mode decides the bounds, and a field whose `when` does not hold is kept.
  irdef::Frames frames;
  Error err;
  if (!irdef::encodeState(m, s, frames, err)) return false;
  out = std::move(s);
  return true;
}

bool checkModel(const Model& m, Error& err) {
  if (!m.state.protocol.library.empty() || m.state.protocol.timing.empty())
    return fail(err, "unsupported", "state.protocol must use 'timing'; 'library' is not supported on this firmware");
  for (const auto& c : m.commands)
    if (!c.protocol.library.empty() || c.protocol.timing.empty())
      return fail(err, "unsupported", "command '" + c.name + "' must use 'timing'");
  const struct {
    const char* name;
    FieldType type;
    const char* typeName;
  } need[4] = {{"power", FieldType::Bool, "bool"}, {"mode", FieldType::Enum, "enum"},
               {"temp", FieldType::Int, "int"},    {"fan", FieldType::Enum, "enum"}};
  for (const auto& n : need) {
    const Field* f = m.field(n.name);
    if (!f) return fail(err, "missing_field", std::string("required field '") + n.name + "' is missing");
    if (f->type != n.type)
      return fail(err, "unsupported", std::string("field '") + n.name + "' must be of type " + n.typeName);
  }
  // Matter is built from the model at every boot; a model it cannot be built from must not be accepted.
  mattermap::Config cfg;
  Error e;
  if (!mattermap::buildConfig(m, cfg, e)) return fail(err, "unsupported", "Matter configuration: " + e.message);
  return true;
}

bool enumNameOfNumber(const Field& f, int32_t n, std::string& name) {
  if (f.type != FieldType::Enum || n < 0) return false;
  const std::string s = std::to_string(n);
  if (!f.enumValue(s)) return false;
  name = s;
  return true;
}

}  // namespace acstate
