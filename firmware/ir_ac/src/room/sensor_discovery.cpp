// sensor_discovery.cpp — 登録待ちの Matter 機器を探す（説明は sensor_discovery.h）
#include "sensor_discovery.h"

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <lib/dnssd/ServiceNaming.h>
#include <lib/dnssd/platform/Dnssd.h>
#include <platform/CHIPDeviceLayer.h>
#include <string.h>

namespace sensordisc {

namespace {

portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;
Found g_found[MAX_FOUND];
size_t g_count = 0;  // g_mux で守る
size_t g_printed = 0;
// Thread の DNS-SD の問い合わせ（境界ルーターへ）は 1 回で終わる（finalBrowse）。
// 探している間は BROWSE_INTERVAL_MS ごとに問い合わせ直し、あとから登録待ちになった機器も拾う。
constexpr uint32_t BROWSE_INTERVAL_MS = 3000;

volatile bool g_running = false;        // 探している間（終わりは poll が決める）
volatile bool g_stopRequested = false;
volatile bool g_browseActive = false;   // 問い合わせ 1 回が返ってくるまで
volatile int32_t g_lastError = 0;  // CHIP_ERROR の値（0＝なし）
uint32_t g_endMs = 0;
uint32_t g_nextBrowseMs = 0;
uint32_t g_queries = 0;
intptr_t g_browseId = 0;  // CHIP のタスクだけが触る

void copyTxt(const chip::Dnssd::DnssdService& s, const char* key, char* out, size_t cap) {
  out[0] = 0;
  for (size_t i = 0; i < s.mTextEntrySize; i++) {
    const chip::Dnssd::TextEntry& t = s.mTextEntries[i];
    if (t.mKey && !strcmp(t.mKey, key)) {
      const size_t n = t.mDataSize < cap - 1 ? t.mDataSize : cap - 1;
      memcpy(out, t.mData, n);
      out[n] = 0;
      return;
    }
  }
}

int txtInt(const chip::Dnssd::DnssdService& s, const char* key) {
  char buf[12];
  copyTxt(s, key, buf, sizeof(buf));
  return buf[0] ? atoi(buf) : -1;
}

// CHIP のタスクで呼ばれる：結果を表にしまうだけ
void onResolve(void*, chip::Dnssd::DnssdService* s, const chip::Span<chip::Inet::IPAddress>& addrs, CHIP_ERROR err) {
  if (err != CHIP_NO_ERROR || !s) {
    g_lastError = (int32_t)err.AsInteger();
    return;
  }
  Found f = {};
  strncpy(f.instance, s->mName, sizeof(f.instance) - 1);
  strncpy(f.host, s->mHostName, sizeof(f.host) - 1);
  f.port = s->mPort;
  if (addrs.size() > 0) addrs[0].ToString(f.address, sizeof(f.address));
  f.discriminator = txtInt(*s, "D");
  f.commissioningMode = txtInt(*s, "CM");
  copyTxt(*s, "DN", f.deviceName, sizeof(f.deviceName));
  copyTxt(*s, "VP", f.vendorProduct, sizeof(f.vendorProduct));
  portENTER_CRITICAL(&g_mux);
  bool dup = false;
  for (size_t i = 0; i < g_count; i++) {
    if (!strcmp(g_found[i].instance, f.instance)) { g_found[i] = f; dup = true; break; }
  }
  if (!dup && g_count < MAX_FOUND) g_found[g_count++] = f;
  portEXIT_CRITICAL(&g_mux);
}

void onBrowse(void*, chip::Dnssd::DnssdService* services, size_t n, bool finalBrowse, CHIP_ERROR err) {
  if (err != CHIP_NO_ERROR) g_lastError = (int32_t)err.AsInteger();
  for (size_t i = 0; services && i < n; i++) {
    CHIP_ERROR e = chip::Dnssd::ChipDnssdResolve(&services[i], services[i].mInterface, onResolve, nullptr);
    if (e != CHIP_NO_ERROR) g_lastError = (int32_t)e.AsInteger();
  }
  if (finalBrowse) {
    g_browseId = 0;
    g_browseActive = false;
  }
}

void startOnChip(intptr_t) {
  if (g_stopRequested) {
    g_browseActive = false;
    return;
  }
  CHIP_ERROR e = chip::Dnssd::ChipDnssdBrowse(chip::Dnssd::kCommissionableServiceName, chip::Dnssd::DnssdServiceProtocol::kDnssdProtocolUdp,
                                              chip::Inet::IPAddressType::kAny, chip::Inet::InterfaceId::Null(), onBrowse,
                                              nullptr, &g_browseId);
  if (e != CHIP_NO_ERROR) {
    g_lastError = (int32_t)e.AsInteger();
    g_browseActive = false;  // 次の間隔でもう一度試す
  }
}

void stopOnChip(intptr_t) {
  if (g_browseId) chip::Dnssd::ChipDnssdStopBrowse(g_browseId);
  g_browseId = 0;
  g_browseActive = false;
  g_running = false;
}

}  // namespace

bool start(uint32_t durationMs) {
  if (g_running) return false;
  portENTER_CRITICAL(&g_mux);
  g_count = 0;
  portEXIT_CRITICAL(&g_mux);
  g_printed = 0;
  g_lastError = 0;
  g_queries = 0;
  g_stopRequested = false;
  g_browseActive = false;
  g_endMs = millis() + durationMs;
  g_nextBrowseMs = millis();  // 最初の問い合わせは次の poll で
  g_running = true;
  Serial.printf("[DISC] 登録待ちの機器を探します（%lu 秒）\n", (unsigned long)(durationMs / 1000));
  return true;
}

bool running() { return g_running; }

size_t results(Found* out, size_t cap) {
  portENTER_CRITICAL(&g_mux);
  const size_t n = g_count < cap ? g_count : cap;
  for (size_t i = 0; i < n; i++) out[i] = g_found[i];
  portEXIT_CRITICAL(&g_mux);
  return n;
}

void poll() {
  Found f[MAX_FOUND];
  const size_t n = results(f, MAX_FOUND);
  for (; g_printed < n; g_printed++) {
    const Found& x = f[g_printed];
    Serial.printf("[DISC] 見つけた：%s host=%s addr=%s port=%u D=%d CM=%d DN=%s VP=%s\n", x.instance, x.host, x.address,
                  x.port, x.discriminator, x.commissioningMode, x.deviceName, x.vendorProduct);
  }
  if (g_lastError) {
    Serial.printf("[DISC] 誤り 0x%lx\n", (unsigned long)g_lastError);
    g_lastError = 0;
  }
  if (!g_running || g_stopRequested) return;
  const uint32_t now = millis();
  if ((int32_t)(now - g_endMs) >= 0) {
    g_stopRequested = true;
    chip::DeviceLayer::PlatformMgr().ScheduleWork(stopOnChip, 0);
    Serial.printf("[DISC] 終了：%u 件（問い合わせ %lu 回）\n", (unsigned)n, (unsigned long)g_queries);
    return;
  }
  if (!g_browseActive && (int32_t)(now - g_nextBrowseMs) >= 0) {
    g_browseActive = true;
    g_nextBrowseMs = now + BROWSE_INTERVAL_MS;
    g_queries++;
    chip::DeviceLayer::PlatformMgr().ScheduleWork(startOnChip, 0);
  }
}

}  // namespace sensordisc
