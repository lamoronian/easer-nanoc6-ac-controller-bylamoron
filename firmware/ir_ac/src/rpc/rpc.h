// rpc.h — USB の JSON-RPC（PC の irdef・アプリ用）
//
// 1 行 1 メッセージ。'{' で始まる行だけを JSON-RPC として扱い、それ以外の行は読み捨てる。
//   要求：{"id":1,"method":"system.info","params":{...}}
//   応答：{"id":1,"result":{...}} または {"id":1,"error":{"code":-32601,"message":"..."}}
// 1 行は 2048 バイトまで。超えた行は捨てて {"id":null,"error":{"code":-32001,...}} を返す（読み手は止まらない）。
// 本体のログは「[TAG] …」の普通の行で出る。PC は '{' で始まる行だけを応答として読む。
//
// メソッド：
//   system.info                     {name, version, uptime_ms, heap_free, heap_min,
//                                    model:{present, name, crc32}}   ペアリングコードは含めない
//   system.reboot {confirm:true}    再起動
//   model.begin {size, crc32}       機種定義の送り込みを始める（size は 1〜32768、crc32 は IEEE の 32 ビットの数）
//   model.chunk {offset, data}      data は定義のテキストの断片（JSON の文字列、768 バイト以下）。offset は順番どおり
//   model.commit                    検査して保存し、応答したあと再起動。誤りなら今の定義はそのまま
//   model.get                       {json, size, crc32}  保存してある定義の全体
//   model.erase {confirm:true}      機種定義と保存した状態（NVS の state・model_crc）を消して再起動
//   ac.get                          {state:{項目名:値...}, stats:{txOk, txErr, echoSame, echoDiff, echoMissing,
//                                    rxRemote, rxCommand, rxUnknown, nvsWrites}}
//   ac.set {項目名:値, ...}         状態を変えて送る（変化なしなら送らない）。範囲外などは applyChange の
//                                    code: message をそのまま誤りにする。応答は {state}
//   ac.send                         今の状態をもう一度送る。応答は {state}
//   ac.command {name}               定義の commands の 1 つを送る。応答は {sent:name}
//   ac.reset {confirm:true}         状態を既定（initialState）に戻して保存する（送らない）。応答は {state}
//   ac.*                            機種定義が無い（待ち）あいだは「no_model: …」の誤りを返す
//   ir.capture.start {timeout_s}    生の信号の取り込みを始める（timeout_s は 1〜3600、省略 600）。応答は {active:true}。
//                                    取り込み中は acctl が受信を読まない（状態を変えない・送らない・数えない）。
//                                    すでに取り込み中なら前のを終えて始め直す。待ち（機種定義なし）でも動く
//   ir.capture.stop                 取り込みを終える。応答は {active:false, count}（count はこの取り込みで通知した信号の数）
//   ir.raw.begin {count, carrier_hz} 生の信号の送り込みを始める（count は 1〜1024、carrier_hz は 30000〜60000）
//   ir.raw.chunk {offset, us:[...]} 区間（µs、mark から交互）の断片。offset は順番どおり、1 行 2048 バイト以内。応答は {received}
//   ir.raw.send                     受け取った信号を送る。応答は {sent:count}。送ったあと搬送波を元に戻す
//                                    （定義があれば定義の値、待ちなら 38000）。ir.* は待ちでも動く
//   誤りは「code: 説明」。ir.raw.* の code は bad_count・bad_carrier・bad_offset・overflow・no_upload・incomplete・too_long
//   matter.status                   {commissioned, connected, thread, role, parent_rssi, thread_lost, home_events,
//                                    subs:{active, established, terminated}, mac:{tx, tx_retry, tx_fail, tx_err_cca}}
//                                    ペアリングコードは含めない
//   matter.code                     {manual, qr}  手入力用の 11 桁と QR の文字列（MT:…）。コードを返すのはここだけ
//   matter.decommission {confirm:true}  状態を書き出し、応答したあと Matter の登録を消して再起動（Home から外れる）
//   matter.regen_code {confirm:true}    ペアリングコードを作り直し、応答したあと再起動（新しいコードは次の起動から）。
//                                    Matter に登録中は「commissioned: …」の誤り
//   device.erase_all {confirm:true} 状態・機種定義・Matter の登録を消し、応答したあと再起動。ペアリングコードは残す。
//                                    登録した温度計も外す（room.forget と同じ。外せなければ「erase_failed: …」で何も消さない）
//   matter.*・device.erase_all      Matter が動いていない（機種定義の待ち）あいだは「no_matter: …」の誤りを返し、
//                                    何も消さない（Matter の登録は動いている Matter からしか消せない）
//   room.get                       室温の今の値・出どころなど（温度計なしでも答える）
//   room.set {celsius}              室温を手で決める（固定値）
//   room.discover {seconds}         温度計（Matter でペアリング待ちの機器）の探索を始める
//   room.discovered                 見つかった機器の一覧（ペアリングコードは含めない）
//   room.commission {code, index}   見つかった index の機器を、温度計として登録し始める（コードは本体にだけ送る。ログ・応答に出さない）
//   room.commission_status          登録の進み具合（step など）。コードは含めない
//   room.sensor_status              温度計の購読の状態（登録済みか・購読できているか・最後の値・誤り）
//   room.forget {confirm:true}      温度計の登録を外す（Apple Home の登録・機種定義・状態は残す。再起動しない）
//   room.*                          温度計に関する誤りの頭: 「no_matter: …」Matter が動いていない（機種定義の待ち）、
//                                    「registered: …」すでに温度計を登録済み（先に room.forget）、
//                                    「busy: …」登録の途中、または本体が Home に登録されている途中で今はできない、
//                                    「forget_failed: …」room.forget で外しきれなかった
//   device.erase_all の誤りの頭: 「no_matter: …」「erase_failed: …」（温度計の登録を消せなかった）
// 通知（id なしの 1 行。PC の読み手は応答と区別して扱う）：
//   {"method":"ir.captured","params":{"seq":n,"us":[...],"truncated":bool}}   つないだ 1 つの信号ごと。us は mark から始まる µs。
//                                    seq は取り込みごとに 1 から。truncated は 2048 区間で切ったとき true
//   {"method":"ir.capture.ended","params":{"reason":"stopped"|"timeout"}}   取り込みが終わった。
//                                    stop・時間切れ・新しい start のほか、USB が抜けて 2 秒続いたときも終える（その通知は届かない）。
//                                    ポートを閉じただけでは分からない（HWCDC に DTR の知らせがない）ので、時間切れで終わる
#pragma once
#include <ArduinoJson.h>
#include <cstdint>

namespace rpc {

// 起動のときに、読み込めた機種定義（無ければ present=false）を知らせる。system.info が使う。
void setModelInfo(bool present, const char* name, uint32_t crc32);

// 通知 1 行を応答と同じ書き方（RPC_TX_DEADLINE_MS まで待って 512 バイトずつ）で書く。{"method":method,"params":params}。
// params のメモリが足りず組み立てられなかったときは、何も書かずログに出す
void notify(const char* method, JsonDocument& params);

// loop から呼ぶ。シリアルを読んで、1 行できるたびに handle を呼ぶ。
void poll();

void handle(const char* line);

}  // namespace rpc
