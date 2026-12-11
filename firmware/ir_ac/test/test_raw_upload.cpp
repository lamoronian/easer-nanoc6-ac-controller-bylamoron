// rawupload: receiving a raw signal (mark/space intervals) in chunks
#include <cstdint>
#include <string>
#include <vector>

#include "app/raw_upload.h"
#include "minitest.h"

TEST(accepts_in_order_chunks) {
  rawupload::RawUpload up;
  std::string err;
  ASSERT_TRUE(up.begin(5, 38000, err));
  ASSERT_TRUE(!up.complete());
  ASSERT_TRUE(up.chunk(0, {9000, 4500}, err));
  ASSERT_TRUE(!up.complete());
  ASSERT_TRUE(up.chunk(2, {560, 560, 560}, err));
  ASSERT_TRUE(up.complete());
  ASSERT_EQ(up.carrier(), 38000u);
  ASSERT_EQ(up.data(), (std::vector<uint32_t>{9000, 4500, 560, 560, 560}));
}

TEST(rejects_out_of_order) {
  rawupload::RawUpload up;
  std::string err;
  ASSERT_TRUE(up.begin(4, 38000, err));
  ASSERT_TRUE(!up.chunk(2, {1, 2}, err));  // skips ahead
  ASSERT_EQ(err, "bad_offset");
  ASSERT_TRUE(up.chunk(0, {1, 2}, err));
  ASSERT_TRUE(!up.chunk(0, {1, 2}, err));  // repeats
  ASSERT_EQ(err, "bad_offset");
  ASSERT_TRUE(up.chunk(2, {3, 4}, err));
  ASSERT_TRUE(up.complete());
}

TEST(rejects_overflow) {
  rawupload::RawUpload up;
  std::string err;
  ASSERT_TRUE(up.begin(4, 38000, err));
  ASSERT_TRUE(up.chunk(0, {1, 2, 3}, err));
  ASSERT_TRUE(!up.chunk(3, {4, 5}, err));
  ASSERT_EQ(err, "overflow");
  ASSERT_TRUE(!up.complete());
}

TEST(rejects_bad_carrier) {
  rawupload::RawUpload up;
  std::string err;
  ASSERT_TRUE(!up.begin(4, 29999, err));
  ASSERT_EQ(err, "bad_carrier");
  ASSERT_TRUE(!up.begin(4, 60001, err));
  ASSERT_EQ(err, "bad_carrier");
  ASSERT_TRUE(up.begin(4, 30000, err));
  ASSERT_TRUE(up.begin(4, 60000, err));
}

TEST(rejects_bad_count) {
  rawupload::RawUpload up;
  std::string err;
  ASSERT_TRUE(!up.begin(0, 38000, err));
  ASSERT_EQ(err, "bad_count");
  ASSERT_TRUE(!up.begin(1025, 38000, err));
  ASSERT_EQ(err, "bad_count");
  ASSERT_TRUE(up.begin(1, 38000, err));
  ASSERT_TRUE(up.begin(1024, 38000, err));
}

TEST(chunk_before_begin_is_no_upload) {
  rawupload::RawUpload up;
  std::string err;
  ASSERT_TRUE(!up.chunk(0, {1, 2}, err));
  ASSERT_EQ(err, "no_upload");
  ASSERT_TRUE(!up.complete());
}

TEST(failed_begin_drops_the_previous_upload) {
  rawupload::RawUpload up;
  std::string err;
  ASSERT_TRUE(up.begin(2, 38000, err));
  ASSERT_TRUE(up.chunk(0, {1, 2}, err));
  ASSERT_TRUE(!up.begin(0, 38000, err));
  ASSERT_TRUE(!up.chunk(0, {1, 2}, err));
  ASSERT_EQ(err, "no_upload");
}

TEST(reset_forgets_everything) {
  rawupload::RawUpload up;
  std::string err;
  ASSERT_TRUE(up.begin(2, 38000, err));
  ASSERT_TRUE(up.chunk(0, {1, 2}, err));
  ASSERT_TRUE(up.complete());
  up.reset();
  ASSERT_TRUE(!up.complete());
  ASSERT_TRUE(up.data().empty());
  ASSERT_TRUE(!up.chunk(0, {1}, err));
  ASSERT_EQ(err, "no_upload");
}
