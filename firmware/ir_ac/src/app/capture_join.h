// capturejoin: joins the receptions that belong to one remote-control press. No Arduino dependency (built on the PC too).
//
// An AC remote sends several frames (for example 3 frames 35 ms apart, or a signal followed by a second one
// 100 ms later). The receiver (irrx) ends one reception after 50 ms of silence, so one press arrives as several
// receptions. add() takes each reception; receptions that start within `joinGapMs` of the previous one's last mark are
// joined into one signal, with a space in between. A signal is "ready" when `joinGapMs` has passed since the last
// reception was done; take() hands it over.
//
// Times. `doneMs` of a reception is when it was finished: the end of its last mark + 50 ms (the idle time irrx waits).
// The start of a reception is estimated as doneMs - (sum of its intervals) / 1000 - 50, the end of the previous one's
// last mark as the previous doneMs - 50. The space put between two receptions is the difference of those two
// (in us), and never less than 50000 us (the receiver saw 50 ms of silence, so the real space is at least that).
// A difference over `joinGapMs` means a new signal instead of a join.
#pragma once
#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace capturejoin {

constexpr uint32_t MIN_SPACE_US = 50000;  // the idle time irrx waits before it ends a reception
constexpr uint32_t IDLE_MS = 50;

class CaptureJoin {
 public:
  explicit CaptureJoin(uint32_t joinGapMs = 300, size_t maxIntervals = 4096) : gapMs_(joinGapMs), max_(maxIntervals) {}

  // One finished reception: `n` intervals in us from a mark (mark, space, mark, ...). n == 0 is ignored.
  // `cut` = the receiver had to cut this reception (its buffer was full): the signal it joins gets `truncated`.
  void add(const uint32_t* us, size_t n, uint32_t doneMs, bool cut = false);
  // true when a signal can be taken: one finished before the latest add(), or the latest one if `nowMs` is at least
  // `joinGapMs` after its doneMs. (wrap-safe: unsigned 32-bit ms)
  bool ready(uint32_t nowMs) const;
  // Moves the oldest signal (finished, or still being collected: check ready() first) to `out` (replacing its content) and returns its number of intervals (0 if there is
  // none). `truncated` is true if the signal was cut at `maxIntervals`.
  size_t take(std::vector<uint32_t>& out, bool& truncated);
  // Drops everything.
  void clear();
  bool pending() const { return !done_.empty() || !cur_.us.empty(); }

 private:
  struct Signal {
    std::vector<uint32_t> us;
    bool truncated = false;
  };
  void append(Signal& s, const uint32_t* us, size_t n) const;
  uint32_t gapMs_;
  size_t max_;
  std::deque<Signal> done_;  // finished signals (a later reception started a new one)
  Signal cur_;               // the one being collected
  uint32_t lastDoneMs_ = 0;  // doneMs of the latest reception in cur_
};

}  // namespace capturejoin
