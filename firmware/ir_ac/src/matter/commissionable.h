// commissionable.h — 1 台ごとのペアリングコード（自前の CommissionableDataProvider）
//
// NVS（名前空間 irac_pair）に、セットアップの passcode・discriminator・32 バイトの salt を持つ。無ければ esp_random で
// 作って保存する（pairingrules::pick。禁じられた passcode は引き直す）。SPAKE2+ の verifier は起動のたびに計算する。
// これらを返す自前の CommissionableDataProvider を Matter に差し込み、SDK の試験用の固定のコードを使わせない。
// 値は Matter の登録を消しても、ファームを書き込み直しても変わらない（irac_pair は Matter の初期化で消えない）。
//
// コード（11 桁・QR の MT: 文字列・passcode）は、ログにも状態の表示にも出さない。外に出すのは codes() だけで、
// それを使うのは JSON-RPC の matter.code の応答だけ。
#pragma once
#include <string>

namespace commissionable {

// Matter.begin() のあと（スタックが動いてから）に、setup（loop と同じタスク）から 1 回呼ぶ。
// 値を読む（無ければ作って保存する）、verifier を計算する、差し込む、未登録なら登録の窓を開け直す。
// verifier を作れなければ false で、試験用のコードで登録されないよう未登録なら登録の窓を閉じる（理由はログに出す。
// コードそのものは出さない）。NVS に保存できないときは、この起動だけの値で差し込む。
bool begin();
bool installed();  // begin が差し込みまで済んだか

// Matter に登録していないときだけ、新しい値を作って NVS に保存する（次の起動から使う。呼び手は再起動する）。
// 登録中・差し込んでいない・保存の失敗は false。
bool regenerate();

// 手入力用の 11 桁（manual）と QR コードの文字列（qr、"MT:..."）。差し込んだ値から作る。matter.code だけが使う。
bool codes(std::string& manual, std::string& qr);

}  // namespace commissionable
