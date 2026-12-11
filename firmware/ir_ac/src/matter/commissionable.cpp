// commissionable.cpp — 1 台ごとのペアリングコード（説明は commissionable.h）
//
// 差し込む順番：Matter.begin() のあと。理由（Arduino-ESP32 3.3.12 のソースと同梱の設定で確かめた）：
//   1. esp32c6-libs/3.3.12/sdkconfig は CONFIG_EXAMPLE_COMMISSIONABLE_DATA_PROVIDER=y（3526 行）で、
//      CONFIG_CUSTOM_COMMISSIONABLE_DATA_PROVIDER は無い（3528 行）。esp_matter::start() は setup_providers() で
//      例の（試験用の）出どころを差し込む（include/esp_matter/esp_matter_providers.h）。自前のものを start の前に
//      渡す set_custom_commissionable_data_provider() は、この設定ではコンパイルされない。begin の前に差し込んでも
//      上書きされる。
//   2. Arduino の Matter ライブラリ自身も、start のあとに差し込んでいる。Matter.cpp 636〜653 行：begin() は
//      esp_matter::start() のあとで applyIdentityAfterStart() を呼ぶ。MatterIdentity.cpp 246〜275 行
//      （applyCommissionable）は CHIP の排他の中で SetCommissionableDataProvider し、324〜339 行で登録の窓を
//      開け直す（277〜296 行 reopenCommissioningWindow）。329 行の注記：Server::Init が開いた窓は、そのときの
//      PASE の verifier を写し取っている。だから差し込んだあと、未登録なら窓を閉じて開け直す。ここでも同じことをする。
//   3. ライブラリの Matter.setSetupPasscode() は使わない。その差し込み（MatterIdentity.h の
//      OverrideCommissionableDataProvider）は salt と繰り返し回数を元の試験用の出どころから取る。1 台ごとの
//      salt（NVS の 32 バイト）を使うため、出どころをまるごと自前にする。
//   4. esp_random は、無線（Thread・BLE）が動いてから呼ぶと本物の乱数になる。begin のあとならそうなっている。
// Matter.getManualPairingCode() は、差し込んだ値を使わない：返すのは applyIdentityAfterStart() の最後
// （MatterIdentity.cpp 349 行）の refreshOnboardingCodes()（207〜244 行）が作って取っておいた文字列で
// （352〜362 行）、こちらが差し込む前の試験用のコードになる。だから codes() は CHIP の OnboardingCodesUtil の
// GetManualPairingCode／GetQRCode（ManualSetupPayloadGenerator／QRCodeSetupPayloadGenerator を包む）で、
// 呼んだときの出どころ（自前のもの）から作る。
// CHIP の進み具合のログ（PrintOnboardingCodes など）は、この版ではコンパイルされていない
// （CHIPBuildConfig.h：CHIP_PROGRESS_LOGGING は CONFIG_CHIP_LOG_DEFAULT_LEVEL >= 3、sdkconfig ではその値が 1）。
// このファイルも、コードの値をどこにも出さない。
#include "commissionable.h"
#include "matter_app.h"

#include <Arduino.h>
#include <Matter.h>
#include <app/server/Server.h>
#include <crypto/CHIPCryptoPAL.h>
#include <esp_matter.h>
#include <esp_random.h>
#include <lib/support/Span.h>
#include <nvs.h>
#include <platform/CHIPDeviceLayer.h>
#include <platform/CommissionableDataProvider.h>
#include <setup_payload/OnboardingCodesUtil.h>
#include <setup_payload/QRCodeSetupPayloadGenerator.h>
#include <setup_payload/SetupPayload.h>
#include <string.h>

#include "../app/pairing_rules.h"

namespace commissionable {

namespace {

constexpr const char* NVS_NS = "irac_pair";
constexpr const char* KEY_PIN = "pin";
constexpr const char* KEY_DISC = "disc";
constexpr const char* KEY_SALT = "salt";
constexpr size_t SALT_LEN = 32;
static_assert(SALT_LEN == chip::Crypto::kSpake2p_Max_PBKDF_Salt_Length, "salt is 32 bytes");
// PBKDF2 の繰り返し回数。仕様の下限（kSpake2p_Min_PBKDF_Iterations）で、SDK の試験用の値と同じ。起動のたびに計算するので軽くしておく
constexpr uint32_t ITERATIONS = chip::Crypto::kSpake2p_Min_PBKDF_Iterations;

struct Values {
  uint32_t pin = 0;
  uint16_t disc = 0;
  uint8_t salt[SALT_LEN] = {};
};

void wipe(void* p, size_t n) {
  volatile uint8_t* b = static_cast<volatile uint8_t*>(p);
  while (n--) *b++ = 0;
}

// 自前の出どころ。値は set() で 1 回だけ入れる（差し込む前、CHIP の排他の中）
class Provider : public chip::DeviceLayer::CommissionableDataProvider {
 public:
  CHIP_ERROR set(const Values& v) {
    chip::Crypto::Spake2pVerifier verifier;
    ReturnErrorOnFailure(verifier.Generate(ITERATIONS, chip::ByteSpan(v.salt, SALT_LEN), v.pin));
    chip::MutableByteSpan out(verifier_);
    ReturnErrorOnFailure(verifier.Serialize(out));
    VerifyOrReturnError(out.size() == sizeof(verifier_), CHIP_ERROR_INTERNAL);
    pin_ = v.pin;
    disc_ = v.disc;
    memcpy(salt_, v.salt, SALT_LEN);
    return CHIP_NO_ERROR;
  }

  CHIP_ERROR GetSetupDiscriminator(uint16_t& d) override {
    d = disc_;
    return CHIP_NO_ERROR;
  }
  CHIP_ERROR SetSetupDiscriminator(uint16_t) override { return CHIP_ERROR_NOT_IMPLEMENTED; }
  CHIP_ERROR GetSpake2pIterationCount(uint32_t& n) override {
    n = ITERATIONS;
    return CHIP_NO_ERROR;
  }
  CHIP_ERROR GetSpake2pSalt(chip::MutableByteSpan& buf) override {
    return chip::CopySpanToMutableSpan(chip::ByteSpan(salt_, SALT_LEN), buf);
  }
  CHIP_ERROR GetSpake2pVerifier(chip::MutableByteSpan& buf, size_t& len) override {
    len = sizeof(verifier_);
    return chip::CopySpanToMutableSpan(chip::ByteSpan(verifier_, sizeof(verifier_)), buf);
  }
  CHIP_ERROR GetSetupPasscode(uint32_t& p) override {
    p = pin_;
    return CHIP_NO_ERROR;
  }
  CHIP_ERROR SetSetupPasscode(uint32_t) override { return CHIP_ERROR_NOT_IMPLEMENTED; }

 private:
  uint32_t pin_ = 0;
  uint16_t disc_ = 0;
  uint8_t salt_[SALT_LEN] = {};
  uint8_t verifier_[chip::Crypto::kSpake2p_VerifierSerialized_Length] = {};
};

Provider g_provider;
bool g_installed = false;

uint32_t hwRandom() { return esp_random(); }

void make(Values& v) {
  pairingrules::pick(hwRandom, v.pin, v.disc);
  esp_fill_random(v.salt, SALT_LEN);
}

// 3 つがそろっていて、どれも正しいときだけ true。何が足りないかだけをログに出す（値は出さない）
bool load(Values& v) {
  nvs_handle_t h;
  esp_err_t e = nvs_open(NVS_NS, NVS_READONLY, &h);
  if (e != ESP_OK) {
    Serial.printf("[PAIR] 保存したコードはない（%s）\n", esp_err_to_name(e));
    return false;
  }
  size_t saltLen = SALT_LEN;
  const esp_err_t e1 = nvs_get_u32(h, KEY_PIN, &v.pin);
  const esp_err_t e2 = nvs_get_u16(h, KEY_DISC, &v.disc);
  const esp_err_t e3 = nvs_get_blob(h, KEY_SALT, v.salt, &saltLen);
  nvs_close(h);
  if (e1 != ESP_OK || e2 != ESP_OK || e3 != ESP_OK) {
    Serial.printf("[PAIR] 保存したコードを読めない（%s %s %s）\n", esp_err_to_name(e1), esp_err_to_name(e2),
                  esp_err_to_name(e3));
    return false;
  }
  if (!pairingrules::validPasscode(v.pin) || v.disc > 0xFFF || saltLen != SALT_LEN) {
    Serial.println("[PAIR] 保存したコードが正しくない");
    return false;
  }
  return true;
}

bool save(const Values& v) {
  nvs_handle_t h;
  esp_err_t e = nvs_open(NVS_NS, NVS_READWRITE, &h);
  if (e == ESP_OK) {
    e = nvs_set_u32(h, KEY_PIN, v.pin);
    if (e == ESP_OK) e = nvs_set_u16(h, KEY_DISC, v.disc);
    if (e == ESP_OK) e = nvs_set_blob(h, KEY_SALT, v.salt, SALT_LEN);
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
  }
  if (e != ESP_OK) Serial.printf("[PAIR] コードの保存に失敗 %s\n", esp_err_to_name(e));
  return e == ESP_OK;
}

// 未登録なら、登録の窓を閉じて開け直す（いまの出どころの verifier・discriminator で）。CHIP の排他の中で呼ぶ。
// MatterIdentity.cpp の reopenCommissioningWindow と同じ手順
void reopenWindowLocked() {
  chip::Server& server = chip::Server::GetInstance();
  // Home に登録済みなら窓は開けない。本体専用のファブリック（温度計用）だけが残っているときは開ける
  // （CHIP は FabricCount が 0 でないと自分では開けないので、起動のたびにここで開ける）
  if (matterapp::homeCommissionedLocked()) return;
  if (!server.GetFailSafeContext().IsFailSafeFullyDisarmed()) {
    Serial.println("[PAIR] 登録の途中なので窓は開け直さない");
    return;
  }
  chip::CommissioningWindowManager& mgr = server.GetCommissioningWindowManager();
  if (mgr.IsCommissioningWindowOpen()) mgr.CloseCommissioningWindow();
  const chip::CommissioningWindowAdvertisement adv = Matter.isBLECommissioningEnabled()
                                                         ? chip::CommissioningWindowAdvertisement::kAllSupported
                                                         : chip::CommissioningWindowAdvertisement::kDnssdOnly;
  const CHIP_ERROR err =
      mgr.OpenBasicCommissioningWindow(chip::System::Clock::Seconds32(CHIP_DEVICE_CONFIG_DISCOVERY_TIMEOUT_SECS), adv);
  if (err != CHIP_NO_ERROR) Serial.printf("[PAIR] 登録の窓を開けない %" CHIP_ERROR_FORMAT "\n", err.Format());
}

}  // namespace

bool begin() {
  if (g_installed) return true;
  Values v;
  bool fresh = false;
  if (!load(v)) {
    make(v);
    fresh = true;
    // 保存できなくても差し込む（試験用の公開されたコードより、この起動だけの乱数のコードのほうがよい）
    save(v);
  }
  CHIP_ERROR err;
  {
    esp_matter::lock::ScopedChipStackLock lock(portMAX_DELAY);
    err = g_provider.set(v);
    if (err == CHIP_NO_ERROR) {
      chip::DeviceLayer::SetCommissionableDataProvider(&g_provider);
      reopenWindowLocked();
    } else {
      // 試験用の（公開されている）コードで登録させない：未登録なら Server::Init が開けた窓を閉じる
      chip::Server& server = chip::Server::GetInstance();
      if (!matterapp::homeCommissionedLocked()) server.GetCommissioningWindowManager().CloseCommissioningWindow();
    }
  }
  wipe(&v, sizeof(v));
  if (err != CHIP_NO_ERROR) {
    Serial.printf("[PAIR] verifier を作れない %" CHIP_ERROR_FORMAT "。登録の窓は閉じた\n", err.Format());
    return false;
  }
  g_installed = true;
  Serial.printf("[PAIR] 1 台ごとのペアリングコードを使う（%s）\n", fresh ? "新しく作った" : "保存したもの");
  return true;
}

bool installed() { return g_installed; }

bool regenerate() {
  if (!g_installed || matterapp::homeCommissioned()) return false;
  Values v;
  make(v);
  const bool ok = save(v);
  wipe(&v, sizeof(v));
  if (ok) Serial.println("[PAIR] ペアリングコードを作り直した（次の起動から使う）");
  return ok;
}

bool codes(std::string& manual, std::string& qr) {
  if (!g_installed) return false;
  chip::RendezvousInformationFlags flags(chip::RendezvousInformationFlag::kOnNetwork);
  if (Matter.isBLECommissioningEnabled()) flags.Set(chip::RendezvousInformationFlag::kBLE);
  char qrBuf[chip::QRCodeBasicSetupPayloadGenerator::kMaxQRCodeBase38RepresentationLength + 1] = {};
  char manBuf[chip::kManualSetupLongCodeCharLength + 2] = {};
  chip::MutableCharSpan qrSpan(qrBuf, sizeof(qrBuf));
  chip::MutableCharSpan manSpan(manBuf, sizeof(manBuf));
  CHIP_ERROR e1, e2;
  {
    esp_matter::lock::ScopedChipStackLock lock(portMAX_DELAY);
    e1 = GetQRCode(qrSpan, flags);
    e2 = e1 == CHIP_NO_ERROR ? GetManualPairingCode(manSpan, flags) : e1;
  }
  const bool ok = e1 == CHIP_NO_ERROR && e2 == CHIP_NO_ERROR;
  if (ok) {
    qr.assign(qrSpan.data(), qrSpan.size());
    manual.assign(manSpan.data(), manSpan.size());
  } else {
    Serial.printf("[PAIR] コードを作れない %" CHIP_ERROR_FORMAT "\n", (e1 != CHIP_NO_ERROR ? e1 : e2).Format());
  }
  wipe(qrBuf, sizeof(qrBuf));
  wipe(manBuf, sizeof(manBuf));
  return ok;
}

}  // namespace commissionable
