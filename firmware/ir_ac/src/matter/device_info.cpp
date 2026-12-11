// device_info.cpp — 製造元・モデルの名前を差し替える（説明は device_info.h）
#include "device_info.h"

#include <Arduino.h>
#include <platform/DeviceInstanceInfoProvider.h>
#include <string.h>

#include "../../build_config.h"

namespace devinfo {

namespace {

using chip::DeviceLayer::DeviceInstanceInfoProvider;

CHIP_ERROR copyName(const char* name, char* buf, size_t bufSize) {
  const size_t n = strlen(name);
  if (n + 1 > bufSize) return CHIP_ERROR_BUFFER_TOO_SMALL;
  memcpy(buf, name, n + 1);
  return CHIP_NO_ERROR;
}

// 名前の 2 つ以外は、元の出どころにそのまま聞く
class Named : public DeviceInstanceInfoProvider {
 public:
  DeviceInstanceInfoProvider* base = nullptr;
  CHIP_ERROR GetVendorName(char* buf, size_t bufSize) override { return copyName(MATTER_VENDOR_NAME, buf, bufSize); }
  CHIP_ERROR GetProductName(char* buf, size_t bufSize) override { return copyName(MATTER_PRODUCT_NAME, buf, bufSize); }
  CHIP_ERROR GetVendorId(uint16_t& v) override { return base->GetVendorId(v); }
  CHIP_ERROR GetProductId(uint16_t& v) override { return base->GetProductId(v); }
  CHIP_ERROR GetPartNumber(char* buf, size_t n) override { return base->GetPartNumber(buf, n); }
  CHIP_ERROR GetProductURL(char* buf, size_t n) override { return base->GetProductURL(buf, n); }
  CHIP_ERROR GetProductLabel(char* buf, size_t n) override { return base->GetProductLabel(buf, n); }
  CHIP_ERROR GetSerialNumber(char* buf, size_t n) override { return base->GetSerialNumber(buf, n); }
  CHIP_ERROR GetManufacturingDate(uint16_t& y, uint8_t& m, uint8_t& d) override { return base->GetManufacturingDate(y, m, d); }
  CHIP_ERROR GetHardwareVersion(uint16_t& v) override { return base->GetHardwareVersion(v); }
  CHIP_ERROR GetHardwareVersionString(char* buf, size_t n) override { return base->GetHardwareVersionString(buf, n); }
  CHIP_ERROR GetRotatingDeviceIdUniqueId(chip::MutableByteSpan& s) override { return base->GetRotatingDeviceIdUniqueId(s); }
  CHIP_ERROR GetProductFinish(chip::app::Clusters::BasicInformation::ProductFinishEnum* f) override {
    return base->GetProductFinish(f);
  }
  CHIP_ERROR GetProductPrimaryColor(chip::app::Clusters::BasicInformation::ColorEnum* c) override {
    return base->GetProductPrimaryColor(c);
  }
};
Named g_named;

}  // namespace

void install() {
  DeviceInstanceInfoProvider* cur = chip::DeviceLayer::GetDeviceInstanceInfoProvider();
  if (!cur || cur == &g_named) return;
  g_named.base = cur;
  chip::DeviceLayer::SetDeviceInstanceInfoProvider(&g_named);
  Serial.printf("[MTR] 製造元「%s」・モデル「%s」\n", MATTER_VENDOR_NAME, MATTER_PRODUCT_NAME);
}

}  // namespace devinfo
