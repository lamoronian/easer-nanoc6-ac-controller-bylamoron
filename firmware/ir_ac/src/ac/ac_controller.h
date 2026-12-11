// ac_controller.h — エアコンの状態を持ち、赤外線で送る・元のリモコンの信号に合わせる
//
// 状態（irdef::State）はここだけが持つ。機種定義（irdef::Model）に従って送信波形を組み、受けた信号を読む。
// 変える入口は 3 つ：Home（Matter）、JSON-RPC（Rpc）、元のリモコン（受光部で受けた信号。Remote）。
// 変わったら listener に知らせる（Matter の属性を合わせるため）。どれも loop の中から呼ぶこと
// （Matter のコールバックの中では呼ばない。フラグを立てて loop から apply する）。
// 状態は NVS（名前空間 irac）に保存する：キー state＝acstate::toJson の文字列、キー model_crc＝定義の CRC32。
// 起動時、model_crc が今の定義と違う・読めない・fromJson が通らないときは initialState から始める。
// 起動時には何も送らない（エアコンは止まっているとは限らない）。
// 機種定義が無い（待ち）あいだは begin を呼ばない。そのとき running() は false。
#pragma once
#include <stdint.h>

#include <string>

#include "irdef/codec.h"
#include "irdef/model.h"

namespace acctl {

enum class Source : uint8_t { Boot, Home, Remote, Rpc };
const char* sourceName(Source s);

using Listener = void (*)(const irdef::State& s, Source src);

// 赤外線の送受信を始め（搬送波は定義の state の timing の carrier_hz）、保存した状態を戻す。
// modelCrc は定義の JSON の CRC32（保存した状態が今の定義のものかを確かめる）。何も送らない。
void begin(const irdef::Model& m, uint32_t modelCrc);
bool running();                     // begin が済んでいるか
const irdef::Model& model();        // running() のときだけ意味がある
void setListener(Listener l);
const irdef::State& state();

// change を今の状態に重ねて（rules を当てて）送る。force=false で結果が今の状態と同じなら送らない。
// 失敗（誤りの変更・波形を作れない・送れない）は false で err に理由。状態は変わらない。
bool apply(const irdef::State& change, Source src, bool force, irdef::Error& err);
// 定義の commands の 1 つを送る。状態は変わらない。
bool sendCommand(const std::string& name, irdef::Error& err);
void poll();  // loop から呼ぶ：受信・読み戻しの照合・保存

struct Stats {
  uint32_t txOk, txErr;
  uint32_t echoSame, echoDiff, echoMissing;  // 自分の送信を受光部で読み戻した結果
  uint32_t rxRemote;                         // 元のリモコンの状態の信号を読んだ回数（状態が同じでも数える）
  uint32_t rxCommand;                        // 元のリモコンの命令の信号を読んだ回数（状態は変えない）
  uint32_t rxUnknown;                        // 読めなかった信号の回数（状態は変えない）
  uint32_t nvsWrites;
};
const Stats& stats();

// 状態を initialState に戻して保存する（送らない）。listener には Source::Rpc で知らせる。
bool resetState();

// 保存待ち（変化から 5 秒以内）の状態を、いま保存する。意図して再起動する前には必ず呼ぶ（system.reboot、model.commit、
// Task 8 の Matter 登録の削除の再起動など）。機種定義を消す再起動では呼ばない（消すほうを優先する）。
// 何も待っていない・begin 前なら何もしない。
void flush();

// 保存した状態（state・model_crc）を消す。begin を呼んでいなくても使える（機種定義を消すとき）。
bool eraseSaved();

}  // namespace acctl
