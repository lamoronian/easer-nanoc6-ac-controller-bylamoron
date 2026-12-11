// notifyline: builds the one-line JSON of a notification. No Arduino dependency (built on the PC too).
#pragma once
#include <ArduinoJson.h>

#include <string>

namespace notifyline {

// {"method":"<method>","params":<params>} without a line ending. The params are serialized into their own string
// (ArduinoJson's serializeJson(doc, std::string&) replaces the string's content, it does not append).
std::string build(const char* method, JsonDocument& params);

}  // namespace notifyline
