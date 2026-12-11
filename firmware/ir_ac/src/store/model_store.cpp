// modelstore: see model_store.h
#include "model_store.h"

#include <Arduino.h>
#include <LittleFS.h>

namespace modelstore {

namespace {
constexpr const char* PATH = "/model.json";
constexpr const char* TMP = "/model.json.tmp";
bool g_mounted = false;
}  // namespace

bool begin() {
  // true: format the partition when mounting fails. The label is the partition's name in huge_app.csv.
  g_mounted = LittleFS.begin(true, "/littlefs", 5, "spiffs");
  if (!g_mounted) Serial.println("[STORE] LittleFS mount failed (even after format)");
  return g_mounted;
}

bool load(std::string& json) {
  if (!g_mounted || !LittleFS.exists(PATH)) return false;
  File f = LittleFS.open(PATH, "r");
  if (!f) return false;
  std::string s;
  s.reserve(f.size());
  uint8_t buf[256];
  while (true) {
    const size_t n = f.read(buf, sizeof(buf));
    if (n == 0) break;
    s.append((const char*)buf, n);
  }
  f.close();
  if (s.empty()) return false;
  json = s;
  return true;
}

bool save(const std::string& json) {
  if (!g_mounted) return false;
  File f = LittleFS.open(TMP, "w");
  if (!f) {
    Serial.println("[STORE] cannot open the temporary file");
    return false;
  }
  const size_t n = f.write((const uint8_t*)json.data(), json.size());
  f.close();
  if (n != json.size()) {
    Serial.println("[STORE] short write");
    LittleFS.remove(TMP);
    return false;
  }
  // littlefs replaces an existing target atomically, so a power cut leaves either the old or the new file.
  if (!LittleFS.rename(TMP, PATH)) {
    Serial.println("[STORE] rename failed");
    LittleFS.remove(TMP);
    return false;
  }
  return true;
}

bool erase() {
  if (!g_mounted) return false;
  if (LittleFS.exists(TMP)) LittleFS.remove(TMP);
  if (LittleFS.exists(PATH) && !LittleFS.remove(PATH)) return false;
  return true;
}

}  // namespace modelstore
