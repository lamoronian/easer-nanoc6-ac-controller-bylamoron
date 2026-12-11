// homefabric: Home に登録済みかの判断（本体専用のファブリックを数えない）
#include <cstdint>

#include "app/home_fabric.h"
#include "minitest.h"

TEST(home_commissioned_ignores_own_fabric) {
  const uint8_t f[] = {3};
  ASSERT_TRUE(!homefabric::anyHome(f, 1, true, 3));
}

TEST(home_and_own) {
  const uint8_t f[] = {1, 3};
  ASSERT_TRUE(homefabric::anyHome(f, 2, true, 3));
}

TEST(no_own_fabric) {
  const uint8_t f[] = {1};
  ASSERT_TRUE(homefabric::anyHome(f, 1, false, 0));
  ASSERT_TRUE(!homefabric::anyHome(nullptr, 0, false, 0));
}

TEST(own_index_not_present) {
  const uint8_t f[] = {1};
  ASSERT_TRUE(homefabric::anyHome(f, 1, true, 3));
}

TEST(empty_with_own_flag) {
  ASSERT_TRUE(!homefabric::anyHome(nullptr, 0, true, 3));
}
