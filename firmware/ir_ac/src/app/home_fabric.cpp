// home_fabric.cpp — 説明は home_fabric.h
#include "home_fabric.h"

namespace homefabric {

bool anyHome(const uint8_t* fabricIndexes, size_t n, bool haveOwn, uint8_t ownIndex) {
  if (!fabricIndexes) return false;
  for (size_t i = 0; i < n; i++) {
    if (!haveOwn || fabricIndexes[i] != ownIndex) return true;
  }
  return false;
}

}  // namespace homefabric
