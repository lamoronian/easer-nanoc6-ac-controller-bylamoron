// modelstore: keeps the model definition (JSON text) in LittleFS on the `spiffs` partition (huge_app: 0x310000, 896 KB).
//   /model.json       the definition
//   /model.json.tmp   written first, then renamed over /model.json (a power cut leaves the old file)
#pragma once
#include <string>

namespace modelstore {

// Mounts LittleFS, formatting the partition if it cannot be mounted (a fresh device). Logs a failure.
bool begin();
// false if there is no definition (or it cannot be read).
bool load(std::string& json);
// Writes /model.json.tmp, then renames it to /model.json. false (the old file kept) on any failure.
bool save(const std::string& json);
// Deletes /model.json (and a stale /model.json.tmp). true if no definition is left.
bool erase();

}  // namespace modelstore
