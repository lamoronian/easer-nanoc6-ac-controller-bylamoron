// Host-only: IRremoteESP8266 behind irdef::LibProto. All library-dependent code lives here.
#include <algorithm>
#include <memory>
#include "IRrecv.h"
#include "IRremoteESP8266.h"
#include "IRsend.h"
#include "IRsend_test.h"
#include "IRutils.h"
#include "irdef/libproto.h"

namespace irdef {
namespace {

// Gap appended after the last mark so the library's decoders see the message end.
constexpr uint32_t kTrailingGapUs = 100000;

class HostLibProto : public LibProto {
 public:
  bool encode(const std::string& proto, const std::vector<uint8_t>& bytes, std::vector<uint32_t>& us) override {
    decode_type_t type = strToDecodeType(proto.c_str());
    if (type == UNKNOWN || bytes.empty() || bytes.size() > 0xFFFF) return false;
    // IRsendTest is large (several buffers); keep it off the stack and reuse it.
    if (!send_) send_.reset(new IRsendTest(0));
    send_->reset();
    if (!send_->send(type, bytes.data(), static_cast<uint16_t>(bytes.size()))) return false;
    size_t count = static_cast<size_t>(send_->last) + 1;
    if (send_->output[0] == 0) return false;  // nothing was produced
    us.assign(send_->output, send_->output + count);
    if (us.size() % 2 == 0) us.pop_back();  // drop the trailing frame gap: waves end with a mark
    send_->reset();
    return true;
  }

  bool decode(const std::string& proto, const uint32_t* us, size_t n, std::vector<uint8_t>& bytes) override {
    decode_type_t type = strToDecodeType(proto.c_str());
    if (type == UNKNOWN || n == 0 || n + 2 > kRawCap) return false;
    // rawbuf[0] is the (unused) pre-capture gap; entries are in kRawTick-microsecond ticks.
    size_t len = 0;
    for (size_t i = 0; i < n; i++) raw_[++len] = ticks(us[i]);
    if (n % 2 == 1) raw_[++len] = ticks(kTrailingGapUs);  // ended on a mark: add the final gap
    if (!recv_) recv_.reset(new IRrecv(0));
    decode_results results;
    results.rawbuf = raw_;
    results.rawlen = static_cast<uint16_t>(len + 1);
    results.overflow = false;
    results.decode_type = UNKNOWN;
    if (!recv_->decode(&results) || results.decode_type != type) return false;
    size_t nbytes = results.bits / 8;
    if (results.bits % 8 != 0 || nbytes == 0 || nbytes > kStateSizeMax) return false;
    bytes.assign(results.state, results.state + nbytes);
    return true;
  }

 private:
  static constexpr size_t kRawCap = 10000;
  static uint16_t ticks(uint32_t us) {
    uint32_t t = us / kRawTick;
    return static_cast<uint16_t>(std::min<uint32_t>(t, 0xFFFF));
  }
  std::unique_ptr<IRsendTest> send_;
  std::unique_ptr<IRrecv> recv_;
  uint16_t raw_[kRawCap] = {0};
};

}  // namespace

LibProto& hostLibProto() {
  static HostLibProto p;
  return p;
}

}  // namespace irdef
