# 寄稿の仕方

このリポジトリは [PolyForm Strict License 1.0.0](LICENSE) で公開しています。このライセンスは変更と配布を認めていませんが、作者は寄稿のために次のことを個別に許可します。

- GitHub 上でこのリポジトリを fork し、寄稿のために変更して Pull Request を送ること。

自分の使用のための手元での変更については、[README.md](README.md) の「ライセンス」を見てください。それ以外の変更や配布には、作者の許可が必要です。Issue で連絡してください。

## 寄稿したものの扱い

Pull Request を送ると、その内容をこのリポジトリのライセンス（PolyForm Strict License 1.0.0）のもとで公開することに同意したものとみなします。

## 機種定義を足す

1. 機種のフォルダ `models/<メーカー>/<リモコンの型番>/` を作り、次の 3 つのファイルを置きます。書き方は [docs/model-format.md](docs/model-format.md) にあります。
   - `model.yaml`：定義ファイル
   - `captures.txt`：リモコンから取り込んだ信号
   - `expect.txt`：取り込んだ信号の意味の期待値
2. PC アプリの「定義づくり」を使うと、信号の取り込みからこの 3 つのファイルの保存までを画面で進められます。
3. 定義が取り込んだ信号と合っていることを検査します。

   ```powershell
   cargo run --manifest-path tools/irdef/Cargo.toml -- check models/<メーカー>/<リモコンの型番>
   ```

4. Pull Request の説明に、次のことを書いてください。
   - エアコンとリモコンの型番
   - 実機で確かめた操作（電源、モード、温度、風量など）と、確かめていない操作
