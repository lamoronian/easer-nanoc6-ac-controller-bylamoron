// modelupload: receiving a model definition in chunks (ARC469A19 from build/arc469a19.json, plus small inline models)
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

#include "app/model_upload.h"
#include "minitest.h"

namespace {

using irdef::Error;

std::string arcJson() {
  std::ifstream f("build/arc469a19.json", std::ios::binary);
  std::stringstream ss;
  ss << f.rdbuf();
  if (ss.str().empty()) {
    std::cerr << "cannot read build/arc469a19.json\n";
    std::abort();
  }
  return ss.str();
}

// Same value the PC side computes (zlib crc32: IEEE, reflected, init/xorout 0xFFFFFFFF).
uint32_t crc32of(const std::string& s) {
  uint32_t crc = 0xFFFFFFFFu;
  for (unsigned char c : s) {
    crc ^= c;
    for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}

// Feeds `json` in n-byte chunks. Returns false as soon as begin/add refuses.
bool feed(modelupload::Upload& up, const std::string& json, uint32_t crc, size_t n = 768) {
  if (!up.begin(json.size(), crc)) return false;
  for (size_t off = 0; off < json.size(); off += n) {
    const size_t len = std::min(n, json.size() - off);
    if (!up.add(off, json.data() + off, len)) return false;
  }
  return true;
}

const char kNotAModel[] = R"({ "schema": 1, "model": "broken" })";

// loadModel is fine with it, checkModel refuses (library protocol).
const char kLibrary[] = R"({
  "schema": 1, "model": "lib",
  "frames": { "A": { "length": 6 } },
  "state": { "frames": ["A"], "protocol": { "library": "DAIKIN312" } },
  "fields": {
    "power": { "type": "bool", "frame": "A", "bit": 8 },
    "mode":  { "type": "enum", "frame": "A", "bit": 12, "width": 4, "values": { "auto": 0, "cool": 3 } },
    "temp":  { "type": "int", "frame": "A", "bit": 16, "width": 8, "min": 18, "max": 30 },
    "fan":   { "type": "enum", "frame": "A", "bit": 24, "width": 4, "values": { "auto": 10, "low": 3 } }
  }
})";

}  // namespace

TEST(upload_ok) {
  const std::string json = arcJson();
  ASSERT_TRUE(json.size() > 768);  // several chunks
  modelupload::Upload up;
  ASSERT_TRUE(feed(up, json, crc32of(json)));
  std::string out = "previous";
  Error e;
  ASSERT_TRUE(up.finish(out, e));
  ASSERT_EQ(out, json);
}

TEST(upload_bad_crc) {
  const std::string json = arcJson();
  modelupload::Upload up;
  ASSERT_TRUE(feed(up, json, crc32of(json) ^ 1u));
  std::string out = "previous";
  Error e;
  ASSERT_TRUE(!up.finish(out, e));
  ASSERT_EQ(e.code, std::string("crc_mismatch"));
  ASSERT_EQ(out, std::string("previous"));  // the caller's current definition is untouched
}

TEST(upload_out_of_order) {
  const std::string json = arcJson();
  modelupload::Upload up;
  ASSERT_TRUE(up.begin(json.size(), crc32of(json)));
  ASSERT_TRUE(up.add(0, json.data(), 768));
  ASSERT_TRUE(!up.add(1000, json.data() + 1000, 768));  // a gap
  ASSERT_TRUE(!up.add(768, json.data() + 768, 768));    // refused for good once it went wrong
  std::string out = "previous";
  Error e;
  ASSERT_TRUE(!up.finish(out, e));
  ASSERT_EQ(out, std::string("previous"));
  // Repeating a chunk and overrunning the announced size are out of order too.
  modelupload::Upload up2;
  ASSERT_TRUE(up2.begin(json.size(), crc32of(json)));
  ASSERT_TRUE(up2.add(0, json.data(), 768));
  ASSERT_TRUE(!up2.add(0, json.data(), 768));
  modelupload::Upload up3;
  ASSERT_TRUE(up3.begin(10, 0));
  ASSERT_TRUE(!up3.add(0, json.data(), 11));
  // Too few bytes at finish.
  modelupload::Upload up4;
  ASSERT_TRUE(up4.begin(json.size(), crc32of(json)));
  ASSERT_TRUE(up4.add(0, json.data(), 768));
  ASSERT_TRUE(!up4.finish(out, e));
  ASSERT_EQ(e.code, std::string("incomplete"));
  // A chunk before begin.
  modelupload::Upload up5;
  ASSERT_TRUE(!up5.add(0, json.data(), 10));
  ASSERT_TRUE(!up5.finish(out, e));
  ASSERT_EQ(out, std::string("previous"));
}

TEST(upload_too_big) {
  modelupload::Upload up;
  ASSERT_TRUE(up.begin(32768, 0));  // the limit itself is fine
  ASSERT_TRUE(!up.begin(32769, 0));
  ASSERT_TRUE(!up.begin(0, 0));
  ASSERT_TRUE(!up.begin(32769, 0));
  const std::string big(32769, ' ');
  ASSERT_TRUE(!feed(up, big, crc32of(big)));
  std::string out = "previous";
  Error e;
  ASSERT_TRUE(!up.finish(out, e));
  ASSERT_EQ(e.code, std::string("too_big"));
  ASSERT_EQ(out, std::string("previous"));
}

TEST(upload_invalid_model) {
  const std::string json = kNotAModel;
  modelupload::Upload up;
  ASSERT_TRUE(feed(up, json, crc32of(json)));  // the CRC is right; the content is not a model
  std::string out = "previous";
  Error e;
  ASSERT_TRUE(!up.finish(out, e));
  ASSERT_TRUE(!e.code.empty());
  ASSERT_EQ(out, std::string("previous"));
  // Not even JSON.
  const std::string junk = "this is not json";
  modelupload::Upload up2;
  ASSERT_TRUE(feed(up2, junk, crc32of(junk)));
  ASSERT_TRUE(!up2.finish(out, e));
  ASSERT_EQ(out, std::string("previous"));
}

TEST(upload_library_model) {
  const std::string json = kLibrary;
  modelupload::Upload up;
  ASSERT_TRUE(feed(up, json, crc32of(json)));
  std::string out = "previous";
  Error e;
  ASSERT_TRUE(!up.finish(out, e));
  ASSERT_EQ(e.code, std::string("unsupported"));
  ASSERT_EQ(out, std::string("previous"));
}

TEST(upload_restart_and_after_finish) {
  const std::string json = arcJson();
  const uint32_t crc = crc32of(json);
  std::string out = "previous";
  Error e;

  // begin() in the middle of an upload throws the old bytes and error away and starts clean.
  modelupload::Upload up;
  ASSERT_TRUE(up.begin(json.size(), crc));
  ASSERT_TRUE(up.add(0, json.data(), 768));
  ASSERT_TRUE(!up.add(5000, json.data(), 10));  // go wrong first (out of order)
  ASSERT_TRUE(feed(up, json, crc));             // restart: the old error and bytes are gone
  ASSERT_EQ(up.received(), json.size());
  ASSERT_TRUE(up.finish(out, e));
  ASSERT_EQ(out, json);

  // A chunk after a successful finish is refused (offset is past the announced size) and does not change the result.
  ASSERT_TRUE(!up.add(json.size(), "x", 1));
  ASSERT_EQ(up.received(), json.size());
  // A second finish is consistent with the first call only if nothing was broken by the stray chunk... it is not:
  // the stray chunk is a recorded error, so finish now refuses and leaves `out` alone.
  out = "previous";
  ASSERT_TRUE(!up.finish(out, e));
  ASSERT_EQ(out, std::string("previous"));

  // Without a stray chunk, finishing twice gives the same answer both times.
  modelupload::Upload up2;
  ASSERT_TRUE(feed(up2, json, crc));
  std::string a, b;
  ASSERT_TRUE(up2.finish(a, e));
  ASSERT_TRUE(up2.finish(b, e));
  ASSERT_EQ(a, b);
  // And begin() after a finished upload starts a new one.
  ASSERT_TRUE(up2.begin(10, 0));
  ASSERT_EQ(up2.received(), (size_t)0);
}

TEST(upload_reset_frees_the_buffer) {
  const std::string json = arcJson();
  modelupload::Upload up;
  ASSERT_TRUE(feed(up, json, crc32of(json) ^ 1u));  // wrong CRC
  std::string out;
  Error e;
  ASSERT_TRUE(!up.finish(out, e));
  ASSERT_TRUE(up.capacity() > 1000);
  up.reset();
  ASSERT_EQ(up.received(), size_t(0));
  ASSERT_TRUE(up.capacity() < 32);  // only the small-string buffer is left, not the 20 KB of the definition
  // Nothing is left to continue: add / finish say there is no upload.
  ASSERT_TRUE(!up.add(0, "x", 1));
  ASSERT_EQ(up.error().code, std::string("no_upload"));
  // A fresh upload works after a reset.
  ASSERT_TRUE(feed(up, json, crc32of(json)));
  ASSERT_TRUE(up.finish(out, e));
  ASSERT_EQ(out, json);
}
