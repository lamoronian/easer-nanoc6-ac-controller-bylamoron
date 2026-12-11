#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include "irdef/irdef_c.h"
#include "irdef/libproto.h"
#include "minitest.h"

namespace {

std::string readFile(const char* path) {
  std::ifstream f(path, std::ios::binary);
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

struct Capture {
  std::string frames_hex;
  std::vector<uint8_t> bytes;  // frames joined
  std::vector<uint32_t> us;
};

int hexVal(char c) { return c >= 'A' ? c - 'A' + 10 : c - '0'; }

// Reads one line of models/daikin/arc469a19/captures.txt by name.
bool loadCapture(const std::string& name, Capture& c) {
  std::ifstream f("models/daikin/arc469a19/captures.txt");
  std::string line;
  while (std::getline(f, line)) {
    if (line.compare(0, name.size() + 1, name + "|") != 0) continue;
    size_t p1 = line.find('|');
    size_t p2 = line.find('|', p1 + 1);
    c.frames_hex = line.substr(p1 + 1, p2 - p1 - 1);
    for (size_t i = 0; i + 1 < c.frames_hex.size();) {
      if (c.frames_hex[i] == ';') {
        ++i;
        continue;
      }
      c.bytes.push_back(uint8_t(hexVal(c.frames_hex[i]) * 16 + hexVal(c.frames_hex[i + 1])));
      i += 2;
    }
    std::stringstream ds(line.substr(p2 + 1));
    std::string tok;
    while (std::getline(ds, tok, ',')) c.us.push_back(uint32_t(std::stoul(tok)));
    return true;
  }
  return false;
}

irdef_model* loadFixture(const char* path) {
  std::string json = readFile(path);
  char err[256] = {0};
  irdef_model* m = irdef_load(json.c_str(), err, sizeof err);
  if (!m) std::cerr << "irdef_load failed: " << err << "\n";
  return m;
}

irdef_model* codecModel() { return loadFixture("core/test/fixtures/codec_model.json"); }

// Minimal model whose state uses the DAIKIN312 library protocol (20 + 19 bytes).
const char* kLibModel = R"({
  "schema": 1,
  "model": "lib-test",
  "frames": {
    "S1": { "length": 20 },
    "S2": { "length": 19 }
  },
  "state": { "frames": ["S1", "S2"], "protocol": { "library": "DAIKIN312" } },
  "fields": {
    "power": { "type": "bool", "frame": "S2", "bit": 0 },
    "mode": { "type": "enum", "frame": "S2", "bit": 8, "width": 4, "values": { "auto": 0, "cool": 3 } },
    "temp": { "type": "int", "frame": "S2", "bit": 16, "width": 8, "min": 16, "max": 32 },
    "fan": { "type": "enum", "frame": "S2", "bit": 24, "width": 4, "values": { "auto": 10, "low": 3 } }
  }
})";

const char* kCoolJson = R"({"power":true,"mode":"cool","temp":24,"on_timer":90,"fan":"auto","swing":true})";

}  // namespace

TEST(lib_daikin312_capture) {
  Capture c;
  ASSERT_TRUE(loadCapture("01_power_on_1", c));
  ASSERT_EQ(c.bytes.size(), size_t(39));
  std::vector<uint8_t> bytes;
  ASSERT_TRUE(irdef::hostLibProto().decode("DAIKIN312", c.us.data(), c.us.size(), bytes));
  ASSERT_EQ(bytes.size(), size_t(39));
  ASSERT_TRUE(bytes == c.bytes);
}

TEST(lib_roundtrip) {
  Capture c;
  ASSERT_TRUE(loadCapture("01_power_on_1", c));
  std::vector<uint32_t> us;
  ASSERT_TRUE(irdef::hostLibProto().encode("DAIKIN312", c.bytes, us));
  ASSERT_TRUE(us.size() > 100);
  ASSERT_EQ(us.size() % 2, size_t(1));  // starts and ends with a mark
  std::vector<uint8_t> back;
  ASSERT_TRUE(irdef::hostLibProto().decode("DAIKIN312", us.data(), us.size(), back));
  ASSERT_TRUE(back == c.bytes);
}

TEST(lib_unknown_protocol) {
  std::vector<uint32_t> us;
  ASSERT_TRUE(!irdef::hostLibProto().encode("NOPE", std::vector<uint8_t>(3, 0), us));
  std::vector<uint8_t> bytes;
  uint32_t one[1] = {100};
  ASSERT_TRUE(!irdef::hostLibProto().decode("NOPE", one, 1, bytes));
}

TEST(c_api_roundtrip) {
  irdef_model* m = codecModel();
  ASSERT_TRUE(m != nullptr);
  char hex[256], json[512], err[256];
  ASSERT_EQ(irdef_encode_state(m, kCoolJson, hex, sizeof hex, err, sizeof err), 0);
  ASSERT_EQ(std::string(hex).size(), size_t((4 + 10) * 2 + 1));  // two frames, ';' between
  ASSERT_TRUE(std::strchr(hex, ';') != nullptr);
  ASSERT_EQ(irdef_decode_frames(m, hex, json, sizeof json, err, sizeof err), 0);
  ASSERT_EQ(std::string(json), std::string(kCoolJson));
  irdef_free(m);
}

TEST(c_api_command) {
  irdef_model* m = codecModel();
  ASSERT_TRUE(m != nullptr);
  char hex[64], json[64], err[256];
  ASSERT_EQ(irdef_encode_command(m, "clean", hex, sizeof hex, err, sizeof err), 0);
  ASSERT_EQ(std::string(hex).size(), size_t(10));
  ASSERT_EQ(irdef_decode_frames(m, hex, json, sizeof json, err, sizeof err), 0);
  ASSERT_EQ(std::string(json), std::string("{\"command\":\"clean\"}"));
  ASSERT_TRUE(irdef_encode_command(m, "nope", hex, sizeof hex, err, sizeof err) != 0);
  ASSERT_EQ(std::string(err).compare(0, 17, "unknown_command: "), 0);
  irdef_free(m);
}

TEST(c_api_small_buffer) {
  irdef_model* m = codecModel();
  ASSERT_TRUE(m != nullptr);
  char hex[256], err[256];
  ASSERT_EQ(irdef_encode_state(m, kCoolJson, hex, sizeof hex, err, sizeof err), 0);
  size_t len = std::strlen(hex);
  char small[8];
  ASSERT_TRUE(irdef_encode_state(m, kCoolJson, small, sizeof small, err, sizeof err) != 0);
  ASSERT_EQ(std::string(err).compare(0, 8, "buffer: "), 0);
  // The terminating NUL counts: len alone is not enough, len + 1 is.
  std::vector<char> exact(len);
  ASSERT_TRUE(irdef_encode_state(m, kCoolJson, exact.data(), exact.size(), err, sizeof err) != 0);
  ASSERT_EQ(std::string(err).compare(0, 8, "buffer: "), 0);
  std::vector<char> okbuf(len + 1);
  ASSERT_EQ(irdef_encode_state(m, kCoolJson, okbuf.data(), okbuf.size(), err, sizeof err), 0);
  ASSERT_EQ(std::string(okbuf.data()), std::string(hex));
  // Decoding into a tiny buffer.
  char tiny[4];
  ASSERT_TRUE(irdef_decode_frames(m, hex, tiny, sizeof tiny, err, sizeof err) != 0);
  ASSERT_EQ(std::string(err).compare(0, 8, "buffer: "), 0);
  irdef_free(m);
}

TEST(c_api_wave_roundtrip_timing) {
  irdef_model* m = codecModel();
  ASSERT_TRUE(m != nullptr);
  char hex[256], back[256], err[256];
  ASSERT_EQ(irdef_encode_state(m, kCoolJson, hex, sizeof hex, err, sizeof err), 0);
  std::vector<uint32_t> us(2000);
  size_t n = 0;
  ASSERT_EQ(irdef_encode_wave(m, hex, us.data(), us.size(), &n, err, sizeof err), 0);
  ASSERT_TRUE(n > 50);
  ASSERT_EQ(us[0], uint32_t(3000));  // timing "t" header mark
  ASSERT_EQ(irdef_decode_wave(m, us.data(), n, back, sizeof back, err, sizeof err), 0);
  ASSERT_EQ(std::string(back), std::string(hex));
  // Too small an output array.
  size_t n2 = 0;
  ASSERT_TRUE(irdef_encode_wave(m, hex, us.data(), 10, &n2, err, sizeof err) != 0);
  ASSERT_EQ(std::string(err).compare(0, 8, "buffer: "), 0);
  irdef_free(m);
}

TEST(c_api_wave_command_fallback) {
  irdef_model* m = codecModel();
  ASSERT_TRUE(m != nullptr);
  char hex[64], back[64], err[256];
  ASSERT_EQ(irdef_encode_command(m, "clean", hex, sizeof hex, err, sizeof err), 0);
  std::vector<uint32_t> us(1000);
  size_t n = 0;
  // One 5-byte frame does not fit the state's frames, so the command's frame is used.
  ASSERT_EQ(irdef_encode_wave(m, hex, us.data(), us.size(), &n, err, sizeof err), 0);
  ASSERT_EQ(irdef_decode_wave(m, us.data(), n, back, sizeof back, err, sizeof err), 0);
  ASSERT_EQ(std::string(back), std::string(hex));
  // A frame that fits neither is a length error.
  ASSERT_TRUE(irdef_encode_wave(m, "AABB", us.data(), us.size(), &n, err, sizeof err) != 0);
  ASSERT_EQ(std::string(err).compare(0, 8, "length: "), 0);
  irdef_free(m);
}

TEST(c_api_wave_library) {
  char err[256];
  irdef_model* m = irdef_load(kLibModel, err, sizeof err);
  if (!m) std::cerr << "load failed: " << err << "\n";
  ASSERT_TRUE(m != nullptr);
  Capture c;
  ASSERT_TRUE(loadCapture("01_power_on_1", c));
  // The captured wave decodes to the two frames (20 + 19 bytes) split by state.frames.
  char hex[256];
  ASSERT_EQ(irdef_decode_wave(m, c.us.data(), c.us.size(), hex, sizeof hex, err, sizeof err), 0);
  ASSERT_EQ(std::string(hex), c.frames_hex);
  // And back again.
  std::vector<uint32_t> us(2000);
  size_t n = 0;
  ASSERT_EQ(irdef_encode_wave(m, c.frames_hex.c_str(), us.data(), us.size(), &n, err, sizeof err), 0);
  char hex2[256];
  ASSERT_EQ(irdef_decode_wave(m, us.data(), n, hex2, sizeof hex2, err, sizeof err), 0);
  ASSERT_EQ(std::string(hex2), c.frames_hex);
  irdef_free(m);
}

TEST(c_api_apply_change) {
  irdef_model* m = codecModel();
  ASSERT_TRUE(m != nullptr);
  char out[512], err[256];
  ASSERT_EQ(irdef_apply_change(m, kCoolJson, R"({"temp":26,"mode":"heat"})", out, sizeof out, err, sizeof err), 0);
  ASSERT_EQ(std::string(out),
            std::string(R"({"power":true,"mode":"heat","temp":26,"on_timer":90,"fan":"auto","swing":true})"));
  // Errors from the rules layer carry their code.
  ASSERT_TRUE(irdef_apply_change(m, kCoolJson, R"({"temp":99})", out, sizeof out, err, sizeof err) != 0);
  ASSERT_EQ(std::string(err).compare(0, 14, "out_of_range: "), 0);
  irdef_free(m);
}

TEST(c_api_input_errors) {
  irdef_model* m = codecModel();
  ASSERT_TRUE(m != nullptr);
  char hex[256], err[256];
  ASSERT_TRUE(irdef_encode_state(m, "{not json", hex, sizeof hex, err, sizeof err) != 0);
  ASSERT_EQ(std::string(err).compare(0, 10, "bad_json: "), 0);
  ASSERT_TRUE(irdef_encode_state(m, R"({"temp":24.5})", hex, sizeof hex, err, sizeof err) != 0);
  ASSERT_EQ(std::string(err).compare(0, 10, "bad_type: "), 0);
  ASSERT_TRUE(irdef_encode_state(m, R"({"temp":3000000000})", hex, sizeof hex, err, sizeof err) != 0);
  ASSERT_EQ(std::string(err).compare(0, 10, "bad_type: "), 0);
  ASSERT_TRUE(irdef_encode_state(m, R"({"bogus":1})", hex, sizeof hex, err, sizeof err) != 0);
  ASSERT_EQ(std::string(err).compare(0, 15, "unknown_field: "), 0);
  ASSERT_TRUE(irdef_decode_frames(m, "ZZ", hex, sizeof hex, err, sizeof err) != 0);
  ASSERT_EQ(std::string(err).compare(0, 9, "bad_hex: "), 0);
  irdef_free(m);
}

TEST(c_api_load_failure) {
  char err[256];
  ASSERT_TRUE(irdef_load("{not json", err, sizeof err) == nullptr);
  ASSERT_TRUE(std::strlen(err) > 0);
  ASSERT_TRUE(irdef_load(R"({"schema":1})", err, sizeof err) == nullptr);
  ASSERT_TRUE(std::strchr(err, ':') != nullptr);
  irdef_free(nullptr);  // no-op
}

TEST(c_api_err_truncation) {
  irdef_model* m = codecModel();
  ASSERT_TRUE(m != nullptr);
  char hex[8];
  // errcap 5: four characters plus NUL.
  char err[8];
  std::memset(err, 'x', sizeof err);
  ASSERT_TRUE(irdef_encode_command(m, "nope", hex, sizeof hex, err, 5) != 0);
  ASSERT_EQ(std::string(err), std::string("unkn"));
  ASSERT_EQ(err[5], 'x');  // nothing written past errcap
  // errcap 1: just the NUL.
  std::memset(err, 'x', sizeof err);
  ASSERT_TRUE(irdef_encode_command(m, "nope", hex, sizeof hex, err, 1) != 0);
  ASSERT_EQ(err[0], '\0');
  ASSERT_EQ(err[1], 'x');
  // errcap 0: nothing written; a null err is fine too.
  std::memset(err, 'x', sizeof err);
  ASSERT_TRUE(irdef_encode_command(m, "nope", hex, sizeof hex, err, 0) != 0);
  ASSERT_EQ(err[0], 'x');
  ASSERT_TRUE(irdef_encode_command(m, "nope", hex, sizeof hex, nullptr, 0) != 0);
  irdef_free(m);
}
