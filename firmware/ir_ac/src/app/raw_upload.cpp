// rawupload: see raw_upload.h
#include "raw_upload.h"

namespace rawupload {

void RawUpload::reset() {
  active_ = false;
  count_ = 0;
  carrier_ = 0;
  std::vector<uint32_t>().swap(data_);
}

bool RawUpload::begin(size_t count, uint32_t carrierHz, std::string& err) {
  reset();
  if (count == 0 || count > MAX_COUNT) {
    err = "bad_count";
    return false;
  }
  if (carrierHz < CARRIER_MIN_HZ || carrierHz > CARRIER_MAX_HZ) {
    err = "bad_carrier";
    return false;
  }
  active_ = true;
  count_ = count;
  carrier_ = carrierHz;
  data_.reserve(count);
  return true;
}

bool RawUpload::chunk(size_t offset, const std::vector<uint32_t>& us, std::string& err) {
  if (!active_) {
    err = "no_upload";
    return false;
  }
  if (offset != data_.size()) {
    err = "bad_offset";
    return false;
  }
  if (us.size() > count_ - data_.size()) {
    err = "overflow";
    return false;
  }
  data_.insert(data_.end(), us.begin(), us.end());
  return true;
}

}  // namespace rawupload
