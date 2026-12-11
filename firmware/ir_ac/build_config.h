// build_config.h — 版と調整値
#pragma once

#include <stddef.h>
#include <stdint.h>

#define FW_NAME "ir-ac-remote"
#define FW_VERSION "0.2.0"

constexpr size_t USB_TX_BUFFER = 4096;       // USB の送信バッファ（バイト）
constexpr size_t USB_RX_BUFFER = 4096;       // USB の受信バッファ（バイト）。既定の 256 では 1 行（最大 2048）が欠ける
constexpr uint32_t USB_TX_TIMEOUT_MS = 0;    // 起動後は送信バッファが空くのを待たない（満杯なら捨てる）
constexpr uint32_t BOOT_LOG_DELAY_MS = 1500; // 起動情報を出す前に待つ時間
constexpr uint32_t RPC_TX_DEADLINE_MS = 3000; // JSON-RPC の応答 1 行を書き切るまで待つ時間の上限（超えたら諦めてログに出す）
constexpr uint32_t HEARTBEAT_MS = 60000;     // 生存の行の間隔

constexpr int IR_RX_GPIO = 1;  // Unit IR の受光部（Grove G1）
constexpr int IR_TX_GPIO = 2;  // Unit IR の送信 LED（Grove G2）
constexpr int BLUE_LED_GPIO = 7;          // 本体の青 LED（G7）
constexpr bool LED_ACTIVE_HIGH = true;    // v1 で確認
constexpr int BUTTON_GPIO = 9;            // 本体のボタン（G9）
constexpr bool BUTTON_ACTIVE_LOW = true;  // v1 で確認

// Matter で見せる名前（D-026）
#define MATTER_VENDOR_NAME "lamoron"        // 製造元（仮の値。Basic Information の VendorName）
#define MATTER_PRODUCT_NAME "Easer NanoC6 AC Controller"               // モデル（仮の値。ProductName、32 文字まで）
#define ROOM_FABRIC_LABEL "Easer NanoC6 AC Controller"  // 温度計の「接続済みのサービス」に出す、自分のファブリックの名前（仮の値。32 文字まで）

// 生の信号の取り込み（ir.capture.*）
constexpr uint32_t CAPTURE_JOIN_GAP_MS = 300;     // 受信の間がこれ以内なら 1 つの信号につなぐ
constexpr size_t CAPTURE_MAX_INTERVALS = 2048;    // つないだ 1 つの信号の区間の上限（通知 1 行の大きさと一時メモリを抑える）
constexpr size_t CAPTURE_MIN_INTERVALS = 4;       // これより短い受信は雑音として捨てる
constexpr uint32_t CAPTURE_TIMEOUT_DEFAULT_S = 600;
constexpr uint32_t CAPTURE_TIMEOUT_MAX_S = 3600;
constexpr uint32_t CAPTURE_UNPLUG_MS = 2000;      // USB が抜けた状態がこれだけ続いたら取り込みを終える
constexpr uint32_t RAW_CARRIER_DEFAULT_HZ = 38000; // 機種定義が無い（待ち）ときの搬送波
