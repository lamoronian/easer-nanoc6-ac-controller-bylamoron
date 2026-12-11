// C API over the irdef C++ core: JSON <-> State conversion, hex handling, protocol choice, error formatting.
#include <ArduinoJson.h>
#include <cstdint>
#include <cstring>
#include <exception>
#include <memory>
#include <string>
#include <vector>
#include "irdef/codec.h"
#include "irdef/irdef_c.h"
#include "irdef/libproto.h"
#include "irdef/model.h"
#include "irdef/rules.h"
#include "irdef/wave.h"

using irdef::Error;
using irdef::Frames;
using irdef::Model;
using irdef::State;
using irdef::Value;

struct irdef_model {
  Model model;
};

namespace {

// The firmware build supplies its own LibProto later; until then the host one is used.
irdef::LibProto& lib() { return irdef::hostLibProto(); }

void putErr(char* err, size_t errcap, const std::string& code, const std::string& message) {
  if (!err || errcap == 0) return;
  std::string s = code + ": " + message;
  size_t n = s.size() < errcap - 1 ? s.size() : errcap - 1;
  std::memcpy(err, s.data(), n);
  err[n] = '\0';
}
void putErr(char* err, size_t errcap, const Error& e) { putErr(err, errcap, e.code, e.message); }
void clearErr(char* err, size_t errcap) {
  if (err && errcap > 0) err[0] = '\0';
}

// Copies `s` plus NUL into out[cap]; false (with a "buffer" error) if it does not fit.
bool putText(const std::string& s, char* out, size_t cap, Error& e) {
  if (!out || cap < s.size() + 1) {
    e = {"buffer", "output buffer too small: need " + std::to_string(s.size() + 1) + " bytes, have " +
                       std::to_string(out ? cap : 0)};
    return false;
  }
  std::memcpy(out, s.c_str(), s.size() + 1);
  return true;
}

// ---- hex ----
std::string toHex(const Frames& frames) {
  static const char* d = "0123456789ABCDEF";
  std::string s;
  for (size_t i = 0; i < frames.size(); i++) {
    if (i) s += ';';
    for (uint8_t b : frames[i]) {
      s += d[b >> 4];
      s += d[b & 15];
    }
  }
  return s;
}

int nibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

bool fromHex(const char* hex, Frames& out, Error& e) {
  out.clear();
  if (!hex) {
    e = {"bad_hex", "frames_hex is null"};
    return false;
  }
  std::vector<uint8_t> cur;
  const char* p = hex;
  for (;; p++) {
    if (*p == ';' || *p == '\0') {
      if (cur.empty()) {
        e = {"bad_hex", "empty frame in frames_hex"};
        return false;
      }
      out.push_back(cur);
      cur.clear();
      if (*p == '\0') break;
      continue;
    }
    int hi = nibble(p[0]);
    int lo = hi < 0 ? -1 : nibble(p[1]);
    if (hi < 0 || lo < 0) {
      e = {"bad_hex", std::string("invalid hex near '") + p[0] + "' (each frame needs an even number of hex digits)"};
      return false;
    }
    cur.push_back(static_cast<uint8_t>(hi * 16 + lo));
    p++;
  }
  return true;
}

// ---- JSON <-> State ----
bool parseState(const char* json, State& out, Error& e) {
  out.clear();
  if (!json) {
    e = {"bad_json", "state JSON is null"};
    return false;
  }
  JsonDocument doc;
  if (deserializeJson(doc, json)) {
    e = {"bad_json", "state is not valid JSON"};
    return false;
  }
  if (!doc.is<JsonObjectConst>()) {
    e = {"bad_json", "state must be a JSON object"};
    return false;
  }
  for (JsonPairConst kv : doc.as<JsonObjectConst>()) {
    std::string key = kv.key().c_str();
    JsonVariantConst v = kv.value();
    if (v.is<bool>()) {
      out[key] = Value(v.as<bool>());
    } else if (v.is<int32_t>()) {
      out[key] = Value(v.as<int32_t>());
    } else if (v.is<const char*>()) {
      out[key] = Value(std::string(v.as<const char*>()));
    } else {
      e = {"bad_type", "field '" + key + "' must be a boolean, a 32-bit integer or a string"};
      return false;
    }
  }
  return true;
}

std::string stateJson(const Model& m, const State& s) {
  JsonDocument doc;
  JsonObject o = doc.to<JsonObject>();
  for (const auto& f : m.fields) {
    auto it = s.find(f.name);
    if (it == s.end()) continue;
    if (const bool* b = std::get_if<bool>(&it->second)) o[f.name] = *b;
    else if (const int32_t* i = std::get_if<int32_t>(&it->second)) o[f.name] = *i;
    else o[f.name] = std::get<std::string>(it->second);
  }
  std::string out;
  serializeJson(doc, out);
  return out;
}

std::string decodedJson(const Model& m, const irdef::Decoded& d) {
  if (d.isCommand) {
    JsonDocument doc;
    doc["command"] = d.command;
    std::string out;
    serializeJson(doc, out);
    return out;
  }
  return stateJson(m, d.state);
}

// ---- protocol layouts ----
using Layout = std::vector<int>;  // frame lengths, in order

Layout stateLayout(const Model& m) {
  Layout l;
  for (const auto& n : m.state.frames) l.push_back(m.frame(n)->length);
  return l;
}
int commandLength(const Model& m, const irdef::Command& c) { return m.frame(c.frame)->length; }

bool sameProto(const irdef::Protocol& a, const irdef::Protocol& b) { return a.library == b.library && a.timing == b.timing; }
std::string protoName(const irdef::Protocol& p) { return p.library.empty() ? "timing '" + p.timing + "'" : "library " + p.library; }

bool matches(const Frames& f, const Layout& l) {
  if (f.size() != l.size()) return false;
  for (size_t i = 0; i < f.size(); i++)
    if (static_cast<int>(f[i].size()) != l[i]) return false;
  return true;
}

// Splits library bytes by `l`; false if the total does not match.
bool split(const std::vector<uint8_t>& bytes, const Layout& l, Frames& out) {
  size_t total = 0;
  for (int n : l) total += static_cast<size_t>(n);
  if (total != bytes.size()) return false;
  out.clear();
  size_t pos = 0;
  for (int n : l) {
    out.emplace_back(bytes.begin() + pos, bytes.begin() + pos + n);
    pos += static_cast<size_t>(n);
  }
  return true;
}

bool encodeWith(const Model& m, const irdef::Protocol& p, const Frames& frames, std::vector<uint32_t>& us, Error& e) {
  if (!p.library.empty()) {
    std::vector<uint8_t> bytes;
    for (const auto& f : frames) bytes.insert(bytes.end(), f.begin(), f.end());
    if (!lib().encode(p.library, bytes, us)) {
      e = {"library", "library protocol " + p.library + " could not encode the frames"};
      return false;
    }
    return true;
  }
  const irdef::Timing* t = m.timing(p.timing);
  if (!t) {
    e = {"internal", "timing '" + p.timing + "' not found"};
    return false;
  }
  return irdef::buildWave(*t, frames, us, e);
}

// Runs `fn` and turns every exception into an "internal" error. Returns 0 / 1.
template <typename F>
int guarded(char* err, size_t errcap, F fn) {
  try {
    Error e;
    if (fn(e)) {
      clearErr(err, errcap);
      return 0;
    }
    putErr(err, errcap, e);
    return 1;
  } catch (const std::exception& x) {
    putErr(err, errcap, "internal", x.what());
  } catch (...) {
    putErr(err, errcap, "internal", "unexpected exception");
  }
  return 1;
}

bool needModel(const irdef_model* m, Error& e) {
  if (m) return true;
  e = {"internal", "model is null"};
  return false;
}

}  // namespace

extern "C" {

irdef_model* irdef_load(const char* model_json, char* err, size_t errcap) {
  irdef_model* result = nullptr;
  guarded(err, errcap, [&](Error& e) {
    if (!model_json) {
      e = {"bad_json", "model JSON is null"};
      return false;
    }
    std::unique_ptr<irdef_model> m(new irdef_model());
    if (!irdef::loadModel(model_json, m->model, e)) return false;
    result = m.release();
    return true;
  });
  return result;
}

void irdef_free(irdef_model* model) { delete model; }

int irdef_encode_state(const irdef_model* model, const char* state_json, char* frames_hex, size_t cap, char* err,
                       size_t errcap) {
  return guarded(err, errcap, [&](Error& e) {
    if (!needModel(model, e)) return false;
    State s;
    Frames f;
    return parseState(state_json, s, e) && irdef::encodeState(model->model, s, f, e) && putText(toHex(f), frames_hex, cap, e);
  });
}

int irdef_encode_command(const irdef_model* model, const char* name, char* frames_hex, size_t cap, char* err,
                         size_t errcap) {
  return guarded(err, errcap, [&](Error& e) {
    if (!needModel(model, e)) return false;
    Frames f;
    return irdef::encodeCommand(model->model, name ? name : "", f, e) && putText(toHex(f), frames_hex, cap, e);
  });
}

int irdef_decode_frames(const irdef_model* model, const char* frames_hex, char* result_json, size_t cap, char* err,
                        size_t errcap) {
  return guarded(err, errcap, [&](Error& e) {
    if (!needModel(model, e)) return false;
    Frames f;
    irdef::Decoded d;
    return fromHex(frames_hex, f, e) && irdef::decodeFrames(model->model, f, d, e) &&
           putText(decodedJson(model->model, d), result_json, cap, e);
  });
}

int irdef_apply_change(const irdef_model* model, const char* prev_json, const char* change_json, char* state_json,
                       size_t cap, char* err, size_t errcap) {
  return guarded(err, errcap, [&](Error& e) {
    if (!needModel(model, e)) return false;
    State prev, change, out;
    return parseState(prev_json, prev, e) && parseState(change_json, change, e) &&
           irdef::applyChange(model->model, prev, change, out, e) &&
           putText(stateJson(model->model, out), state_json, cap, e);
  });
}

int irdef_encode_wave(const irdef_model* model, const char* frames_hex, uint32_t* us, size_t cap, size_t* n, char* err,
                      size_t errcap) {
  if (n) *n = 0;
  return guarded(err, errcap, [&](Error& e) {
    if (!needModel(model, e)) return false;
    if (!n) {
      e = {"internal", "n is null"};
      return false;
    }
    const Model& m = model->model;
    Frames frames;
    if (!fromHex(frames_hex, frames, e)) return false;
    const irdef::Protocol* proto = nullptr;
    if (matches(frames, stateLayout(m))) {
      proto = &m.state.protocol;
    } else if (frames.size() == 1) {
      for (const auto& c : m.commands)
        if (commandLength(m, c) == static_cast<int>(frames[0].size())) {
          proto = &c.protocol;
          break;
        }
    }
    if (!proto) {
      e = {"length", "the frames match neither the state's frames nor a command's frame"};
      return false;
    }
    std::vector<uint32_t> wave;
    if (!encodeWith(m, *proto, frames, wave, e)) return false;
    if (!us || cap < wave.size()) {
      *n = wave.size();
      e = {"buffer", "output array too small: need " + std::to_string(wave.size()) + " durations, have " +
                         std::to_string(us ? cap : 0)};
      return false;
    }
    std::memcpy(us, wave.data(), wave.size() * sizeof(uint32_t));
    *n = wave.size();
    return true;
  });
}

int irdef_decode_wave(const irdef_model* model, const uint32_t* us, size_t n, char* frames_hex, size_t cap, char* err,
                      size_t errcap) {
  return guarded(err, errcap, [&](Error& e) {
    if (!needModel(model, e)) return false;
    if (!us || n == 0) {
      e = {"timing", "the wave is empty"};
      return false;
    }
    const Model& m = model->model;
    // Attempts: the state's protocol first, then each distinct command protocol. A protocol shared with an
    // earlier attempt is not parsed again; its frame layout is added to that attempt instead.
    struct Attempt {
      irdef::Protocol proto;
      std::vector<Layout> layouts;
    };
    std::vector<Attempt> attempts;
    attempts.push_back({m.state.protocol, {stateLayout(m)}});
    for (const auto& c : m.commands) {
      Layout l = {commandLength(m, c)};
      bool found = false;
      for (auto& a : attempts)
        if (sameProto(a.proto, c.protocol)) {
          a.layouts.push_back(l);
          found = true;
          break;
        }
      if (!found) attempts.push_back({c.protocol, {l}});
    }
    Error first;  // the state attempt's error, reported if everything fails
    for (size_t i = 0; i < attempts.size(); i++) {
      const Attempt& a = attempts[i];
      Error ae;
      Frames got;
      bool ok = false;
      if (!a.proto.library.empty()) {
        std::vector<uint8_t> bytes;
        if (!lib().decode(a.proto.library, us, n, bytes)) {
          ae = {"library", "the wave is not a " + a.proto.library + " message"};
        } else {
          for (const auto& l : a.layouts)
            if (split(bytes, l, got)) {
              ok = true;
              break;
            }
          if (!ok) ae = {"length", "decoded " + std::to_string(bytes.size()) + " bytes, which fit no expected frame layout"};
        }
      } else {
        const irdef::Timing* t = m.timing(a.proto.timing);
        if (!t) {
          ae = {"internal", "timing '" + a.proto.timing + "' not found"};
        } else if (irdef::parseWave(*t, us, n, got, ae)) {
          for (const auto& l : a.layouts)
            if (matches(got, l)) {
              ok = true;
              break;
            }
          if (!ok) ae = {"length", "the " + protoName(a.proto) + " wave has frames that fit no expected layout"};
        }
      }
      if (ok) return putText(toHex(got), frames_hex, cap, e) ? true : false;
      if (i == 0) first = ae;
    }
    e = first;
    return false;
  });
}

}  // extern "C"
