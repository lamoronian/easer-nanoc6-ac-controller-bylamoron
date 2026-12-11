# Easer NanoC6 AC Controller

M5NanoC6 と赤外線ユニット（Unit IR）で、エアコンを Apple Home から操作するためのファームと PC アプリです。エアコンのリモコンの信号は、機種ごとの定義ファイルに書きます。

**このプロジェクトはテスト段階です。** 下の「確認している範囲」に挙げた組み合わせ以外では、動作を確かめていません。

English: [README.en.md](README.en.md)

## できること

- M5NanoC6 が Matter の「ルームエアコン」として Apple Home に表示され、Home から電源・モード・温度・風量を操作できます。
- 機種の違いは定義ファイル（`models/<メーカー>/<機種>/model.yaml`）で吸収します。最初の定義は `models/daikin/arc469a19` です。
- PC アプリ（Windows）から、ファームの書き込み、機種の選択と Apple Home への登録、操作、室温の確認と温度計の登録、ログの確認ができます。
- 定義の無いリモコンは、アプリの「定義づくり」で信号を取り込み、新しい定義を作れます。
- Matter の温度計を登録すると、その値を室温として Apple Home に表示します。登録するまでは 25℃ の固定値を表示します。

## 確認している範囲

作者の手元で動作を確認したのは、次の組み合わせです。

- 本体：M5NanoC6 と Unit IR
- エアコン：リモコン ARC469A19 で操作するダイキンのエアコン
- 登録先：Apple Home
- 温度計：IKEA TIMMERFLOTTE

次の点は、実機ではまだ確かめていません。

- アプリの「室温」で温度計の登録を外す操作

## 使う前に知っておくこと

- Apple Home では、認証されていないアクセサリとして表示されます。
- アプリの「書き込み」で「初めて書き込む」を選ぶと、Matter の登録と温度計の登録が消え、ペアリングコードも変わります。先に Apple Home からアクセサリを削除し、書き込みの後に新しいコードで登録し直してください。「更新」はこのファームが動いている本体でだけ使え、登録とコードを残します。
- 別の機種の定義を送る前に、Apple Home からアクセサリを削除してください。削除しないと、Home に前の機種のアクセサリが残ります。
- USB のポートは、同時に 1 つのプログラムしか開けません。コマンドラインの `irdef device` や `tools\build.ps1 monitor` を使う前に、アプリを閉じるか「切断」を押してください。

## インストール

Windows 用のインストーラーを [Releases](https://github.com/lamoronian/easer-nanoc6-ac-controller-bylamoron/releases) に置いています。インストーラーにはファームが同梱されているので、アプリの「書き込み」から本体に書き込めます。

インストーラーには署名がありません。そのため、実行するときに Windows が「発行元を確認できない」という警告を表示することがあります。

## 必要なもの

- M5NanoC6 と Unit IR（Unit IR は Grove のポートにつなぎます）
- Windows の PC
- ビルドする場合：
  - Rust（stable）
  - Node.js 20 以降と npm
  - Visual Studio の C++ ビルドツールと WebView2 ランタイム
  - LLVM（`clang-cl`、`clang++`。定義の検査とテストで使います）
  - arduino-cli と ESP32 Arduino コア 3.3.12（ファームのビルドで使います）

## ファームのビルドと書き込み

`arduino-cli.exe` はリポジトリに含めていません。[arduino-cli](https://arduino.github.io/arduino-cli/) を入手して `tools\bin\arduino-cli.exe` に置き、ESP32 Arduino コア 3.3.12 を入れてください。

```powershell
tools\bin\arduino-cli.exe core install esp32:esp32@3.3.12 --additional-urls https://espressif.github.io/arduino-esp32/package_esp32_index.json
```

リポジトリの最上位で、次のコマンドを使います。

| コマンド | 内容 |
|---|---|
| `tools\build.ps1 compile` | `firmware/ir_ac` をコンパイルします。 |
| `tools\build.ps1 upload -Port COM3` | 直前のビルドを書き込みます（フラッシュは消しません）。 |
| `tools\build.ps1 flash -Port COM3` | `compile` の後に `upload` を実行します。 |
| `tools\build.ps1 monitor -Port COM3` | シリアルモニタを開きます（本体がリセットされないよう、DTR と RTS は Low のままにします）。 |
| `tools\build.ps1 ports` | つながっているポートを一覧にします。 |
| `tools\build.ps1 erase -Port COM3` | フラッシュ全体を消します。Matter の登録、Thread のデータ、保存した状態も消えます。確認のため `ERASE` の入力を求めます。 |

`COM3` は例です。本体がつながっているポートに置き換えてください。

ファームの Arduino に依存しない部分のテストは `tools\test_firmware.ps1`、中核のテストは `tools\test_core.ps1` で実行します（どちらも LLVM の `clang++` が必要です）。

## アプリのビルド

アプリ（`app/`）は、Next.js の画面を Tauri 2 で包んだものです。リポジトリの最上位から始めます。

1. 画面の部品を入れます。

   ```powershell
   cd app
   npm ci
   cd ..
   ```

2. ファームをコンパイルし、アプリに同梱する形に写します。`tools\bundle_firmware.ps1` は書き込み用の 4 つのファイルと `manifest.json` を `app/src-tauri/firmware/` に写します。

   ```powershell
   tools\build.ps1 compile
   tools\bundle_firmware.ps1
   ```

3. アプリをビルドします。

   ```powershell
   cd app
   npm run tauri build
   ```

   Windows では `target/release/bundle/nsis/` にインストーラーができます。

テストと検査：

| コマンド | 内容 |
|---|---|
| `cargo test --workspace`（最上位） | ライブラリ、CLI、アプリの Rust 側のテストを実行します（シリアルポートは開きません）。 |
| `npm run typecheck`（`app/`） | 画面の型を検査します。 |
| `npm run check:i18n`（`app/`） | 日本語と英語の文言のキーがそろっているかを検査します。 |

## 機種定義の書き方と検査

定義ファイルの書き方は [docs/model-format.md](docs/model-format.md) にあります。定義を取り込んだ信号と照らして検査するには、次を実行します。

```powershell
cargo run --manifest-path tools/irdef/Cargo.toml -- check models/daikin/arc469a19
cargo run --manifest-path tools/irdef/Cargo.toml -- check-all models
```

コマンドラインから本体を扱う `irdef device` の使い方は、[README.en.md](README.en.md) の「Talking to the device」にあります。

## ライセンス

このリポジトリのコードと文書は [PolyForm Strict License 1.0.0](LICENSE) で公開しています。要点は次のとおりです。正確な条件は LICENSE の本文に従います。

- 営利を目的としない使用（個人的な使用や、営利でない団体での使用など）に限って使えます。
- 配布（再配布）はできません。
- 変更や、これをもとにした新しい作品の作成はできません。

ただし、作者は次のことを個別に許可します。

- 営利を目的としない自分の使用のために、手元で変更すること（自分のエアコンの機種に合わせて直すなど）。変更したものを配布することはできません。
- このリポジトリへ寄稿するために、GitHub 上で fork し、変更して Pull Request を送ること。寄稿の仕方は [CONTRIBUTING.md](CONTRIBUTING.md) にあります。

IRremoteESP8266（LGPL-2.1）を組み込んだファームについては、自分の使用のための変更と、その変更をデバッグするためのリバースエンジニアリングを認めます。

これ以外の変更や配布には、作者の許可が必要です。Issue で連絡してください。

### 同梱している部品のライセンス

同梱している部品は、それぞれのライセンスのままです。

| 部品 | 場所 | ライセンス |
|---|---|---|
| IRremoteESP8266 | `core/third_party/IRremoteESP8266` | LGPL-2.1 |
| ArduinoJson | `core/third_party/ArduinoJson` | MIT |
| M5Stack のハードウェアの形状データ | `third_party/m5stack-hardware` | MIT |
| Noto Sans JP、Noto Sans Mono | `app/src/styles/fonts` | SIL Open Font License |
