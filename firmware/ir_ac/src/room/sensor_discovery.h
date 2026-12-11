// sensor_discovery.h — 関門 C1：登録待ち（ペアリングモード）の Matter 機器を Thread の DNS-SD で探す（D-014）
//
// Home アプリで温度計の「ペアリングモードをオン」にすると、温度計は _matterc._udp を HomePod（SRP サーバー）に
// 登録する。NanoC6 は OpenThread の DNS クライアントで HomePod に問い合わせて、名前・アドレス・ポート・
// discriminator（D）・登録モード（CM）・機器名（DN）・ベンダー／製品（VP）を得る。
// DNS-SD の処理は CHIP のタスクで動く。結果は印だけ残し、loop（poll）で USB に出す。
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace sensordisc {

struct Found {
  char instance[40];
  char host[48];
  char address[48];  // IPv6 の文字表記
  uint16_t port;
  int discriminator;  // TXT D。なければ -1
  int commissioningMode;  // TXT CM。なければ -1
  char deviceName[33];  // TXT DN
  char vendorProduct[16];  // TXT VP
};

constexpr size_t MAX_FOUND = 8;

bool start(uint32_t durationMs);  // 探し始める（すでに動いていれば false）
bool running();
size_t results(Found* out, size_t cap);  // 今までに見つけたもの
void poll();  // loop から呼ぶ（時間切れで止める・新しい結果をログに出す）

}  // namespace sensordisc
