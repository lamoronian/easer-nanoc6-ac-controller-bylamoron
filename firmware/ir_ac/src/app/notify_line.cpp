// notifyline: see notify_line.h
#include "notify_line.h"

namespace notifyline {

std::string build(const char* method, JsonDocument& params) {
  JsonDocument head;
  head["method"] = method;
  std::string headText, paramsText;
  serializeJson(head, headText);      // {"method":"..."}
  serializeJson(params, paramsText);  // its own string: serializeJson replaces the target's content
  headText.pop_back();                // drop the closing }
  return headText + ",\"params\":" + paramsText + "}";
}

}  // namespace notifyline
