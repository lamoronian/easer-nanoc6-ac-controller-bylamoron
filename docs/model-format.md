# 定義ファイルの書き方

エアコンの赤外線（IR）リモコンの信号を、1 機種につき 1 つの定義ファイル（`model.yaml`）で表すための書き方です。定義ファイルから、状態、バイト列、波形のあいだを両方向に変換できます。実例には Daikin ARC469A19 の `models/daikin/arc469a19/model.yaml` を使います。

この文書で扱うのは、状態をまるごと送るリモコンです。押すたびに「温度＋1」のような差分だけを送るリモコンは対象外です（[対象外](#対象外)）。

## 1 機種のフォルダ

1 機種は 1 フォルダで、次の 3 つのファイルを置きます。

```text
models/<メーカー>/<リモコンの型番>/
  model.yaml     定義ファイル
  captures.txt   取得データ（リモコンから取得した信号）
  expect.txt     取得データの意味の期待値
```

`irdef check` は、この 3 つを突き合わせて、定義が取得データと 1 ビットも違わないことを確かめます（[irdef check の使い方](#irdef-check-の使い方)）。

## ビットの番号の数え方

ビットの番号は、フレームの先頭からの通し番号です。

```text
通し番号 = バイト番号 × 8 + バイト内の位置
バイト番号は 0 から、バイト内の位置は最下位ビットが 0、最上位ビットが 7
```

ARC469A19 のフレーム B のバイト 5（通し番号 40〜47）を例にします。

```text
バイト内の位置     7     6     5     4     3     2     1     0
通し番号          47    46    45    44    43    42    41    40
使い道          [-------- mode --------]  固定  [off_t] [on_t] [power]
                bit 44 から 4 ビット      0x08  bit 42  bit 41  bit 40
```

`off_t` は `off_timer` の `present_bit`、`on_t` は `on_timer` の `present_bit` です。

複数ビットの値は、値の最下位ビットを `bit` に置き、`width` ビット分だけ番号の大きい方へ続けます。バイトをまたいでもかまいません。`on_timer` は `bit: 80`、`width: 12` なので、バイト 10 の全 8 ビットと、バイト 11 の下位 4 ビットに入ります。

`01_power_on_1` のフレーム B は `11DA270000 39 34 00 A0 …` で始まります。バイト 5 は `0x39` で、`power` が 1、`mode`（上位 4 ビット）が 3（`cool`）です。バイト 6 は `0x34`（10 進数で 52）で、`temp` の換算 `scale: 2` から 26 ℃と読めます。

## model.yaml の構成

### 最上位のキー

| キー | 必須 | 意味 |
|---|---|---|
| `schema` | 必須 | 形式の版。`1` だけが使えます |
| `model` | 必須 | 機種名（例：`daikin-arc469a19`） |
| `meta` | 任意 | 見出し。メーカー、リモコンの型番、確かめたエアコンの型番、書いた人、確かめた日付など。キーは自由です |
| `labels` | 任意 | 機種独自の項目の表示名。`{ ja: 快眠, en: Sleep }` の形で書きます。`enum` の値の表示名は、キーを `項目名.値`（例：`mode.fan`）にして書きます |
| `timings` | 任意 | パルス間隔方式の時間。名前を付けて複数書けます |
| `frames` | 必須 | フレームの定義 |
| `state` | 必須 | 状態の信号の作り（どのフレームを、どの形式で送るか） |
| `commands` | 任意 | 状態を持たない短い信号 |
| `fields` | 必須 | 項目（状態の各値）の置き場所と表し方 |
| `rules` | 任意 | 操作の決まり |

ここにないキーを書くと、定義の読み込みで `unknown_key` になります。キー名は英語の小文字とアンダースコアで書きます。

### timings と protocol

信号の形は `protocol` に書きます。次の 2 つのうち、ちょうど 1 つを選びます。

- `library`：IRremoteESP8266 にある形式の名前（例：`DAIKIN312`）。送受信はライブラリに任せます。
- `timing`：`timings` に書いた名前。ライブラリにない形式のとき、パルス間隔方式の時間を書き、中核が自分で組み立てます。

`protocol` は `state` と、`commands` の各命令に書きます。ARC469A19 では、状態の信号はライブラリの `DAIKIN312` で送り、命令（8 バイト）はライブラリで読めないので `timings` の `daikin` で組み立てます。

```yaml
state:
  frames: [A, B]
  protocol: { library: DAIKIN312 }

commands:
  clean: { frame: C, protocol: { timing: daikin }, set: [ { byte: 5, value: 0x0C } ] }   # internal clean
  sign: { frame: C, protocol: { timing: daikin }, set: [ { byte: 5, value: 0x2B } ] }    # filter sign reset
```

`timings` の各キーは次のとおりです。時間の単位はマイクロ秒（µs）です。

| キー | 必須 | 意味 |
|---|---|---|
| `carrier_hz` | 必須 | 搬送波の周波数（Hz） |
| `header` | 必須 | ヘッダの `[mark, space]` |
| `bit_mark` | 必須 | ビットの mark |
| `zero_space` | 必須 | 0 のビットの space |
| `one_space` | 必須 | 1 のビットの space |
| `preamble` | 任意 | 前置き。mark と space を交互に並べた列 |
| `preamble_gap` | 任意 | 前置きとヘッダのあいだの間 |
| `frame_gap` | 任意 | フレームとフレームのあいだの間 |
| `bit_order` | 任意 | ビットの並び順。各バイトを下位ビット（bit 0）から送るなら `lsb`（省いたときの既定）、上位ビット（bit 7）から送るなら `msb`。組み立てと読み取りのどちらも同じ並び順で行います |

波形を読み取るときは、各間隔がここに書いた時間の ±25% に収まる必要があります。収まらないと `timing` になります。

### frames

フレームは名前を付けて並べます。ARC469A19 には、A（20 バイト）、B（19 バイト）、C（8 バイト）があります。

| キー | 必須 | 意味 |
|---|---|---|
| `length` | 必須 | フレームの長さ（バイト） |
| `checksum` | 任意 | 検査用のバイト。`type` は `sum8`（範囲のバイトの和の下位 8 ビット）か `xor8`（同じ範囲の排他的論理和）。`at` を省くと最後のバイトです。範囲は `from`・`to` で決めます |
| `fixed` | 任意 | 固定のバイトの列 |

`checksum` の各キーは次のとおりです。バイト番号はどれも 0 始まりです。

| キー | 必須 | 意味 |
|---|---|---|
| `type` | 必須 | `sum8` か `xor8` |
| `at` | 任意 | 検査用のバイトの位置。省くと最後のバイト。先頭などフレームの途中に置いてもかまいません |
| `from` | 任意 | 検査の範囲の最初のバイト（このバイトを含む）。省くと 0 |
| `to` | 任意 | 検査の範囲の最後のバイト（このバイトを含む）。省くと `at` の 1 つ前 |

`from` と `to` を省くと、先頭から `at` の直前まで、が範囲です。範囲は検査用のバイト自身を含められず、`0 <= from <= to < length` でなければなりません。外れると `bad_value` になります。たとえば長さ 8 のフレームで、バイト 2〜5 の排他的論理和をバイト 7 に置くには次のように書きます。

```yaml
  D:
    length: 8
    checksum: { type: xor8, at: 7, from: 2, to: 5 }
```

読み取りでの照合も、同じ範囲で行います。範囲の外のバイトは検査に関わりません。

`fixed` の各行は次のキーを持ちます。

| キー | 必須 | 意味 |
|---|---|---|
| `byte` | 必須 | バイト番号 |
| `value` | 必須 | 置く値 |
| `mask` | 任意 | 値を置くビットの範囲。省くと `0xFF`（全ビット） |
| `when` | 任意 | 条件。合うときだけ置きます（[when](#when)） |

`mask` を使うと、同じバイトの一部のビットだけを固定にできます。残りのビットは項目が使えます。読み取りでは、置くはずの固定のビットが合わないと、`fixed` の誤りになります。

フレーム B の `fixed` の一部です。バイト 6 と 7 は、`mode` が `auto` と `dry` のときだけ補正（offset）が入るため、`when` で場合分けしています。

```yaml
      # Byte 6 in auto/dry: 0xC0 | (offset * 2, 5-bit two's complement).
      - { byte: 6, value: 0xC0, mask: 0xE0, when: { mode: [auto, dry] } }
      # Byte 7: 0x80 marks the offset modes (auto/dry), 0x00 otherwise.
      - { byte: 7, value: 0x80, mask: 0x80, when: { mode: [auto, dry] } }
      - { byte: 7, value: 0x00, mask: 0x80, when: { mode: [cool, heat, fan] } }
      - { byte: 7, value: 0x00, mask: 0x7F }
```

命令用のフレーム C は、バイト 5 だけを命令ごとに変えます。`fixed` に書かないバイト 5 は、命令の `set` が置きます。

```yaml
  C:
    length: 8
    checksum: { type: sum8 }
    fixed:
      - { byte: 0, value: 0x11 }          # Daikin header
      - { byte: 1, value: 0xDA }
      - { byte: 2, value: 0x27 }
      - { byte: 3, value: 0x00 }
      - { byte: 4, value: 0x84 }          # command frame id
      - { byte: 6, value: 0x00 }          # byte 5 is the command code
```

### commands

命令は、状態を持たない短い信号です。`frame` のフレームの固定のバイトと検査用のバイトに、`set` の `{ byte, value }` を置いて作ります。読み取りでは、まず状態の信号として合うかを試し、合わなければ命令を順に試します。

| キー | 必須 | 意味 |
|---|---|---|
| `frame` | 必須 | 使うフレームの名前 |
| `protocol` | 必須 | 信号の形（`library` か `timing`） |
| `set` | 任意 | 置くバイトの列 `{ byte, value }` |

### fields

項目ごとに、置き場所と値の表し方を書きます。

| キー | 必須 | 意味 |
|---|---|---|
| `type` | 必須 | `bool`、`int`、`enum` のどれか |
| `frame` | 必須 | 置くフレームの名前 |
| `bit` | 必須 | 値の最下位ビットの通し番号 |
| `width` | `bool` 以外は必須 | ビット数。`bool` で省くと 1 |
| `scale` | 任意 | `int` の換算。ビットに入る値は、値 × `scale` です。省くと 1。1 以上の整数 |
| `signed` | 任意 | `true` にすると、`int` を 2 の補数の符号付きにします |
| `on`、`off` | 任意 | `bool` が真と偽のときにビットに入る値。省くと `on` が 1、`off` が 0 |
| `values` | `enum` は必須 | 名前と、ビットに入る値の対応表 |
| `min`、`max` | 任意 | `int` の下限と上限（換算前の値）。範囲外の値を組み立てると誤りです |
| `ranges` | 任意 | `mode` の値ごとの範囲 `[下限, 上限]`。ある場合は `min`、`max` より優先します |
| `present_bit` | 任意 | 値が設定されているかを表すビットの通し番号 |
| `absent` | 任意 | 未設定のとき、値のビットに入る生の値 |
| `when` | 任意 | 条件。合うときだけ、その項目を組み立て、読み取ります |
| `default` | 任意 | 項目の初めの値。`bool` は `true`／`false`、`enum` は `values` にある名前、`int` は換算前の整数（`min`、`max` があればその範囲内）。省くと、`bool` は `false`、`enum` は最初の値、`int` は 0 を `min`、`max` に収めた値 |

次のフレーム B の項目で、モードと、温度・補正の 2 つの置き方を見ます。`temp` と `offset` は、同じ `bit: 48` から始まります。`when` により、`mode` が `cool`、`heat`、`fan` のときは `temp`（8 ビット、値 × 2）、`auto`、`dry` のときは `offset`（下位 5 ビット、値 × 2 の 2 の補数）として使います。`heat` だけは `ranges` で 14〜30 ℃に上書きしています。

```yaml
fields:
  power: { type: bool, frame: B, bit: 40 }                      # B5 0x01
  mode:                                                         # B5 high nibble
    type: enum
    frame: B
    bit: 44
    width: 4
    values: { auto: 0, dry: 2, cool: 3, heat: 4, fan: 6 }       # fan = 空清 (air purify)
  temp:                                                         # B6 = temp * 2
    type: int
    frame: B
    bit: 48
    width: 8
    scale: 2
    when: { mode: [cool, heat, fan] }
    min: 18
    max: 32
    ranges: { heat: [14, 30] }
  offset:                                                       # B6 low 5 bits = offset * 2 (two's complement)
    type: int
    frame: B
    bit: 48
    width: 5
    scale: 2
    signed: true
    when: { mode: [auto, dry] }
    min: -5
    max: 5
```

`fan` と `swing` は、バイト 8 の上位と下位の 4 ビットです。`swing` は `bool` ですが、真のときにビットに入る値は 15（`on: 15`）です。`fan` の値の名前のうち、数字の `"1"` から `"5"` は、引用符で囲んで書いています。

```yaml
  fan:                                                          # B8 high nibble
    type: enum
    frame: B
    bit: 68
    width: 4
    values: { auto: 0xA, quiet: 0xB, "1": 3, "2": 4, "3": 5, "4": 6, "5": 7 }
  swing: { type: bool, frame: B, bit: 64, width: 4, on: 15 }   # B8 low nibble: 0xF = vertical swing
```

#### 必須の項目と名前

次の 4 つは必須です。ないと `missing_required` になります。

| 項目 | 型 |
|---|---|
| `power` | `bool` |
| `mode` | `enum` |
| `temp` | `int` |
| `fan` | `enum` |

`mode` の値の名前は、`auto`、`cool`、`heat`、`dry`、`fan` から選びます。これ以外の名前は `bad_mode_name` になります。ARC469A19 の「空清」（送風＋ストリーマ）は `fan` に当てています。

任意の共通項目は `swing`、`on_timer`、`off_timer` です。機種独自の項目は自由に足せます（例：`streamer`、`kazenaisu`、`odekake`、`kaimin`、`offset`）。表示名は `labels` に書きます。

#### when

`when` は `{ 項目名: [値, ...] }` の形です。複数の項目を書いたときは、すべての条件を満たすときだけ、その項目や固定のバイトを使います。値には、`enum` なら名前、`bool` なら `true` か `false`、`int` なら数を書きます。

- 組み立てでは、条件を満たさない項目は書きません。
- 読み取りでは、条件を満たさない項目は状態に含めません。

項目の条件が互いを参照して循環すると、`when_cycle` になります。

#### タイマー（present_bit と absent）

`present_bit` は、値が設定されているかを別のビットで表す項目に使います。次のように動きます。

- 組み立てでは、値が 0 以外なら `present_bit` を 1 にして、値を書きます。0 なら `present_bit` を 0 にします。このとき `absent` があれば、その生の値を値のビットに書きます。`absent` がなければ、値のビットには何も書きません。
- 読み取りでは、`present_bit` が 0 なら値は 0 です。

ARC469A19 のタイマーは、`on_timer` と `kaimin`（快眠）が同じ 12 ビットを共有し、同時には使えません。それぞれ別のフラグ（`present_bit`）を持ちます。`off_timer` は別のビットです。

```yaml
  # B10 + low nibble of B11 hold either the on timer or kaimin (both in minutes), never both
  # (rule 'exclusive' below). Each has its own flag: B5 0x02 for the on timer, B16 0x20 for kaimin.
  # The on timer owns the bits when its flag is set; otherwise kaimin writes them, and with
  # neither set they hold 0x600 (not set). Kaimin carries the 'absent' value and the 'when' so
  # that on_timer stays in the decoded state (as 0) while kaimin is on, as expect.txt requires.
  on_timer:                                                     # minutes
    type: int
    frame: B
    bit: 80
    width: 12
    min: 0
    max: 720
    present_bit: 41                                             # B5 0x02
  kaimin:                                                       # hours; written as minutes
    type: int
    frame: B
    bit: 80
    width: 12
    scale: 60
    min: 0
    max: 9
    present_bit: 133                                            # B16 0x20
    absent: 1536                                                # 0x600 = not set
    when: { on_timer: [0] }
  off_timer:                                                    # minutes; high nibble of B11 + B12
    type: int
    frame: B
    bit: 92
    width: 12
    min: 0
    max: 540
    present_bit: 42                                             # B5 0x04
    absent: 1536                                                # 0x600 = not set
```

この定義の読み方です。

- `on_timer` は `present_bit: 41` だけを持ち、`absent` を持ちません。0 のときは、値のビット（`bit: 80`）に何も書きません。
- `kaimin` は `absent: 1536`（`0x600`）を持ち、`when: { on_timer: [0] }` が付いています。`on_timer` が 0 のときだけ状態に含まれ、そのとき値のビットを書きます。`kaimin` も 0 なら、値のビットは `0x600`（未設定）になります。
- `on_timer` が 0 以外のときは、`kaimin` の `when` を満たしません。`kaimin` は書かれず、値のビットは `on_timer` の値になります。
- `kaimin` は時間（0〜9）で持ち、`scale: 60` により分に直して書きます。

同じビットを複数の項目が使える条件は、読み込みで確かめます。条件が重ならない（同じ項目について、共通の値がない）ときと、`present_bit` を持つ項目が `absent` なしで、もう一方の条件が「その項目は 0」を求めるときだけ、重なっても誤りになりません。上の `on_timer` と `kaimin` は、この後者に当たります。それ以外の重なりは `overlap` になります。

### rules

決まりは、次の 2 種類のどちらかです。

| 形 | 意味 |
|---|---|
| `{ when: {...}, set: {...} }` | 利用者が `when` に書かれた項目のどれかを、前の状態と違う値に変え、`when` が合ったとき、`set` の項目をその値にします |
| `{ exclusive: [項目, ...] }` | 並べた項目のうち、2 つ以上が 0 以外だと誤りです（`exclusive`） |

決まりを当てはめるのは、利用者が項目を変えたとき（組み立ての前）だけです。受信した信号を読み取るときは当てはめません。元のリモコンが送ってきた状態を、そのまま受け取るためです。前と同じ値を送り直しても、決まりは当てはまりません。たとえば、おでかけが入ったままの状態を丸ごと送り直し、温度だけを変えたときは、温度が `set` の値に戻りません。決まりは並んだ順に当てはめ、後ろの決まりは、前の決まりが `set` で置いた値を見て判定します。ただし、「変えたかどうか」は、前の状態と利用者の変更だけで決めます。

範囲（`min`、`max`、`ranges`）は、決まりを当てはめたあとの `mode` に合わせて確かめます。確かめるのは、その項目自身の `when` が合うときだけです。利用者が変更に明示した `int` の値が範囲の外にあると、`out_of_range` の誤りになります。それ以外の `int` の値（`set` が置いた値と、前の状態から引き継いだ値）が範囲の外にあるときは、誤りにせず、範囲の端の値に収めます。たとえば、暖房（`heat`）の範囲が 14〜30 のとき、おでかけの `set` が置いた 32 は 30 になります。冷房（`cool`）の 32 から暖房に変えたときも、30 になります。

```yaml
rules:
  - { when: { odekake: true }, set: { temp: 32, fan: auto, swing: false } }
  - { when: { kazenaisu: true }, set: { fan: auto, swing: false } }
  - { exclusive: [kaimin, on_timer] }
```

1 行目は、おでかけ（`odekake`）を入れたら、温度を 32℃、風量を自動、スイングを切にします。3 行目は、快眠と入タイマーを同時に 0 以外にできないことを表します。

## 取得データと期待値

### captures.txt

1 行が 1 件の取得データで、`名前|フレームのバイト列|間隔の列` の形です。空の行と、`#` で始まる行は読み飛ばします。`captures.txt` と `expect.txt` は UTF-8 で保存します（BOM 付きでもかまいません。UTF-16 は読めません）。

- 名前：期待値の行から指すための名前です。
- フレームのバイト列：16 進数で、フレームごとに `;` で区切ります。大文字でも小文字でもかまいません。
- 間隔の列：マイクロ秒の数をコンマで区切って並べます。最初の数は mark です。

状態の信号の例（`01_power_on_1`、間隔の列は省略）と、命令の信号の例（`46_clean_on`）です。

```text
01_power_on_1|11DA27000100000008000000000000000000001B;11DA270000393400A0000006600000C19000D6|442,430,442,428,…
46_clean_on|11DA2700840C00A2|…
```

### expect.txt

取得データの意味の期待値です。取得データを見て人が書きます。1 行が 1 件で、`名前|項目=値 項目=値 …` の形です。空の行と、`#` で始まる行は読み飛ばします。

- 名前は、`captures.txt` にある名前です。ない名前を書くと、誤りになります。
- 書いた項目だけを比べます。書かなかった項目は比べません。
- 真偽の項目は `1` か `0` で書きます（`true` と `false` も使えます）。`enum` の項目は名前、`int` の項目は数で書きます。
- 命令の信号は `cmd=<命令の名前>` と書きます。
- 書いた項目が、読み取った状態にないと、合いません。たとえば `auto` モードの状態には `temp` がありません（`temp` の `when` が `cool`、`heat`、`fan` のため）。`auto` モードでは `offset` を書きます。

```text
01_power_on_1|power=1 mode=cool temp=26 fan=auto swing=0 on_timer=0 off_timer=0 kaimin=0 odekake=0 streamer=1 kazenaisu=0
06_mode_3|power=1 mode=auto offset=0
46_clean_on|cmd=clean
```

## irdef check の使い方

`irdef` は、定義ファイルを取得データと照らし合わせる Rust のコマンドラインの道具です。コマンドは 3 つです。

| コマンド | 働き |
|---|---|
| `irdef convert <model.yaml>` | YAML を JSON に直して表示します |
| `irdef check <モデルのフォルダ>` | 1 機種を確かめます |
| `irdef check-all <models のフォルダ>` | 下にあるすべての `model.yaml` を確かめます |

ビルドには C++ のコンパイラが必要です。Windows では clang-cl を使います。環境変数 `CXX`（または `CXX_x86_64_pc_windows_msvc`）で指定したコンパイラ、`PATH` にある `clang-cl.exe`、標準の場所 `C:/Program Files/LLVM/bin/clang-cl.exe` の順で探し、見つからないとビルドは失敗します。詳しくは `crates/irdef/build.rs` を見てください。

リポジトリの最上位のフォルダで、次のように実行します。

```text
cargo run --manifest-path tools/irdef/Cargo.toml -- check models/daikin/arc469a19
```

すべての機種をまとめて確かめるときは次のとおりです。

```text
cargo run --manifest-path tools/irdef/Cargo.toml -- check-all models
```

### 出力の読み方

合格したときの出力です（途中の行は省略）。

```text
model daikin-arc469a19
capture               wave  rebuild rewave expect
01_power_on_1         ok    ok      ok     ok
02_power_off          ok    ok      ok     ok
03_power_on_2         ok    ok      ok     -
…
75_psel_stop          ok    ok      ok     ok
PASS daikin-arc469a19 captures=73 expect=56
```

表は、取得データ 1 件につき 1 行です。列は次の確認の結果です。

| 列 | 確かめること |
|---|---|
| `wave` | 取得データの波形を読み取ったバイト列が、取得データのバイト列と同じ |
| `rebuild` | バイト列を状態（命令なら命令の名前）に直し、組み立て直したバイト列が、元と同じ |
| `rewave` | バイト列から波形を作り、読み取り直したバイト列が、元と同じ |
| `expect` | 状態が `expect.txt` に書いた項目の値と合う |

各セルは `ok`、`FAIL`、`-` のどれかです。`-` は、その取得データの行が `expect.txt` になく、比べなかったことを表します（`expect` 列だけに現れます）。

失敗があると、表のあとに、失敗したセルごとに 1 行の説明が表示されます。形は `  <取得データの名前>: <列>: <説明>` です。`expect.txt` の項目が合わない例です。

```text
02_power_off          ok    ok      ok     FAIL
…
  02_power_off: expect: temp: expected 27, got 26; nosuch: expected 1, but the state has no such item
FAIL daikin-arc469a19 1 failures
```

取得データ 1 件に属さない誤りは、`  definition: <コード>: <説明>` のような行で表示されます。定義ファイルに誤りがあると、取得データの確認には進まず、表は表示されません。

```text
model daikin-arc469a19
  definition: unknown_key: unknown key 'scal' in field 'temp'
FAIL daikin-arc469a19 1 failures
```

最後の行は、全部合ったときが `PASS <モデル名> captures=<取得データの数> expect=<expect.txt の有効な行の数>`、1 つでも違ったときが `FAIL <モデル名> <n> failures` です。`expect.txt` の有効な行は、空の行と `#` で始まる行を除いた行です。`n` は、失敗したセルと、取得データに属さない誤りの数の合計です。終了コードは、すべて合えば 0、1 件でも違えば 1 です。

`check-all` は、機種ごとにこの出力を空行で区切って並べ、最後に `<機種の数> models, <失敗した機種の数> failed` を表示します。

### 誤りのコード

説明の先頭にあるコードで、原因を絞れます。

定義ファイルを読み込むときの誤りです。

| コード | 意味 |
|---|---|
| `unknown_key` | 書けないキーがある（誤字が多い） |
| `missing_key` | 必須のキーがない（例：`int` や `enum` の `width`） |
| `missing_required` | `power`、`mode`、`temp`、`fan` のいずれかがない |
| `bad_mode_name` | `mode` の値の名前が `auto`、`cool`、`heat`、`dry`、`fan` 以外 |
| `bad_type` | 値の型が違う（例：数のところに文字列） |
| `bad_value` | 値が使えない（例：`values` が空、`values` の値が `width` に収まらない、`protocol` に `library` と `timing` の両方がある、`ranges` が `[下限, 上限]` でない、`checksum` の `from`・`to` がフレームの外・逆順・検査用のバイトを含む） |
| `when_cycle` | `when` の条件が項目のあいだで循環している |
| `unknown_field` | `when` や `rules` が、存在しない項目を指している |
| `unknown_frame` | 存在しないフレームを指している |
| `unknown_timing` | `protocol` の `timing` が、`timings` にない |
| `out_of_frame` | `byte`、`bit`、`present_bit`、`at` が、フレームの長さの外にある |
| `overlap` | ビットが重なっている。項目どうし、項目と固定のバイト、検査用のバイトとのあいだで起こります |

状態を組み立てるとき、または読み取るときの誤りです。

| コード | 意味 |
|---|---|
| `out_of_range` | 値が `min`、`max`、`ranges` の外、または `width` のビットに収まらない。読み込みでは、`int` の `default` が `min`、`max` の外のときにも起こります |
| `exclusive` | `exclusive` の決まりに反して、2 つ以上が 0 以外 |
| `checksum` | 検査用のバイトが合わない |
| `fixed` | 固定のビットが合わない |
| `length` | フレームの数や長さが、定義と違う |
| `timing` | 波形の間隔が、定義の時間の ±25% に収まらない |
| `bad_value` | 読み取った値が、`bool` の `on`・`off` や `enum` の `values` にない |
| `scale` | 読み取った値が `scale` の倍数でない |

## 対象外

この版が扱わないものです。

- 押すたびに「温度＋1」のような差分だけを送るリモコン。状態をまるごと送るリモコンだけを扱います。
- 定義ファイルで書き表せない変わった機種。
- `sum8` と `xor8` 以外の検査用のバイトの計算方法。この版は扱いません。