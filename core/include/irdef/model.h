// irdef: air-conditioner IR model definition (plain data + loader). C++17, no Arduino dependency.
#pragma once
#include <string>
#include <vector>

namespace irdef {

struct Error {
  std::string code;     // short English code, e.g. "overlap"
  std::string message;  // English sentence naming the offending key/field/frame
};

struct Timing {
  std::string name;
  int carrier_hz = 38000;
  std::vector<int> preamble;
  int preamble_gap = 0;
  std::vector<int> header;
  int bit_mark = 0;
  int zero_space = 0;
  int one_space = 0;
  int frame_gap = 0;
  std::string bit_order = "lsb";  // "lsb" or "msb"
};

// A value in a `when` list or a rule's `set`. After loading, `num` is the field's logical value:
// enum -> raw value from `values`; int -> the logical integer (before `scale`); bool -> logical 0/1
// (true=1, false=0, NOT the field's raw `on`/`off`; the codec converts).
struct DefValue {
  bool is_name = false;
  std::string name;
  long long num = 0;
};

// One `when` term: field must hold one of `values`. A `when` is the AND of its terms.
struct WhenTerm {
  std::string field;
  std::vector<DefValue> values;
};
using When = std::vector<WhenTerm>;

struct Checksum {
  bool present = false;
  std::string type;  // "sum8" or "xor8"
  int at = -1;       // byte index; -1 = last byte of the frame
  int from = 0;      // first byte covered (inclusive)
  int to = -1;       // last byte covered (inclusive); -1 = the byte before `at`
};

struct FixedByte {
  int byte = 0;
  int value = 0;
  int mask = 0xFF;
  When when;  // empty = always
};

struct Frame {
  std::string name;
  int length = 0;  // bytes
  Checksum checksum;
  std::vector<FixedByte> fixed;
  int checksumByte() const { return checksum.present ? (checksum.at < 0 ? length - 1 : checksum.at) : -1; }
  // Last byte covered by the checksum (inclusive); less than checksum.from when nothing is covered.
  int checksumLast() const { return checksum.to < 0 ? checksumByte() - 1 : checksum.to; }
};

struct Protocol {
  std::string library;  // name of a library protocol, or ...
  std::string timing;   // ... name of an entry of `timings` (exactly one is non-empty)
};

struct EnumValue {
  std::string name;
  long long raw = 0;
};

struct Range {
  std::string mode;  // mode value name
  long long min = 0;
  long long max = 0;
};

enum class FieldType { Bool, Int, Enum };

struct Field {
  std::string name;
  FieldType type = FieldType::Bool;
  std::string frame;
  int bit = 0;    // frame-wide bit number: byte*8 + bit-in-byte (0 = LSB)
  int width = 1;  // bits
  // bool
  long long on = 1;
  long long off = 0;
  // int
  long long scale = 1;
  bool is_signed = false;
  bool has_min = false, has_max = false;
  long long min = 0, max = 0;
  std::vector<Range> ranges;  // per-mode ranges; preferred over min/max when present
  // enum
  std::vector<EnumValue> values;
  // presence bit
  int present_bit = -1;  // -1 = none
  bool has_absent = false;
  long long absent = 0;
  // initial value (optional); default_value.num is the logical value, like other DefValues
  bool has_default = false;
  DefValue default_value;
  When when;  // empty = always
  const EnumValue* enumValue(const std::string& n) const {
    for (const auto& v : values)
      if (v.name == n) return &v;
    return nullptr;
  }
};

struct SetByte {
  int byte = 0;
  int value = 0;
};

struct Command {
  std::string name;
  std::string frame;
  Protocol protocol;
  std::vector<SetByte> set;
};

struct StateDef {
  std::vector<std::string> frames;
  Protocol protocol;
};

struct SetItem {
  std::string field;
  DefValue value;
};

struct Rule {
  bool exclusive = false;
  When when;                       // when+set form
  std::vector<SetItem> set;        // when+set form
  std::vector<std::string> fields; // exclusive form
};

struct Model {
  int schema = 0;
  std::string name;
  std::string meta_json;    // `meta` re-serialized as JSON ("" if absent)
  std::string labels_json;  // `labels` re-serialized as JSON ("" if absent)
  std::vector<Timing> timings;
  std::vector<Frame> frames;
  StateDef state;
  std::vector<Command> commands;
  std::vector<Field> fields;  // ordered so that a field referenced in another's `when` comes first
  std::vector<Rule> rules;

  const Field* field(const std::string& n) const;
  const Frame* frame(const std::string& n) const;
  const Timing* timing(const std::string& n) const;
};

// Parses and validates a definition. On failure returns false and fills `err`; `out` is then unspecified.
bool loadModel(const char* json, Model& out, Error& err);

}  // namespace irdef
