// 比べるためだけの写し: 元のファーム（m5nanoC6_ac_remote）の firmware/ac_remote/src/daikin/daikin_ir.h（変更しない）
// daikin_ir.h — ダイキン AN22NKS-W／リモコン ARC469A19 の赤外線信号（P2）
//
// 信号の意味は docs/p1_capture.md 4〜6 章（P1 で全ボタンを取得して確かめた）。
// Arduino に依存しない（PC 上の試験 test/host でも同じコードをビルドする）。
//
// 信号は 2 種類：
//   状態：前置き（mark 6・space 5）→ 間 → フレーム A（20 バイト）→ 間 → フレーム B（19 バイト）
//   命令：前置き → 間 → フレーム C（8 バイト：11 DA 27 00 84 <命令> 00 <和>）
// 各フレーム：ヘッダ（長い mark＋space）＋ 1 ビットごとに mark＋space（space が長ければ 1、下位ビットから）＋最後の mark
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace daikin {

// ---- 状態 ----

enum class Mode : uint8_t { Auto = 0, Dry = 2, Cool = 3, Heat = 4, AirClean = 6 };  // 空清＝送風＋ストリーマ
enum class Fan : uint8_t { Auto, Quiet, L1, L2, L3, L4, L5 };

// リモコンの範囲（ARC469A19 で確認、lessons_from_v1.md 4 章）
constexpr int COOL_MIN_C = 18, COOL_MAX_C = 32;
constexpr int HEAT_MIN_C = 14, HEAT_MAX_C = 30;
constexpr int OFFSET_MIN = -5, OFFSET_MAX = 5;   // 自動・ドライの補正（P3：リモコンで ±5 まで）
constexpr uint16_t OFF_TIMER_MAX_MIN = 9 * 60;    // 切タイマーの上限（P3：リモコンで 9 時間まで）
constexpr uint16_t ON_TIMER_MAX_MIN = 12 * 60;    // 入タイマーの上限［仮：P1 で 11 時間まで取得。上限は未確認］
constexpr uint8_t KAIMIN_MAX_H = 9;               // 快眠は 1〜9 時間を確認
constexpr uint16_t TIMER_UNSET = 0x600;           // タイマー欄の「未設定」

struct State {
  bool power = false;
  Mode mode = Mode::Cool;
  uint8_t tempC = 26;        // 冷房・暖房・空清（おでかけ中は 32）
  int8_t offset = 0;         // 自動・ドライの補正（−5〜+5）
  Fan fan = Fan::Auto;
  bool swing = false;        // 上下スイング
  uint16_t onTimerMin = 0;   // 入タイマー（分、0＝なし）
  uint16_t offTimerMin = 0;  // 切タイマー（分、0＝なし）
  uint8_t kaiminH = 0;       // 快眠（時間、0＝なし）。入タイマーの欄を使う
  bool odekake = false;      // おでかけ
  bool streamer = true;      // ストリーマ（リモコンの普段の状態は入）
  bool kazenaisu = false;    // 風ないス

  bool operator==(const State& o) const;
  bool operator!=(const State& o) const { return !(*this == o); }
};

// 命令（状態を持たない信号）
enum class Command : uint8_t { InternalClean = 0x0C, SignReset = 0x2B };

// ---- バイト列 ----

constexpr size_t FRAME_A_LEN = 20;
constexpr size_t FRAME_B_LEN = 19;
constexpr size_t FRAME_C_LEN = 8;

void encodeFrameA(const State& s, uint8_t out[FRAME_A_LEN]);
void encodeFrameB(const State& s, uint8_t out[FRAME_B_LEN]);
void encodeCommand(Command c, uint8_t out[FRAME_C_LEN]);

// 受信したフレームから状態を読む（元のリモコンを押されたとき、本体の状態を合わせるのに使う）。
// 固定部分・和が合わなければ false。
bool decodeState(const uint8_t a[FRAME_A_LEN], const uint8_t b[FRAME_B_LEN], State* out);
bool decodeCommand(const uint8_t c[FRAME_C_LEN], Command* out);

uint8_t checksum(const uint8_t* p, size_t lenWithoutSum);

// ---- 波形（µs、mark から始まる。mark と space が交互）----

// 取得した 73 件の平均（docs/p2_encoder.md）
struct Timing {
  uint16_t preMark = 441, preSpace = 429;  // 前置き（mark 6・space 5）
  uint16_t gapPre = 25200;                 // 前置きのあとの間
  uint16_t hdrMark = 3460, hdrSpace = 1760;
  uint16_t bitMark = 430, zeroSpace = 450, oneSpace = 1310;
  uint16_t gapFrame = 34800;               // フレーム A と B の間
};

constexpr size_t STATE_ELEMENTS = 643;
constexpr size_t COMMAND_ELEMENTS = 143;

// 書いた区間の数を返す（out が足りなければ 0）
size_t buildStateWave(const State& s, uint32_t* out, size_t cap, const Timing& t = Timing());
size_t buildCommandWave(Command c, uint32_t* out, size_t cap, const Timing& t = Timing());

// 波形をバイトに戻す（受信用）。frames：見つかったデータフレームの数
struct DecodedWave {
  size_t frames = 0;
  uint8_t len[3] = {0, 0, 0};
  uint8_t bytes[3][24] = {};
};
bool decodeWave(const uint32_t* us, size_t n, DecodedWave* out);

// ---- 表示用 ----
const char* modeName(Mode m);
const char* fanName(Fan f);

}  // namespace daikin
