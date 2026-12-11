// modelupload: see model_upload.h
#include "model_upload.h"

#include "ac_state.h"

namespace modelupload {

uint32_t crc32(const char* data, size_t n) {
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < n; ++i) {
    crc ^= (unsigned char)data[i];
    for (int b = 0; b < 8; ++b) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}

void Upload::fail(const char* code, const char* message) {
  if (!err_.code.empty()) return;  // keep the first error
  err_.code = code;
  err_.message = message;
}

void Upload::reset() {
  active_ = false;
  size_ = 0;
  crc_ = 0;
  std::string().swap(buf_);
  err_ = irdef::Error();
}

bool Upload::begin(size_t size, uint32_t crc32) {
  active_ = true;
  size_ = size;
  crc_ = crc32;
  buf_.clear();
  err_ = irdef::Error();
  if (size == 0 || size > MAX_SIZE) {
    fail("too_big", size == 0 ? "size must be at least 1 byte" : "definition is larger than 32768 bytes");
    return false;
  }
  buf_.reserve(size);
  return true;
}

bool Upload::add(size_t offset, const char* data, size_t n) {
  if (!active_) {
    fail("no_upload", "model.begin was not called");
    return false;
  }
  if (!err_.code.empty()) return false;
  if (offset != buf_.size()) {
    fail("out_of_order", "chunk offset is not the number of bytes received so far");
    return false;
  }
  if (n > size_ - buf_.size()) {
    fail("out_of_order", "chunk passes the announced size");
    return false;
  }
  buf_.append(data, n);
  return true;
}

bool Upload::finish(std::string& json, irdef::Error& err) {
  if (!active_) {
    fail("no_upload", "model.begin was not called");
  } else if (err_.code.empty()) {
    if (buf_.size() != size_) {
      fail("incomplete", "fewer bytes were received than announced");
    } else if (crc32(buf_.data(), buf_.size()) != crc_) {
      fail("crc_mismatch", "CRC32 of the received bytes differs from the announced one");
    } else {
      irdef::Model m;
      irdef::Error e;
      if (!irdef::loadModel(buf_.c_str(), m, e) || !acstate::checkModel(m, e)) {
        err_ = e;
      }
    }
  }
  if (!err_.code.empty()) {
    err = err_;
    return false;
  }
  json = buf_;
  return true;
}

}  // namespace modelupload
