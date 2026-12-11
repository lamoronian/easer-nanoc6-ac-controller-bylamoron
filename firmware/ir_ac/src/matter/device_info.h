// device_info.h — Home に見せる製造元・モデルの名前（Basic Information の VendorName・ProductName）
//
// ビルド済みの Matter ライブラリは製造元「TEST_VENDOR」・モデル「TEST_PRODUCT」で作られている（工場データなし）。
// いまの情報の出どころ（DeviceInstanceInfoProvider）を包み、この 2 つだけを build_config.h の名前に差し替える。
// ベンダー ID・製品 ID（試験用の 0xFFF1／0x8000）やシリアル番号などは元のまま。D-026
#pragma once

namespace devinfo {

void install();  // Matter.begin() のあと、CHIP の排他の中で呼ぶ

}  // namespace devinfo
