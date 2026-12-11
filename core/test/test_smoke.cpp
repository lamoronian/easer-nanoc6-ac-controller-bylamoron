#include <ArduinoJson.h>
#include <IRutils.h>
#include <cstring>
#include "minitest.h"

TEST(smoke_arduinojson) {
  JsonDocument d;
  deserializeJson(d, "{\"a\":1}");
  ASSERT_EQ(d["a"].as<int>(), 1);
}

TEST(smoke_irlib) {
  ASSERT_TRUE(strToDecodeType("DAIKIN312") == DAIKIN312);
}
