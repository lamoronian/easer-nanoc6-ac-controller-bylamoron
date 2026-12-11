// modelupload: receives a model definition in chunks and checks it. No Arduino dependency (built on the PC too).
//
// begin(size, crc32) -> add(offset, data, n) ... -> finish(json, err).
// Chunks must arrive in order (offset == bytes received so far). Anything that goes wrong is remembered: later
// add() calls are refused and finish() returns false with the first error. On failure `json` is never touched,
// so the caller's current definition stays as it is.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

#include "irdef/model.h"

namespace modelupload {

constexpr size_t MAX_SIZE = 32768;  // bytes of definition text

class Upload {
 public:
  // Starts (or restarts) an upload. false if size is 0 or over MAX_SIZE.
  bool begin(size_t size, uint32_t crc32);
  // Appends a chunk at `offset`. false if there is no upload, offset != bytes received, or it would pass `size`.
  bool add(size_t offset, const char* data, size_t n);
  // Checks the size, the CRC32 (IEEE, as zlib) and the content (irdef::loadModel, acstate::checkModel). On true
  // `json` is the definition text. Error codes: no_upload, too_big, out_of_order, incomplete, crc_mismatch,
  // plus the loader's and checkModel's codes (unsupported, missing_field, ...).
  bool finish(std::string& json, irdef::Error& err);
  // The first error since begin(), empty code if none.
  const irdef::Error& error() const { return err_; }
  size_t received() const { return buf_.size(); }
  // Drops the received bytes and the upload itself (add / finish then say no_upload) and gives the memory back.
  // Call after a failure and after a successful commit: the buffer can be up to 32 KB.
  void reset();
  size_t capacity() const { return buf_.capacity(); }

 private:
  void fail(const char* code, const char* message);
  bool active_ = false;
  size_t size_ = 0;
  uint32_t crc_ = 0;
  std::string buf_;
  irdef::Error err_;
};

// CRC32 (IEEE 802.3, reflected, init and final xor 0xFFFFFFFF), the same as zlib's crc32.
uint32_t crc32(const char* data, size_t n);

}  // namespace modelupload
