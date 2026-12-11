// irdef codec: logical state <-> byte frames.
#include "irdef/codec.h"
#include "irdef_internal.h"

namespace irdef {
namespace {
using detail::Bounds;
using detail::Eff;
using detail::boundsFor;
using detail::whenHolds;

bool fail(Error& e, const char* code, const std::string& msg) {
  e.code = code;
  e.message = msg;
  return false;
}

std::string q(const std::string& s) { return "'" + s + "'"; }

uint64_t widthMask(int width) { return width >= 64 ? ~0ULL : ((1ULL << width) - 1); }

// Bit n of a frame is bit (n % 8) of byte (n / 8), 0 = LSB. A multi-bit value puts its LSB at the lowest
// bit number.
uint64_t getBits(const std::vector<uint8_t>& b, int bit, int width) {
  uint64_t v = 0;
  for (int i = 0; i < width; ++i) {
    int n = bit + i;
    if ((b[n / 8] >> (n % 8)) & 1) v |= 1ULL << i;
  }
  return v;
}

void setBits(std::vector<uint8_t>& b, int bit, int width, uint64_t v) {
  for (int i = 0; i < width; ++i) {
    int n = bit + i;
    uint8_t m = uint8_t(1u << (n % 8));
    if ((v >> i) & 1) b[n / 8] |= m;
    else b[n / 8] &= uint8_t(~m);
  }
}

uint8_t checksumOf(const Frame& f, const std::vector<uint8_t>& b) {
  uint8_t acc = 0;
  for (int i = f.checksum.from; i <= f.checksumLast(); ++i) acc = (f.checksum.type == "xor8") ? uint8_t(acc ^ b[i]) : uint8_t(acc + b[i]);
  return acc;
}

void putChecksum(const Frame& f, std::vector<uint8_t>& b) {
  if (f.checksum.present) b[f.checksumByte()] = checksumOf(f, b);
}

bool checksumOk(const Frame& f, const std::vector<uint8_t>& b) {
  return !f.checksum.present || b[f.checksumByte()] == checksumOf(f, b);
}

// `eff` null = unconditional entries only (commands have no state).
void putFixed(const Frame& f, std::vector<uint8_t>& b, const Eff* eff) {
  for (const auto& x : f.fixed) {
    if (!x.when.empty() && !(eff && whenHolds(x.when, *eff))) continue;
    b[x.byte] = uint8_t((b[x.byte] & ~x.mask) | (x.value & x.mask));
  }
}

bool fixedOk(const Frame& f, const std::vector<uint8_t>& b, const Eff* eff) {
  for (const auto& x : f.fixed) {
    if (!x.when.empty() && !(eff && whenHolds(x.when, *eff))) continue;
    if ((b[x.byte] & x.mask) != (x.value & x.mask)) return false;
  }
  return true;
}

struct FrameBuf {
  const Frame* def;
  std::vector<uint8_t> bytes;
};

int indexOf(const std::vector<FrameBuf>& fb, const std::string& name) {
  for (size_t i = 0; i < fb.size(); ++i)
    if (fb[i].def->name == name) return int(i);
  return -1;
}

std::vector<FrameBuf> stateBuffers(const Model& m) {
  std::vector<FrameBuf> fb;
  for (const auto& n : m.state.frames) {
    const Frame* fr = m.frame(n);
    fb.push_back({fr, std::vector<uint8_t>(size_t(fr->length), 0)});
  }
  return fb;
}

struct Item {
  const Field* field;
  long long logical;
  long long raw;
};

}  // namespace

bool encodeState(const Model& m, const State& st, Frames& out, Error& err) {
  for (const auto& kv : st)
    if (!m.field(kv.first)) return fail(err, "unknown_field", "unknown field " + q(kv.first));
  std::vector<FrameBuf> fb = stateBuffers(m);

  // Pass 1: validate every applicable field and convert it to a raw value (fields come in `when` order).
  Eff eff;
  std::vector<Item> items;
  for (const auto& f : m.fields) {
    if (indexOf(fb, f.frame) < 0 || !whenHolds(f.when, eff)) continue;
    auto it = st.find(f.name);
    if (it == st.end()) return fail(err, "missing_field", "field " + q(f.name) + " is missing from the state");
    const Value& v = it->second;
    Item item{&f, 0, 0};
    if (f.type == FieldType::Bool) {
      const bool* b = std::get_if<bool>(&v);
      if (!b) return fail(err, "bad_type", "field " + q(f.name) + " must be a boolean");
      item.logical = *b ? 1 : 0;
      item.raw = *b ? f.on : f.off;
    } else if (f.type == FieldType::Enum) {
      const std::string* s = std::get_if<std::string>(&v);
      if (!s) return fail(err, "bad_type", "field " + q(f.name) + " must be a value name");
      const EnumValue* ev = f.enumValue(*s);
      if (!ev) return fail(err, "bad_value", "field " + q(f.name) + " has no value named " + q(*s));
      item.logical = item.raw = ev->raw;
    } else {
      const int32_t* n = std::get_if<int32_t>(&v);
      if (!n) return fail(err, "bad_type", "field " + q(f.name) + " must be an integer");
      Bounds b = boundsFor(m, f, eff);
      if (!b.contains(*n))
        return fail(err, "out_of_range", "field " + q(f.name) + " value " + std::to_string(*n) + " is out of range");
      item.logical = *n;
      item.raw = item.logical * f.scale;
      long long lo = f.is_signed ? -(1LL << (f.width - 1)) : 0;
      long long hi = f.is_signed ? (1LL << (f.width - 1)) - 1 : (1LL << f.width) - 1;
      if (item.raw < lo || item.raw > hi)
        return fail(err, "out_of_range",
                    "field " + q(f.name) + " value " + std::to_string(*n) + " does not fit in " +
                        std::to_string(f.width) + " bits");
    }
    eff[f.name] = item.logical;
    items.push_back(item);
  }

  // Pass 2: zero-filled frames -> fixed bits -> fields -> checksums.
  for (auto& x : fb) putFixed(*x.def, x.bytes, &eff);
  for (const auto& it : items) {
    const Field& f = *it.field;
    auto& bytes = fb[size_t(indexOf(fb, f.frame))].bytes;
    long long raw = it.raw;
    if (f.present_bit >= 0) {
      setBits(bytes, f.present_bit, 1, it.logical != 0 ? 1 : 0);
      if (it.logical == 0) {
        if (!f.has_absent) continue;
        raw = f.absent;
      }
    }
    setBits(bytes, f.bit, f.width, uint64_t(raw) & widthMask(f.width));
  }
  out.clear();
  for (auto& x : fb) {
    putChecksum(*x.def, x.bytes);
    out.push_back(x.bytes);
  }
  return true;
}

bool encodeCommand(const Model& m, const std::string& name, Frames& out, Error& err) {
  for (const auto& c : m.commands) {
    if (c.name != name) continue;
    const Frame* fr = m.frame(c.frame);
    std::vector<uint8_t> b(size_t(fr->length), 0);
    putFixed(*fr, b, nullptr);
    for (const auto& s : c.set) b[s.byte] = uint8_t(s.value);
    putChecksum(*fr, b);
    out.clear();
    out.push_back(b);
    return true;
  }
  return fail(err, "unknown_command", "unknown command " + q(name));
}

namespace {

bool decodeState(const Model& m, const Frames& frames, State& st, Error& err) {
  std::vector<FrameBuf> fb = stateBuffers(m);
  if (frames.size() != fb.size())
    return fail(err, "length", "expected " + std::to_string(fb.size()) + " frames, got " + std::to_string(frames.size()));
  for (size_t i = 0; i < fb.size(); ++i) {
    if (frames[i].size() != size_t(fb[i].def->length))
      return fail(err, "length", "frame " + q(fb[i].def->name) + " must be " + std::to_string(fb[i].def->length) +
                                     " bytes, got " + std::to_string(frames[i].size()));
    fb[i].bytes = frames[i];
  }
  for (const auto& x : fb)
    if (!checksumOk(*x.def, x.bytes)) return fail(err, "checksum", "checksum mismatch in frame " + q(x.def->name));

  Eff eff;
  State out;
  for (const auto& f : m.fields) {
    int fi = indexOf(fb, f.frame);
    if (fi < 0 || !whenHolds(f.when, eff)) continue;
    const auto& bytes = fb[size_t(fi)].bytes;
    uint64_t u = getBits(bytes, f.bit, f.width);
    if (f.type == FieldType::Bool) {
      long long raw = (long long)u;
      if (raw != f.on && raw != f.off)
        return fail(err, "bad_value", "field " + q(f.name) + " has raw value " + std::to_string(raw) + ", neither on nor off");
      out[f.name] = (raw == f.on);
      eff[f.name] = (raw == f.on) ? 1 : 0;
    } else if (f.type == FieldType::Enum) {
      const EnumValue* hit = nullptr;
      for (const auto& ev : f.values)
        if (ev.raw == (long long)u) hit = &ev;
      if (!hit) return fail(err, "bad_value", "field " + q(f.name) + " has undefined raw value " + std::to_string(u));
      out[f.name] = hit->name;
      eff[f.name] = hit->raw;
    } else {
      long long raw = (long long)u;
      if (f.is_signed && f.width < 64 && (u >> (f.width - 1)) & 1) raw -= 1LL << f.width;
      long long v = 0;
      if (f.present_bit >= 0 && getBits(bytes, f.present_bit, 1) == 0) {
        v = 0;  // not set
      } else {
        if (raw % f.scale != 0)
          return fail(err, "scale", "field " + q(f.name) + " raw value " + std::to_string(raw) +
                                        " is not a multiple of its scale " + std::to_string(f.scale));
        v = raw / f.scale;
      }
      out[f.name] = int32_t(v);
      eff[f.name] = v;
    }
  }
  for (const auto& x : fb)
    if (!fixedOk(*x.def, x.bytes, &eff)) return fail(err, "fixed", "fixed bits differ in frame " + q(x.def->name));
  st = out;
  return true;
}

bool matchesCommand(const Model& m, const Command& c, const std::vector<uint8_t>& b) {
  const Frame* fr = m.frame(c.frame);
  if (b.size() != size_t(fr->length) || !checksumOk(*fr, b) || !fixedOk(*fr, b, nullptr)) return false;
  for (const auto& s : c.set)
    if (b[s.byte] != uint8_t(s.value)) return false;
  return true;
}

}  // namespace

bool decodeFrames(const Model& m, const Frames& frames, Decoded& out, Error& err) {
  State st;
  Error stateErr;
  if (decodeState(m, frames, st, stateErr)) {
    out.isCommand = false;
    out.command.clear();
    out.state = st;
    return true;
  }
  if (frames.size() == 1)
    for (const auto& c : m.commands)
      if (matchesCommand(m, c, frames[0])) {
        out.isCommand = true;
        out.command = c.name;
        out.state.clear();
        return true;
      }
  err = stateErr;
  return false;
}

}  // namespace irdef
