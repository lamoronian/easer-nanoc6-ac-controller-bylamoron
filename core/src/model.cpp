// Loading and validation of a model definition (see irdef/model.h). Parsing only; no codec logic here.
#include "irdef/model.h"

#include <ArduinoJson.h>

#include <cstring>
#include <initializer_list>
#include <set>

namespace irdef {

const Field* Model::field(const std::string& n) const {
  for (const auto& f : fields)
    if (f.name == n) return &f;
  return nullptr;
}
const Frame* Model::frame(const std::string& n) const {
  for (const auto& f : frames)
    if (f.name == n) return &f;
  return nullptr;
}
const Timing* Model::timing(const std::string& n) const {
  for (const auto& t : timings)
    if (t.name == n) return &t;
  return nullptr;
}

namespace {

bool fail(Error& e, const char* code, const std::string& msg) {
  e.code = code;
  e.message = msg;
  return false;
}

std::string q(const std::string& s) { return "'" + s + "'"; }

bool has(JsonObjectConst o, const char* key) { return !o[key].isNull(); }

bool needKey(JsonObjectConst o, const char* key, const std::string& where, Error& e) {
  if (!has(o, key)) return fail(e, "missing_key", "missing key " + q(key) + " in " + where);
  return true;
}

bool checkKeys(JsonObjectConst o, std::initializer_list<const char*> allowed, const std::string& where, Error& e) {
  for (JsonPairConst kv : o) {
    bool ok = false;
    for (const char* a : allowed)
      if (std::strcmp(kv.key().c_str(), a) == 0) ok = true;
    if (!ok) return fail(e, "unknown_key", "unknown key " + q(kv.key().c_str()) + " in " + where);
  }
  return true;
}

bool asObject(JsonVariantConst v, const std::string& what, JsonObjectConst& out, Error& e) {
  if (!v.is<JsonObjectConst>()) return fail(e, "bad_type", what + " must be an object");
  out = v.as<JsonObjectConst>();
  return true;
}

bool asArray(JsonVariantConst v, const std::string& what, JsonArrayConst& out, Error& e) {
  if (!v.is<JsonArrayConst>()) return fail(e, "bad_type", what + " must be an array");
  out = v.as<JsonArrayConst>();
  return true;
}

bool readStr(JsonVariantConst v, const std::string& what, std::string& out, Error& e) {
  if (!v.is<const char*>()) return fail(e, "bad_type", what + " must be a string");
  out = v.as<const char*>();
  return true;
}

bool readLL(JsonVariantConst v, const std::string& what, long long& out, Error& e) {
  if (!v.is<long long>()) return fail(e, "bad_type", what + " must be an integer");
  out = v.as<long long>();
  return true;
}

bool readInt(JsonVariantConst v, const std::string& what, long long lo, long long hi, int& out, Error& e) {
  long long n;
  if (!readLL(v, what, n, e)) return false;
  if (n < lo || n > hi)
    return fail(e, "bad_value", what + " must be in " + std::to_string(lo) + ".." + std::to_string(hi));
  out = static_cast<int>(n);
  return true;
}

bool readBool(JsonVariantConst v, const std::string& what, bool& out, Error& e) {
  if (!v.is<bool>()) return fail(e, "bad_type", what + " must be true or false");
  out = v.as<bool>();
  return true;
}

bool readValue(JsonVariantConst v, const std::string& what, DefValue& out, Error& e) {
  if (v.is<const char*>()) {
    out.is_name = true;
    out.name = v.as<const char*>();
    out.num = 0;
  } else if (v.is<bool>()) {
    out.is_name = false;
    out.num = v.as<bool>() ? 1 : 0;
  } else if (v.is<long long>()) {
    out.is_name = false;
    out.num = v.as<long long>();
  } else {
    return fail(e, "bad_type", what + " must be a name, an integer or a boolean");
  }
  return true;
}

bool readWhen(JsonVariantConst v, const std::string& what, When& out, Error& e) {
  JsonObjectConst o;
  if (!asObject(v, what, o, e)) return false;
  for (JsonPairConst kv : o) {
    WhenTerm t;
    t.field = kv.key().c_str();
    std::string w = what + " term " + q(t.field);
    JsonVariantConst val = kv.value();
    if (val.is<JsonArrayConst>()) {
      for (JsonVariantConst item : val.as<JsonArrayConst>()) {
        DefValue x;
        if (!readValue(item, w, x, e)) return false;
        t.values.push_back(x);
      }
    } else {
      DefValue x;
      if (!readValue(val, w, x, e)) return false;
      t.values.push_back(x);
    }
    if (t.values.empty()) return fail(e, "bad_value", w + " has an empty value list");
    out.push_back(t);
  }
  return true;
}

bool readProtocol(JsonVariantConst v, const std::string& what, Protocol& out, Error& e) {
  JsonObjectConst o;
  if (!asObject(v, what, o, e)) return false;
  if (!checkKeys(o, {"library", "timing"}, what, e)) return false;
  bool l = has(o, "library"), t = has(o, "timing");
  if (l == t) return fail(e, "bad_value", what + " must have exactly one of 'library' and 'timing'");
  if (l && !readStr(o["library"], "'library' of " + what, out.library, e)) return false;
  if (t && !readStr(o["timing"], "'timing' of " + what, out.timing, e)) return false;
  return true;
}

bool readIntList(JsonVariantConst v, const std::string& what, std::vector<int>& out, Error& e) {
  JsonArrayConst a;
  if (!asArray(v, what, a, e)) return false;
  for (JsonVariantConst item : a) {
    int n;
    if (!readInt(item, what + " item", 0, 10000000, n, e)) return false;
    out.push_back(n);
  }
  return true;
}

bool readTiming(const std::string& name, JsonVariantConst v, Timing& t, Error& e) {
  std::string where = "timing " + q(name);
  JsonObjectConst o;
  if (!asObject(v, where, o, e)) return false;
  if (!checkKeys(o, {"carrier_hz", "preamble", "preamble_gap", "header", "bit_mark", "zero_space", "one_space",
                     "frame_gap", "bit_order"}, where, e))
    return false;
  t.name = name;
  for (const char* k : {"carrier_hz", "header", "bit_mark", "zero_space", "one_space"})
    if (!needKey(o, k, where, e)) return false;
  if (!readInt(o["carrier_hz"], "'carrier_hz' of " + where, 1, 1000000, t.carrier_hz, e)) return false;
  if (has(o, "preamble") && !readIntList(o["preamble"], "'preamble' of " + where, t.preamble, e)) return false;
  if (has(o, "preamble_gap") && !readInt(o["preamble_gap"], "'preamble_gap' of " + where, 0, 10000000, t.preamble_gap, e))
    return false;
  if (!readIntList(o["header"], "'header' of " + where, t.header, e)) return false;
  if (!readInt(o["bit_mark"], "'bit_mark' of " + where, 0, 10000000, t.bit_mark, e)) return false;
  if (!readInt(o["zero_space"], "'zero_space' of " + where, 0, 10000000, t.zero_space, e)) return false;
  if (!readInt(o["one_space"], "'one_space' of " + where, 0, 10000000, t.one_space, e)) return false;
  if (has(o, "frame_gap") && !readInt(o["frame_gap"], "'frame_gap' of " + where, 0, 100000000, t.frame_gap, e))
    return false;
  if (has(o, "bit_order")) {
    if (!readStr(o["bit_order"], "'bit_order' of " + where, t.bit_order, e)) return false;
    if (t.bit_order != "lsb" && t.bit_order != "msb")
      return fail(e, "bad_value", "'bit_order' of " + where + " must be \"lsb\" or \"msb\"");
  }
  return true;
}

bool readFrame(const std::string& name, JsonVariantConst v, Frame& f, Error& e) {
  std::string where = "frame " + q(name);
  JsonObjectConst o;
  if (!asObject(v, where, o, e)) return false;
  if (!checkKeys(o, {"length", "checksum", "fixed"}, where, e)) return false;
  f.name = name;
  if (!needKey(o, "length", where, e)) return false;
  if (!readInt(o["length"], "'length' of " + where, 1, 1024, f.length, e)) return false;
  if (has(o, "checksum")) {
    JsonObjectConst c;
    std::string cw = "'checksum' of " + where;
    if (!asObject(o["checksum"], cw, c, e)) return false;
    if (!checkKeys(c, {"type", "at", "from", "to"}, cw, e)) return false;
    if (!needKey(c, "type", cw, e)) return false;
    f.checksum.present = true;
    if (!readStr(c["type"], "'type' of " + cw, f.checksum.type, e)) return false;
    if (f.checksum.type != "sum8" && f.checksum.type != "xor8")
      return fail(e, "bad_value", "'type' of " + cw + " must be \"sum8\" or \"xor8\"");
    if (has(c, "at")) {
      if (!readInt(c["at"], "'at' of " + cw, 0, 1 << 20, f.checksum.at, e)) return false;
      if (f.checksum.at >= f.length) return fail(e, "out_of_frame", "'at' of " + cw + " is outside the frame");
    }
    if (has(c, "from") && !readInt(c["from"], "'from' of " + cw, 0, 1 << 20, f.checksum.from, e)) return false;
    if (has(c, "to") && !readInt(c["to"], "'to' of " + cw, 0, 1 << 20, f.checksum.to, e)) return false;
    if (has(c, "from") || has(c, "to")) {
      int at = f.checksumByte(), last = f.checksumLast();
      if (f.checksum.from >= f.length) return fail(e, "bad_value", "'from' of " + cw + " is outside the frame");
      if (last >= f.length) return fail(e, "bad_value", "'to' of " + cw + " is outside the frame");
      if (f.checksum.from > last) return fail(e, "bad_value", "'from' of " + cw + " is after 'to'");
      if (f.checksum.from <= at && at <= last)
        return fail(e, "bad_value", "the range of " + cw + " must not include the checksum byte itself");
    }
  }
  if (has(o, "fixed")) {
    JsonArrayConst a;
    if (!asArray(o["fixed"], "'fixed' of " + where, a, e)) return false;
    int idx = 0;
    for (JsonVariantConst item : a) {
      std::string fw = "fixed entry " + std::to_string(idx++) + " of " + where;
      JsonObjectConst fo;
      if (!asObject(item, fw, fo, e)) return false;
      if (!checkKeys(fo, {"byte", "value", "mask", "when"}, fw, e)) return false;
      if (!needKey(fo, "byte", fw, e) || !needKey(fo, "value", fw, e)) return false;
      FixedByte fb;
      if (!readInt(fo["byte"], "'byte' of " + fw, 0, 1 << 20, fb.byte, e)) return false;
      if (fb.byte >= f.length) return fail(e, "out_of_frame", "'byte' of " + fw + " is outside the frame");
      if (!readInt(fo["value"], "'value' of " + fw, 0, 255, fb.value, e)) return false;
      if (has(fo, "mask") && !readInt(fo["mask"], "'mask' of " + fw, 0, 255, fb.mask, e)) return false;
      if (has(fo, "when") && !readWhen(fo["when"], "'when' of " + fw, fb.when, e)) return false;
      f.fixed.push_back(fb);
    }
  }
  return true;
}

bool readField(const std::string& name, JsonVariantConst v, Field& f, Error& e) {
  std::string where = "field " + q(name);
  JsonObjectConst o;
  if (!asObject(v, where, o, e)) return false;
  if (!checkKeys(o, {"type", "frame", "bit", "width", "scale", "signed", "on", "off", "values", "min", "max",
                     "ranges", "present_bit", "absent", "when", "default"}, where, e))
    return false;
  f.name = name;
  for (const char* k : {"type", "frame", "bit"})
    if (!needKey(o, k, where, e)) return false;
  std::string type;
  if (!readStr(o["type"], "'type' of " + where, type, e)) return false;
  if (type == "bool") f.type = FieldType::Bool;
  else if (type == "int") f.type = FieldType::Int;
  else if (type == "enum") f.type = FieldType::Enum;
  else return fail(e, "bad_value", "'type' of " + where + " must be \"bool\", \"int\" or \"enum\"");
  if (!readStr(o["frame"], "'frame' of " + where, f.frame, e)) return false;
  if (!readInt(o["bit"], "'bit' of " + where, 0, 1 << 20, f.bit, e)) return false;
  if (has(o, "width")) {
    if (!readInt(o["width"], "'width' of " + where, 1, 32, f.width, e)) return false;
  } else if (f.type == FieldType::Bool) {
    f.width = 1;
  } else {
    return fail(e, "missing_key", "missing key 'width' in " + where);
  }
  if (has(o, "scale")) {
    long long s;
    if (!readLL(o["scale"], "'scale' of " + where, s, e)) return false;
    if (s < 1) return fail(e, "bad_value", "'scale' of " + where + " must be at least 1");
    f.scale = s;
  }
  if (has(o, "signed") && !readBool(o["signed"], "'signed' of " + where, f.is_signed, e)) return false;
  if (has(o, "on") && !readLL(o["on"], "'on' of " + where, f.on, e)) return false;
  if (has(o, "off") && !readLL(o["off"], "'off' of " + where, f.off, e)) return false;
  if (has(o, "min")) {
    if (!readLL(o["min"], "'min' of " + where, f.min, e)) return false;
    f.has_min = true;
  }
  if (has(o, "max")) {
    if (!readLL(o["max"], "'max' of " + where, f.max, e)) return false;
    f.has_max = true;
  }
  if (f.type == FieldType::Enum) {
    if (!needKey(o, "values", where, e)) return false;
    JsonObjectConst vo;
    if (!asObject(o["values"], "'values' of " + where, vo, e)) return false;
    for (JsonPairConst kv : vo) {
      EnumValue ev;
      ev.name = kv.key().c_str();
      if (!readLL(kv.value(), "value " + q(ev.name) + " of " + where, ev.raw, e)) return false;
      if (ev.raw < 0 || ev.raw >= (1LL << f.width))
        return fail(e, "bad_value", "value " + q(ev.name) + " of " + where + " does not fit in " +
                                        std::to_string(f.width) + " bits");
      f.values.push_back(ev);
    }
    if (f.values.empty()) return fail(e, "bad_value", "'values' of " + where + " is empty");
  } else if (has(o, "values")) {
    return fail(e, "bad_value", "'values' is only allowed for enum fields (" + where + ")");
  }
  if (has(o, "ranges")) {
    JsonObjectConst ro;
    if (!asObject(o["ranges"], "'ranges' of " + where, ro, e)) return false;
    for (JsonPairConst kv : ro) {
      Range r;
      r.mode = kv.key().c_str();
      std::string rw = "range " + q(r.mode) + " of " + where;
      JsonArrayConst ra;
      if (!asArray(kv.value(), rw, ra, e)) return false;
      if (ra.size() != 2) return fail(e, "bad_value", rw + " must be [min, max]");
      if (!readLL(ra[0], rw, r.min, e) || !readLL(ra[1], rw, r.max, e)) return false;
      f.ranges.push_back(r);
    }
  }
  if (has(o, "present_bit") && !readInt(o["present_bit"], "'present_bit' of " + where, 0, 1 << 20, f.present_bit, e))
    return false;
  if (has(o, "absent")) {
    if (!readLL(o["absent"], "'absent' of " + where, f.absent, e)) return false;
    f.has_absent = true;
  }
  if (has(o, "when") && !readWhen(o["when"], "'when' of " + where, f.when, e)) return false;
  if (has(o, "default")) {
    JsonVariantConst d = o["default"];
    std::string dw = "'default' of " + where;
    f.has_default = true;
    if (f.type == FieldType::Bool) {
      bool b;
      if (!readBool(d, dw, b, e)) return false;
      f.default_value.num = b ? 1 : 0;
    } else if (f.type == FieldType::Enum) {
      std::string n;
      if (!readStr(d, dw, n, e)) return false;
      const EnumValue* ev = f.enumValue(n);
      if (!ev) return fail(e, "bad_value", dw + " is not a value of the field: " + q(n));
      f.default_value.is_name = true;
      f.default_value.name = n;
      f.default_value.num = ev->raw;
    } else {
      long long n;
      if (!readLL(d, dw, n, e)) return false;
      if ((f.has_min && n < f.min) || (f.has_max && n > f.max))
        return fail(e, "out_of_range", dw + " is outside min/max");
      f.default_value.num = n;
    }
  }
  return true;
}

bool readCommand(const std::string& name, JsonVariantConst v, Command& c, Error& e) {
  std::string where = "command " + q(name);
  JsonObjectConst o;
  if (!asObject(v, where, o, e)) return false;
  if (!checkKeys(o, {"frame", "protocol", "set"}, where, e)) return false;
  c.name = name;
  if (!needKey(o, "frame", where, e) || !needKey(o, "protocol", where, e)) return false;
  if (!readStr(o["frame"], "'frame' of " + where, c.frame, e)) return false;
  if (!readProtocol(o["protocol"], "'protocol' of " + where, c.protocol, e)) return false;
  if (has(o, "set")) {
    JsonArrayConst a;
    if (!asArray(o["set"], "'set' of " + where, a, e)) return false;
    for (JsonVariantConst item : a) {
      std::string sw = "'set' entry of " + where;
      JsonObjectConst so;
      if (!asObject(item, sw, so, e)) return false;
      if (!checkKeys(so, {"byte", "value"}, sw, e)) return false;
      if (!needKey(so, "byte", sw, e) || !needKey(so, "value", sw, e)) return false;
      SetByte sb;
      if (!readInt(so["byte"], "'byte' of " + sw, 0, 1 << 20, sb.byte, e)) return false;
      if (!readInt(so["value"], "'value' of " + sw, 0, 255, sb.value, e)) return false;
      c.set.push_back(sb);
    }
  }
  return true;
}

bool readRule(int index, JsonVariantConst v, Rule& r, Error& e) {
  std::string where = "rule " + std::to_string(index);
  JsonObjectConst o;
  if (!asObject(v, where, o, e)) return false;
  if (!checkKeys(o, {"when", "set", "exclusive"}, where, e)) return false;
  if (has(o, "exclusive")) {
    if (has(o, "when") || has(o, "set"))
      return fail(e, "bad_value", where + " mixes 'exclusive' with 'when'/'set'");
    r.exclusive = true;
    JsonArrayConst a;
    if (!asArray(o["exclusive"], "'exclusive' of " + where, a, e)) return false;
    for (JsonVariantConst item : a) {
      std::string n;
      if (!readStr(item, "'exclusive' item of " + where, n, e)) return false;
      r.fields.push_back(n);
    }
    if (r.fields.size() < 2) return fail(e, "bad_value", "'exclusive' of " + where + " needs at least two fields");
    return true;
  }
  if (!needKey(o, "when", where, e) || !needKey(o, "set", where, e)) return false;
  if (!readWhen(o["when"], "'when' of " + where, r.when, e)) return false;
  JsonObjectConst so;
  if (!asObject(o["set"], "'set' of " + where, so, e)) return false;
  for (JsonPairConst kv : so) {
    SetItem s;
    s.field = kv.key().c_str();
    if (!readValue(kv.value(), "'set' value " + q(s.field) + " of " + where, s.value, e)) return false;
    r.set.push_back(s);
  }
  if (r.set.empty()) return fail(e, "bad_value", "'set' of " + where + " is empty");
  return true;
}

// Resolves enum names in a value to raw numbers, checking them against the field's definition.
bool resolveValue(const Field& f, DefValue& v, const std::string& where, Error& e) {
  if (!v.is_name) return true;
  if (f.type != FieldType::Enum)
    return fail(e, "bad_value", "name " + q(v.name) + " used for non-enum field " + q(f.name) + " in " + where);
  const EnumValue* ev = f.enumValue(v.name);
  if (!ev) return fail(e, "bad_value", "unknown value " + q(v.name) + " of field " + q(f.name) + " in " + where);
  v.num = ev->raw;
  return true;
}

bool resolveWhen(const Model& m, When& w, const std::string& where, Error& e) {
  for (auto& t : w) {
    const Field* f = m.field(t.field);
    if (!f) return fail(e, "unknown_field", "unknown field " + q(t.field) + " in " + where);
    for (auto& v : t.values)
      if (!resolveValue(*f, v, where, e)) return false;
  }
  return true;
}

// Two conditions can never both hold if they constrain the same field to disjoint value sets.
bool disjointWhens(const When& a, const When& b) {
  for (const auto& ta : a)
    for (const auto& tb : b) {
      if (ta.field != tb.field) continue;
      bool common = false;
      for (const auto& va : ta.values)
        for (const auto& vb : tb.values)
          if (va.num == vb.num) common = true;
      if (!common) return true;
    }
  return false;
}

// `f` writes its value bits only when non-zero (it has a presence bit), so a condition that
// requires it to be 0 can never hold at the same time as its value bits are written.
bool requiresZero(const When& w, const Field& f) {
  for (const auto& t : w) {
    if (t.field != f.name || t.values.empty()) continue;
    bool allZero = true;
    for (const auto& v : t.values)
      if (v.num != 0) allZero = false;
    if (allZero) return true;
  }
  return false;
}

struct Claim {
  int kind;  // 0 field value bits, 1 field presence bit, 2 fixed byte, 3 checksum byte
  const Field* field;
  const When* when;
  std::string frame;
  std::string label;
  std::vector<int> bits;
};

bool mutuallyExclusive(const Claim& a, const Claim& b) {
  if (a.kind == 3 || b.kind == 3) return false;
  if (disjointWhens(*a.when, *b.when)) return true;
  if (a.kind == 0 && a.field->present_bit >= 0 && !a.field->has_absent && requiresZero(*b.when, *a.field)) return true;
  if (b.kind == 0 && b.field->present_bit >= 0 && !b.field->has_absent && requiresZero(*a.when, *b.field)) return true;
  return false;
}

bool checkOverlaps(const Model& m, Error& e) {
  static const When kNone;
  std::vector<Claim> claims;
  for (const auto& f : m.fields) {
    Claim v{0, &f, &f.when, f.frame, "field " + q(f.name), {}};
    for (int i = 0; i < f.width; ++i) v.bits.push_back(f.bit + i);
    if (f.present_bit >= 0) {
      if (f.present_bit >= f.bit && f.present_bit < f.bit + f.width)
        return fail(e, "overlap", "'present_bit' of field " + q(f.name) + " lies inside its own value bits");
      claims.push_back({1, &f, &f.when, f.frame, "presence bit of field " + q(f.name), {f.present_bit}});
    }
    claims.push_back(v);
  }
  for (const auto& fr : m.frames) {
    for (const auto& fb : fr.fixed) {
      Claim c{2, nullptr, &fb.when, fr.name, "fixed byte " + std::to_string(fb.byte), {}};
      for (int i = 0; i < 8; ++i)
        if (fb.mask & (1 << i)) c.bits.push_back(fb.byte * 8 + i);
      claims.push_back(c);
    }
    int cs = fr.checksumByte();
    if (cs >= 0) {
      Claim c{3, nullptr, &kNone, fr.name, "the checksum byte", {}};
      for (int i = 0; i < 8; ++i) c.bits.push_back(cs * 8 + i);
      claims.push_back(c);
    }
  }
  for (size_t i = 0; i < claims.size(); ++i)
    for (size_t j = i + 1; j < claims.size(); ++j) {
      const Claim &a = claims[i], &b = claims[j];
      if (a.frame != b.frame) continue;
      if (a.kind >= 2 && b.kind >= 2) continue;
      if (a.field && a.field == b.field) continue;
      int hit = -1;
      for (int x : a.bits)
        for (int y : b.bits)
          if (x == y && hit < 0) hit = x;
      if (hit < 0) continue;
      if (mutuallyExclusive(a, b)) continue;
      return fail(e, "overlap", a.label + " and " + b.label + " overlap at bit " + std::to_string(hit) +
                                    " of frame " + q(a.frame));
    }
  return true;
}

bool isModeName(const std::string& n) {
  static const char* names[] = {"auto", "cool", "heat", "dry", "fan"};
  for (const char* x : names)
    if (n == x) return true;
  return false;
}

bool checkRequired(const Model& m, Error& e) {
  struct Req {
    const char* name;
    FieldType type;
    const char* typeName;
  };
  static const Req reqs[] = {{"power", FieldType::Bool, "bool"},
                             {"mode", FieldType::Enum, "enum"},
                             {"temp", FieldType::Int, "int"},
                             {"fan", FieldType::Enum, "enum"}};
  for (const auto& r : reqs) {
    const Field* f = m.field(r.name);
    if (!f) return fail(e, "missing_required", std::string("required field ") + q(r.name) + " is missing");
    if (f->type != r.type)
      return fail(e, "bad_type", std::string("field ") + q(r.name) + " must have type " + q(r.typeName));
  }
  for (const auto& v : m.field("mode")->values)
    if (!isModeName(v.name))
      return fail(e, "bad_mode_name", "mode value name " + q(v.name) +
                                          " is not one of auto, cool, heat, dry, fan");
  return true;
}

bool checkRefs(Model& m, Error& e) {
  const Field* mode = m.field("mode");
  for (auto& f : m.fields) {
    std::string where = "field " + q(f.name);
    const Frame* fr = m.frame(f.frame);
    if (!fr) return fail(e, "unknown_frame", "unknown frame " + q(f.frame) + " in " + where);
    long long bits = static_cast<long long>(fr->length) * 8;
    if (f.bit + f.width > bits)
      return fail(e, "out_of_frame", where + " (bit " + std::to_string(f.bit) + ", width " + std::to_string(f.width) +
                                         ") does not fit in frame " + q(f.frame) + " of " +
                                         std::to_string(fr->length) + " bytes");
    if (f.present_bit >= bits)
      return fail(e, "out_of_frame", "'present_bit' of " + where + " is outside frame " + q(f.frame));
    for (const auto& r : f.ranges)
      if (!mode->enumValue(r.mode))
        return fail(e, "bad_value", "range key " + q(r.mode) + " of " + where + " is not a value of 'mode'");
    if (!resolveWhen(m, f.when, "'when' of " + where, e)) return false;
  }
  for (auto& fr : m.frames)
    for (auto& fb : fr.fixed)
      if (!resolveWhen(m, fb.when, "'when' of a fixed entry of frame " + q(fr.name), e)) return false;
  for (const auto& n : m.state.frames)
    if (!m.frame(n)) return fail(e, "unknown_frame", "unknown frame " + q(n) + " in 'state'");
  if (!m.state.protocol.timing.empty() && !m.timing(m.state.protocol.timing))
    return fail(e, "unknown_timing", "unknown timing " + q(m.state.protocol.timing) + " in 'state'");
  for (const auto& c : m.commands) {
    const Frame* fr = m.frame(c.frame);
    if (!fr) return fail(e, "unknown_frame", "unknown frame " + q(c.frame) + " in command " + q(c.name));
    if (!c.protocol.timing.empty() && !m.timing(c.protocol.timing))
      return fail(e, "unknown_timing", "unknown timing " + q(c.protocol.timing) + " in command " + q(c.name));
    for (const auto& s : c.set)
      if (s.byte >= fr->length)
        return fail(e, "out_of_frame", "'set' byte " + std::to_string(s.byte) + " of command " + q(c.name) +
                                           " is outside frame " + q(c.frame));
  }
  int idx = 0;
  for (auto& r : m.rules) {
    std::string where = "rule " + std::to_string(idx++);
    if (r.exclusive) {
      for (const auto& n : r.fields)
        if (!m.field(n)) return fail(e, "unknown_field", "unknown field " + q(n) + " in " + where);
      continue;
    }
    if (!resolveWhen(m, r.when, "'when' of " + where, e)) return false;
    for (auto& s : r.set) {
      const Field* f = m.field(s.field);
      if (!f) return fail(e, "unknown_field", "unknown field " + q(s.field) + " in 'set' of " + where);
      if (!resolveValue(*f, s.value, "'set' of " + where, e)) return false;
    }
  }
  return true;
}

// Orders fields so that every field referenced by a `when` precedes the field using it.
bool sortFields(Model& m, Error& e) {
  std::vector<Field> in;
  in.swap(m.fields);
  std::vector<bool> done(in.size(), false);
  std::set<std::string> placed;
  while (m.fields.size() < in.size()) {
    bool progress = false;
    for (size_t i = 0; i < in.size(); ++i) {
      if (done[i]) continue;
      bool ready = true;
      for (const auto& t : in[i].when)
        if (!placed.count(t.field)) ready = false;
      if (!ready) continue;
      done[i] = true;
      placed.insert(in[i].name);
      m.fields.push_back(in[i]);
      progress = true;
    }
    if (!progress) {
      std::string names;
      for (size_t i = 0; i < in.size(); ++i)
        if (!done[i]) names += (names.empty() ? "" : ", ") + q(in[i].name);
      m.fields = in;  // keep a consistent object
      return fail(e, "when_cycle", "'when' conditions form a cycle among fields " + names);
    }
  }
  return true;
}

bool parse(const char* json, Model& m, Error& e) {
  JsonDocument doc;
  DeserializationError de = deserializeJson(doc, json);
  if (de) return fail(e, "bad_json", std::string("cannot parse JSON: ") + de.c_str());
  JsonObjectConst root;
  if (!asObject(doc.as<JsonVariantConst>(), "the definition", root, e)) return false;
  if (!checkKeys(root, {"schema", "model", "meta", "labels", "timings", "frames", "state", "commands", "fields", "rules"},
                 "the definition", e))
    return false;
  for (const char* k : {"schema", "model", "frames", "state", "fields"})
    if (!needKey(root, k, "the definition", e)) return false;
  if (!readInt(root["schema"], "'schema'", 0, 1 << 20, m.schema, e)) return false;
  if (m.schema != 1) return fail(e, "bad_value", "unsupported 'schema' " + std::to_string(m.schema) + " (expected 1)");
  if (!readStr(root["model"], "'model'", m.name, e)) return false;
  if (has(root, "meta")) {
    if (!root["meta"].is<JsonObjectConst>()) return fail(e, "bad_type", "'meta' must be an object");
    serializeJson(root["meta"], m.meta_json);
  }
  if (has(root, "labels")) {
    if (!root["labels"].is<JsonObjectConst>()) return fail(e, "bad_type", "'labels' must be an object");
    serializeJson(root["labels"], m.labels_json);
  }
  if (has(root, "timings")) {
    JsonObjectConst o;
    if (!asObject(root["timings"], "'timings'", o, e)) return false;
    for (JsonPairConst kv : o) {
      Timing t;
      if (!readTiming(kv.key().c_str(), kv.value(), t, e)) return false;
      m.timings.push_back(t);
    }
  }
  {
    JsonObjectConst o;
    if (!asObject(root["frames"], "'frames'", o, e)) return false;
    for (JsonPairConst kv : o) {
      Frame f;
      if (!readFrame(kv.key().c_str(), kv.value(), f, e)) return false;
      m.frames.push_back(f);
    }
    if (m.frames.empty()) return fail(e, "bad_value", "'frames' is empty");
  }
  {
    JsonObjectConst o;
    if (!asObject(root["state"], "'state'", o, e)) return false;
    if (!checkKeys(o, {"frames", "protocol"}, "'state'", e)) return false;
    if (!needKey(o, "frames", "'state'", e) || !needKey(o, "protocol", "'state'", e)) return false;
    JsonArrayConst a;
    if (!asArray(o["frames"], "'frames' of 'state'", a, e)) return false;
    for (JsonVariantConst item : a) {
      std::string n;
      if (!readStr(item, "'frames' item of 'state'", n, e)) return false;
      m.state.frames.push_back(n);
    }
    if (m.state.frames.empty()) return fail(e, "bad_value", "'frames' of 'state' is empty");
    if (!readProtocol(o["protocol"], "'protocol' of 'state'", m.state.protocol, e)) return false;
  }
  if (has(root, "commands")) {
    JsonObjectConst o;
    if (!asObject(root["commands"], "'commands'", o, e)) return false;
    for (JsonPairConst kv : o) {
      Command c;
      if (!readCommand(kv.key().c_str(), kv.value(), c, e)) return false;
      m.commands.push_back(c);
    }
  }
  {
    JsonObjectConst o;
    if (!asObject(root["fields"], "'fields'", o, e)) return false;
    for (JsonPairConst kv : o) {
      Field f;
      if (!readField(kv.key().c_str(), kv.value(), f, e)) return false;
      m.fields.push_back(f);
    }
  }
  if (has(root, "rules")) {
    JsonArrayConst a;
    if (!asArray(root["rules"], "'rules'", a, e)) return false;
    int i = 0;
    for (JsonVariantConst item : a) {
      Rule r;
      if (!readRule(i++, item, r, e)) return false;
      m.rules.push_back(r);
    }
  }
  return true;
}

}  // namespace

bool loadModel(const char* json, Model& out, Error& err) {
  out = Model();
  err = Error();
  if (!json) return fail(err, "bad_json", "no input");
  if (!parse(json, out, err)) return false;
  if (!checkRequired(out, err)) return false;
  if (!checkRefs(out, err)) return false;
  if (!sortFields(out, err)) return false;
  return checkOverlaps(out, err);
}

}  // namespace irdef
