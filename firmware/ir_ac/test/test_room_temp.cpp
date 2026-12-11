// roomtemp: room temperature entry point (source, submit, staleness back to fixed, listener)
#include <cstdint>
#include <cstring>

#include "app/room_temp.h"
#include "minitest.h"

namespace {

int g_calls = 0;
roomtemp::Reading g_last = {0, roomtemp::Source::Fixed, 0};

void onChange(const roomtemp::Reading& r) {
  g_calls++;
  g_last = r;
}

void fresh() {
  roomtemp::reset();
  g_calls = 0;
  roomtemp::setListener(onChange);
}

}  // namespace

TEST(default_is_fixed_25) {
  fresh();
  ASSERT_TRUE(roomtemp::centiC() == 2500);
  ASSERT_TRUE(roomtemp::current().src == roomtemp::Source::Fixed);
  ASSERT_TRUE(std::strcmp(roomtemp::sourceName(roomtemp::Source::Fixed), "fixed") == 0);
  ASSERT_TRUE(std::strcmp(roomtemp::sourceName(roomtemp::Source::Manual), "manual") == 0);
  ASSERT_TRUE(std::strcmp(roomtemp::sourceName(roomtemp::Source::MatterBinding), "matter_binding") == 0);
  ASSERT_TRUE(std::strcmp(roomtemp::sourceName(roomtemp::Source::Grove), "grove") == 0);
}

TEST(submit_sets_value_and_notifies_once) {
  fresh();
  ASSERT_TRUE(roomtemp::submit(roomtemp::Source::MatterBinding, 2440, 1000));
  ASSERT_TRUE(roomtemp::centiC() == 2440);
  ASSERT_TRUE(roomtemp::current().src == roomtemp::Source::MatterBinding);
  ASSERT_TRUE(g_calls == 1);
  ASSERT_TRUE(g_last.centiC == 2440);
  ASSERT_TRUE(roomtemp::submit(roomtemp::Source::MatterBinding, 2440, 2000));
  ASSERT_TRUE(g_calls == 1);
}

TEST(submit_rejects_out_of_range) {
  fresh();
  ASSERT_TRUE(!roomtemp::submit(roomtemp::Source::Manual, 6001, 0));
  ASSERT_TRUE(!roomtemp::submit(roomtemp::Source::Manual, -2001, 0));
  ASSERT_TRUE(roomtemp::centiC() == 2500);
  ASSERT_TRUE(g_calls == 0);
  ASSERT_TRUE(roomtemp::submit(roomtemp::Source::Manual, 6000, 0));
  ASSERT_TRUE(roomtemp::submit(roomtemp::Source::Manual, -2000, 0));
}

TEST(stale_after_one_hour) {
  fresh();
  ASSERT_TRUE(roomtemp::submit(roomtemp::Source::MatterBinding, 2440, 1000));
  g_calls = 0;
  roomtemp::poll(1000 + 3600000u);
  ASSERT_TRUE(roomtemp::centiC() == 2440);
  ASSERT_TRUE(g_calls == 0);
  roomtemp::poll(1000 + 3600001u);
  ASSERT_TRUE(roomtemp::centiC() == 2500);
  ASSERT_TRUE(roomtemp::current().src == roomtemp::Source::Fixed);
  ASSERT_TRUE(g_calls == 1);
}

TEST(stale_across_wrap) {
  fresh();
  ASSERT_TRUE(roomtemp::submit(roomtemp::Source::MatterBinding, 2440, 0xFFFFF000u));
  roomtemp::poll(0x00001000u);
  ASSERT_TRUE(roomtemp::centiC() == 2440);
}

TEST(reset_returns_to_fixed) {
  fresh();
  ASSERT_TRUE(roomtemp::submit(roomtemp::Source::Grove, 2100, 5));
  ASSERT_TRUE(roomtemp::centiC() == 2100);
  roomtemp::reset();
  ASSERT_TRUE(roomtemp::centiC() == 2500);
  ASSERT_TRUE(roomtemp::current().src == roomtemp::Source::Fixed);
}
