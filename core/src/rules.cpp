// irdef rules: applying a model's rules when the user changes fields.
#include "irdef/rules.h"
#include <cstdint>
#include <set>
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

// Checks that `v` suits `f` (variant alternative and enum name) and gives its numeric view
// (bool -> 1/0, int -> the integer, enum -> raw value), the same meaning as DefValue::num.
bool numeric(const Field& f, const Value& v, long long& num, Error& err) {
  if (f.type == FieldType::Bool) {
    const bool* b = std::get_if<bool>(&v);
    if (!b) return fail(err, "bad_type", "field " + q(f.name) + " must be a boolean");
    num = *b ? 1 : 0;
  } else if (f.type == FieldType::Enum) {
    const std::string* s = std::get_if<std::string>(&v);
    if (!s) return fail(err, "bad_type", "field " + q(f.name) + " must be a value name");
    const EnumValue* ev = f.enumValue(*s);
    if (!ev) return fail(err, "bad_value", "field " + q(f.name) + " has no value named " + q(*s));
    num = ev->raw;
  } else {
    const int32_t* n = std::get_if<int32_t>(&v);
    if (!n) return fail(err, "bad_type", "field " + q(f.name) + " must be an integer");
    num = *n;
  }
  return true;
}

// Validates every entry of `st` and adds its numeric view to `eff`.
bool validate(const Model& m, const State& st, Eff& eff, Error& err) {
  for (const auto& kv : st) {
    const Field* f = m.field(kv.first);
    if (!f) return fail(err, "unknown_field", "unknown field " + q(kv.first));
    long long n = 0;
    if (!numeric(*f, kv.second, n, err)) return false;
    eff[kv.first] = n;
  }
  return true;
}

// A rule's `set` value as a state value (enum raw -> its name; the loader has checked the name exists).
Value toValue(const Field& f, const DefValue& v) {
  if (f.type == FieldType::Bool) return Value(v.num != 0);
  if (f.type == FieldType::Int) return Value(int32_t(v.num));
  for (const auto& ev : f.values)
    if (ev.raw == v.num) return Value(ev.name);
  return Value(std::string());
}

Eff effOf(const Model& m, const State& st) {
  Eff eff;
  Error ignored;
  validate(m, st, eff, ignored);  // `st` was validated before
  return eff;
}

// True if some field named in `w` is in `change` with a value different from `prev` (or absent from `prev`).
// `prevEff` and `changeEff` are the numeric views of the validated `prev` and `change`.
bool changesWhen(const When& w, const Eff& prevEff, const Eff& changeEff) {
  for (const auto& t : w) {
    auto c = changeEff.find(t.field);
    if (c == changeEff.end()) continue;
    auto p = prevEff.find(t.field);
    if (p == prevEff.end() || p->second != c->second) return true;
  }
  return false;
}

}  // namespace

bool applyChange(const Model& m, const State& prev, const State& change, State& out, Error& err) {
  Eff prevEff, changeEff;
  if (!validate(m, prev, prevEff, err) || !validate(m, change, changeEff, err)) return false;

  State st = prev;
  for (const auto& kv : change) st[kv.first] = kv.second;

  // Rules run in order and see the sets of the earlier ones; "changed" is judged on prev/change only.
  std::set<std::string> ruleSet;
  for (const auto& r : m.rules) {
    if (r.exclusive || !changesWhen(r.when, prevEff, changeEff) || !whenHolds(r.when, effOf(m, st))) continue;
    for (const auto& s : r.set) {
      st[s.field] = toValue(*m.field(s.field), s.value);
      ruleSet.insert(s.field);
    }
  }

  // Ints the caller put in `change` (and no rule overwrote) are checked; all other ints are clamped.
  Eff eff = effOf(m, st);
  for (const auto& f : m.fields) {
    auto it = st.find(f.name);
    if (f.type != FieldType::Int || it == st.end() || !whenHolds(f.when, eff)) continue;
    Bounds b = boundsFor(m, f, eff);
    long long n = std::get<int32_t>(it->second);
    if (b.contains(n)) continue;
    if (change.count(f.name) && !ruleSet.count(f.name))
      return fail(err, "out_of_range", "field " + q(f.name) + " value " + std::to_string(n) + " is out of range");
    if (b.hasMin && n < b.min) n = b.min;
    if (b.hasMax && n > b.max) n = b.max;
    it->second = int32_t(n);
    eff[f.name] = n;
  }

  for (const auto& r : m.rules) {
    if (!r.exclusive) continue;
    std::string names;
    int count = 0;
    for (const auto& n : r.fields) {
      auto it = eff.find(n);
      if (it == eff.end() || it->second == 0) continue;
      names += (count++ ? ", " : "") + q(n);
    }
    if (count >= 2) return fail(err, "exclusive", "fields " + names + " cannot be non-zero at the same time");
  }

  out = st;
  return true;
}

}  // namespace irdef
