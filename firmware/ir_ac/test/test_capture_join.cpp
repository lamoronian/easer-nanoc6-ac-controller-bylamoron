// capturejoin: joining the receptions of one remote press (an AC remote sends several frames 35 ms .. 100 ms apart)
#include <cstdint>
#include <vector>

#include "app/capture_join.h"
#include "minitest.h"

namespace {

// One reception: 5 intervals (mark, space, mark, space, mark: it ends with a mark), 5000 us in total.
const uint32_t kRx[] = {1000, 1000, 1000, 1000, 1000};
constexpr size_t kRxN = sizeof(kRx) / sizeof(kRx[0]);
constexpr uint32_t kRxMs = 5;  // sum of kRx in ms

}  // namespace

TEST(joins_receptions_within_gap) {
  capturejoin::CaptureJoin j;  // 300 ms, 4096
  // First reception ends (last mark end + 50 ms idle) at 1000 ms.
  j.add(kRx, kRxN, 1000);
  // Second one starts 100 ms after the first one's last mark: done = (1000 - 50) + 100 + kRxMs + 50.
  j.add(kRx, kRxN, 1000 - 50 + 100 + kRxMs + 50);
  ASSERT_TRUE(!j.ready(1100));
  ASSERT_TRUE(j.ready(1000 + 100 + kRxMs + 300));
  std::vector<uint32_t> out;
  bool truncated = true;
  ASSERT_EQ(j.take(out, truncated), 2 * kRxN + 1);
  ASSERT_TRUE(!truncated);
  ASSERT_EQ(out.size(), 2 * kRxN + 1);
  // The inserted space is about 100 ms (never under 50000) and sits at an odd index (a space).
  const uint32_t sp = out[kRxN];
  ASSERT_TRUE(sp >= 50000);
  ASSERT_TRUE(sp >= 99000 && sp <= 101000);
  for (size_t i = 0; i < kRxN; i++) {
    ASSERT_EQ(out[i], kRx[i]);
    ASSERT_EQ(out[kRxN + 1 + i], kRx[i]);
  }
  // Empty after take.
  ASSERT_TRUE(!j.ready(100000));
  ASSERT_EQ(j.take(out, truncated), 0u);
}

TEST(space_is_at_least_50ms_even_when_estimate_is_smaller) {
  capturejoin::CaptureJoin j;
  j.add(kRx, kRxN, 1000);
  j.add(kRx, kRxN, 1000 + 10);  // overlapping estimate
  std::vector<uint32_t> out;
  bool t = false;
  ASSERT_EQ(j.take(out, t), 2 * kRxN + 1);
  ASSERT_EQ(out[kRxN], 50000u);
}

TEST(separate_when_gap_exceeds) {
  capturejoin::CaptureJoin j;
  j.add(kRx, kRxN, 1000);
  ASSERT_TRUE(!j.ready(1299));
  ASSERT_TRUE(j.ready(1300));  // 300 ms after the last reception
  std::vector<uint32_t> out;
  bool t = false;
  ASSERT_EQ(j.take(out, t), kRxN);
  ASSERT_TRUE(!j.ready(5000));
  // A reception 400 ms later is a new signal, also when add() is called before take().
  j.add(kRx, kRxN, 2000);
  j.add(kRx, kRxN, 2000 - 50 + 400 + kRxMs + 50);
  ASSERT_TRUE(j.ready(2000 + 1));  // the first one is finished already
  ASSERT_EQ(j.take(out, t), kRxN);
  ASSERT_TRUE(!j.ready(2000 + 1));
  ASSERT_TRUE(j.ready(2000 + 400 + kRxMs + 300));
  ASSERT_EQ(j.take(out, t), kRxN);
}

TEST(truncates_over_max) {
  capturejoin::CaptureJoin j(300, 10);
  const uint32_t us[] = {1000, 1000, 1000, 1000, 1000, 1000, 1000, 1000, 1000, 1000, 1000, 1000};
  j.add(us, 12, 1000);
  std::vector<uint32_t> out;
  bool truncated = false;
  ASSERT_EQ(j.take(out, truncated), 10u);
  ASSERT_EQ(out.size(), 10u);
  ASSERT_TRUE(truncated);
}

TEST(truncates_when_second_reception_overflows) {
  capturejoin::CaptureJoin j(300, 8);
  j.add(kRx, kRxN, 1000);
  j.add(kRx, kRxN, 1000 + 100 + kRxMs);
  std::vector<uint32_t> out;
  bool truncated = false;
  ASSERT_EQ(j.take(out, truncated), 8u);
  ASSERT_TRUE(truncated);
}

TEST(not_ready_before_gap) {
  capturejoin::CaptureJoin j;
  ASSERT_TRUE(!j.ready(0));  // nothing pending
  j.add(kRx, kRxN, 1000);
  ASSERT_TRUE(!j.ready(1000));
  ASSERT_TRUE(!j.ready(1100));
  ASSERT_TRUE(!j.ready(1299));
  ASSERT_TRUE(j.ready(1300));
}

TEST(ignores_empty_reception) {
  capturejoin::CaptureJoin j;
  j.add(kRx, 0, 1000);
  ASSERT_TRUE(!j.ready(100000));
}

TEST(a_reception_ending_with_a_space_gets_a_longer_space) {
  capturejoin::CaptureJoin j;
  const uint32_t endsWithSpace[] = {1000, 2000};  // mark, space
  j.add(endsWithSpace, 2, 1000);
  j.add(kRx, kRxN, 1000 - 50 + 100 + kRxMs + 50);  // 100 ms after the last mark
  std::vector<uint32_t> out;
  bool t = false;
  ASSERT_EQ(j.take(out, t), 2 + kRxN);
  ASSERT_EQ(out[0], 1000u);
  ASSERT_TRUE(out[1] >= 2000 + 99000 && out[1] <= 2000 + 101000);  // the old space plus the gap; still alternating
  ASSERT_EQ(out[2], 1000u);
}

TEST(cut_reception_marks_signal_truncated) {
  capturejoin::CaptureJoin j;
  j.add(kRx, kRxN, 1000, /*cut=*/true);  // the receiver's buffer was full
  std::vector<uint32_t> out;
  bool t = false;
  ASSERT_EQ(j.take(out, t), kRxN);
  ASSERT_TRUE(t);
  // The flag belongs to the signal that holds the cut reception, not to the next one.
  j.add(kRx, kRxN, 5000, true);
  j.add(kRx, kRxN, 5000 - 50 + 400 + kRxMs + 50);  // 400 ms later: a new signal
  ASSERT_EQ(j.take(out, t), kRxN);
  ASSERT_TRUE(t);
  ASSERT_EQ(j.take(out, t), kRxN);
  ASSERT_TRUE(!t);
  // A joined signal is truncated if any of its receptions was cut.
  j.add(kRx, kRxN, 9000);
  j.add(kRx, kRxN, 9000 - 50 + 100 + kRxMs + 50, true);
  ASSERT_EQ(j.take(out, t), 2 * kRxN + 1);
  ASSERT_TRUE(t);
}
