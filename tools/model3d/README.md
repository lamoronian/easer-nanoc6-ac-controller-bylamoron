# 3D の模型（glb）の作り方

アプリの 3D 表示で使う `app/public/models/nanoc6-unit-ir.glb` を、M5Stack 公式の外形の STL から Blender で作る手順書です。できた glb はリポジトリに入れてあるので、アプリのビルドに Blender は要りません。STL や手順書を変えた時だけ作り直します。

## 元のデータ

- `third_party/m5stack-hardware/NanoC6.stl`、`third_party/m5stack-hardware/Unit_IR.stl`
- 出どころ：<https://github.com/m5stack/M5_Hardware> のコミット `58c395cc375090179de89389dbd74b2b558e4f3c`（詳しくは `third_party/m5stack-hardware/SOURCE.md`）
- ライセンス：MIT、Copyright (c) 2021 M5Stack。全文は `third_party/m5stack-hardware/LICENSE` にあり、アプリに同梱する写しは `app/public/licenses/M5Stack-M5_Hardware-MIT.txt` です。glb はこの STL から作った派生物です。

## 作り直す手順

使った Blender は 5.1.0 です。リポジトリの一番上のフォルダで、画面なしで動かします。

```
"C:\Program Files\Blender Foundation\Blender 5.1\blender.exe" -b -P tools/model3d/build.py -- --out app/public/models/nanoc6-unit-ir.glb
```

`--previews <フォルダ>` を足すと、確かめ用の画像を 3 枚（斜め前、真上、USB-C の端）書き出します。画像はリポジトリに入れません。

できた glb は次で確かめます。問題があれば内容を表示し、終了コード 1 で止まります。

```
node tools/model3d/check_glb.mjs app/public/models/nanoc6-unit-ir.glb
node --test tools/model3d/*.test.mjs
```

同じ STL と手順書からは、毎回同じ glb ができます。

## 手順書が行うこと

1. STL を読み込む（`bpy.ops.wm.stl_import`。単位は mm、Z が上）。
2. `bpy.ops.mesh.separate(type='LOOSE')` で離れた部分ごとに分け、囲む箱の位置で組み上がった状態の殻を選ぶ。STL には分解した殻の写しも入っているので、それは使わない。
3. 部品に分けて色を付ける（下の表）。
4. 1 単位 = 10 mm に縮め、中心を原点に置き、向きを合わせる（下の「glb の決まり」）。
5. 1 MB の上限に対して 700 KiB を超える時だけ、STL から来た形の面を減らす。今は超えないので、STL の面をすべて残している（約 245 KB）。
6. glb に書き出す（画像の貼り込みなし、Draco の圧縮なし）。

| 節点 | 出どころ | 色 | 作り方 |
|---|---|---|---|
| `nanoc6_body` | STL | `#E9E9E6`（白に近い灰） | ふたと台の 2 つの殻。ボタンを切り抜いた残り |
| `nanoc6_button` | STL | `#3C3F44`（濃い灰） | ふたの C 字の切れ込みで囲まれた板。付け根で切り離す |
| `nanoc6_led` | 小さな形 | `#D3DADF`（明るい灰） | ボタンの細い穴を埋める棒 |
| `nanoc6_grove` | 小さな形 | `#F7F7F4`（白） | ふたのない台の端に置く Grove の口（開口は +X） |
| `nanoc6_usb` | 小さな形 | `#9AA0A8`（金属の灰） | ふたの端の開口の奥に置く USB-C の口 |
| `unit_ir_body` | STL | `#F2C14E`（黄） | 組み上がった殻 |
| `unit_ir_window` | 小さな形 | `#2B2D31`（濃い煙色） | 上面の 2 つの穴（送信と受信）を埋める円板 |
| `unit_ir_grove` | 小さな形 | `#F7F7F4`（白） | 殻の切り欠きに置く Grove の口（開口は −X） |

STL は殻だけで、中の部品（USB-C、Grove の口、LED、赤外線の部品）は入っていません。そのため、これらは殻の開口の位置と大きさを測り、その場所に小さな形を置いています。測った値は `build.py` の先頭に、STL の座標（mm）で書いてあります。

## glb の決まり

アプリの 3D 表示（`app/src/components/DeviceModel3D.tsx`）は、この決まりを前提にします。`check_glb.mjs` が確かめます。

- シーンの一番上に `nanoc6` と `unit_ir` がある。
- `nanoc6` の下に `nanoc6_body`、`nanoc6_button`、`nanoc6_led`、`nanoc6_grove`、`nanoc6_usb` がある。
- `unit_ir` の下に `unit_ir_body`、`unit_ir_window`、`unit_ir_grove` がある。
- 1 単位 = 10 mm、Y が上。
- `nanoc6` は原点が中心で、長い辺が X。USB-C が −X、Grove が +X、ボタンと LED が +Y。
- `unit_ir` は自分の原点が中心で、Grove の口が −X。置く場所はアプリが決める。
- 各部品の原点は、その部品を囲む箱の中心にある（アプリが部品をその場で拡大できるように）。
- 部品ごとにマテリアルを 1 つ持ち、色はマテリアルの基本色だけ。画像、テクスチャ、Draco は使わない。
- ファイルは 1 048 576 バイト以下。
