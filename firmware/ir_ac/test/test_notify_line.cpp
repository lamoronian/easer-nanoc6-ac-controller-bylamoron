// notifyline: the notification line must parse back to the same method and params
#include <string>

#include "app/notify_line.h"
#include "minitest.h"

TEST(ended_notification_roundtrips) {
  JsonDocument p;
  p["reason"] = "timeout";
  const std::string line = notifyline::build("ir.capture.ended", p);
  ASSERT_EQ(line, std::string("{\"method\":\"ir.capture.ended\",\"params\":{\"reason\":\"timeout\"}}"));
  JsonDocument back;
  ASSERT_TRUE(!deserializeJson(back, line));
  ASSERT_EQ(std::string(back["method"].as<const char*>()), std::string("ir.capture.ended"));
  ASSERT_EQ(std::string(back["params"]["reason"].as<const char*>()), std::string("timeout"));
  ASSERT_TRUE(back["id"].isNull());
}

TEST(captured_notification_roundtrips) {
  JsonDocument p;
  p["seq"] = 7;
  JsonArray a = p["us"].to<JsonArray>();
  for (uint32_t i = 0; i < 300; i++) a.add(500 + i * 13);
  p["truncated"] = true;
  const std::string line = notifyline::build("ir.captured", p);
  JsonDocument back;
  ASSERT_TRUE(!deserializeJson(back, line));
  ASSERT_EQ(std::string(back["method"].as<const char*>()), std::string("ir.captured"));
  ASSERT_EQ(back["params"]["seq"].as<int>(), 7);
  ASSERT_EQ(back["params"]["us"].size(), 300u);
  ASSERT_EQ(back["params"]["us"][299].as<uint32_t>(), 500u + 299 * 13);
  ASSERT_TRUE(back["params"]["truncated"].as<bool>());
}
