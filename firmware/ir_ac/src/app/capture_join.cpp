// capturejoin: see capture_join.h
#include "capture_join.h"

#include <utility>

namespace capturejoin {

void CaptureJoin::append(Signal& s, const uint32_t* us, size_t n) const {
  for (size_t i = 0; i < n; ++i) {
    if (s.us.size() >= max_) {
      s.truncated = true;
      return;
    }
    s.us.push_back(us[i]);
  }
}

void CaptureJoin::add(const uint32_t* us, size_t n, uint32_t doneMs, bool cut) {
  if (!us || n == 0) return;
  uint64_t sumUs = 0;
  for (size_t i = 0; i < n; ++i) sumUs += us[i];
  if (!cur_.us.empty()) {
    // start of this reception - end of the previous last mark
    //   = (doneMs - sum/1000 - 50) - (lastDoneMs_ - 50) = (doneMs - lastDoneMs_) - sum/1000
    // The clock difference is taken in 32 bits so that a wrap of millis() does not matter.
    const int64_t gapUs = (int64_t)(int32_t)(doneMs - lastDoneMs_) * 1000 - (int64_t)sumUs;
    if (gapUs > (int64_t)gapMs_ * 1000) {
      done_.push_back(std::move(cur_));
      cur_ = Signal();
    } else {
      const uint32_t spaceUs = gapUs < (int64_t)MIN_SPACE_US ? MIN_SPACE_US : (uint32_t)gapUs;
      if (cur_.us.size() % 2 == 1) {
        append(cur_, &spaceUs, 1);  // the previous reception ended with a mark: the space goes after it
      } else if (!cur_.us.empty()) {
        cur_.us.back() += spaceUs;  // it ended with a space: make that space longer
      }
    }
  }
  append(cur_, us, n);
  if (cut) cur_.truncated = true;
  lastDoneMs_ = doneMs;
}

bool CaptureJoin::ready(uint32_t nowMs) const {
  if (!done_.empty()) return true;
  if (cur_.us.empty()) return false;
  return (int32_t)(nowMs - lastDoneMs_) >= (int32_t)gapMs_;
}

size_t CaptureJoin::take(std::vector<uint32_t>& out, bool& truncated) {
  Signal* s = nullptr;
  if (!done_.empty()) {
    s = &done_.front();
  } else if (!cur_.us.empty()) {
    s = &cur_;
  }
  if (!s) {
    out.clear();
    truncated = false;
    return 0;
  }
  out = std::move(s->us);
  truncated = s->truncated;
  if (s == &cur_) cur_ = Signal();
  else done_.pop_front();
  return out.size();
}

void CaptureJoin::clear() {
  done_.clear();
  cur_ = Signal();
}

}  // namespace capturejoin
