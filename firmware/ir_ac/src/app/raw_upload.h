// rawupload: receives a raw IR signal (mark/space intervals in us) in chunks. No Arduino dependency (built on the PC too).
//
// begin(count, carrierHz) -> chunk(offset, us) ... -> complete(). Chunks must arrive in order (offset == intervals
// received so far). A failed chunk() leaves what was received as it is; the error code (only the code) goes to `err`:
//   bad_count    count is 0 or over MAX_COUNT (begin; the previous upload is dropped)
//   bad_carrier  carrier is outside 30000..60000 Hz (begin; the previous upload is dropped)
//   no_upload    chunk() without a successful begin()
//   bad_offset   offset is not the number of intervals received so far
//   overflow     the chunk goes past `count`
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace rawupload {

constexpr size_t MAX_COUNT = 1024;
constexpr uint32_t CARRIER_MIN_HZ = 30000;
constexpr uint32_t CARRIER_MAX_HZ = 60000;

class RawUpload {
 public:
  // Starts (or restarts) an upload. On false the previous upload is dropped too.
  bool begin(size_t count, uint32_t carrierHz, std::string& err);
  bool chunk(size_t offset, const std::vector<uint32_t>& us, std::string& err);
  bool active() const { return active_; }
  // All `count` intervals have arrived.
  bool complete() const { return active_ && data_.size() == count_; }
  const std::vector<uint32_t>& data() const { return data_; }
  uint32_t carrier() const { return carrier_; }
  // Forgets the upload and gives the memory back.
  void reset();

 private:
  bool active_ = false;
  size_t count_ = 0;
  uint32_t carrier_ = 0;
  std::vector<uint32_t> data_;
};

}  // namespace rawupload
