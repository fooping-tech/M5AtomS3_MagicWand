# M5AtomS3 Magic Wand — Zephyr Magic Wand for M5Stack AtomS3

<p align="center">
  <img src="docs/img/demo_circle.jpg" width="30%" alt="CIRCLE 97%">
  <img src="docs/img/demo_eight.jpg" width="30%" alt="EIGHT 94%">
  <img src="docs/img/demo_minus.jpg" width="30%" alt="MINUS 100%">
</p>

- 紹介ページ: https://fooping-tech.github.io/M5AtomS3_MagicWand/
- 初学者向け解説スライド: https://fooping-tech.github.io/M5AtomS3_MagicWand/slides/

[Spresense_6dof_add_on](https://github.com/fooping-tech/Spresense_6dof_add_on) の
「魔法の杖」(IMU → Madgwick → 28x28 軌跡画像 → CNN) を、M5Stack **AtomS3**
(ESP32-S3, PSRAM なし, MPU6886, 128x128 LCD) 上の **Zephyr RTOS v4.4.2** に移植したものです。
Arduino / M5Unified は使っていません。CNN の構造は元のままで、公開 `model.nnb` (2 クラス) の移植を検証したあと、
実機で集めたデータで 4 クラス (EIGHT / CIRCLE / MINUS / NON) に再学習したモデルを使っています (下記「モデル」)。

## 構成

```
west.yml                 Zephyr v4.4.2 固定 + 必要モジュールのみ (hal_espressif, mbedtls, tf-psa-crypto, nnabla-c-runtime)
prj.conf / Kconfig       アプリ設定 (周期, スタック, バックエンド, BLE)
overlay-ble.conf         BLE GATT 有効化
overlay-nnablart.conf    方式C (NNabla C Runtime) 評価ビルド
boards/*.overlay         MPU6886 ノードを本プロジェクトのドライバに切替, レンジ/ODR/DLPF/軸
drivers/sensor/mpu6886/  MPU6886 Sensor API ドライバ
dts/bindings/            invensense,mpu6886 バインディング
src/imu/                 センサスレッド (100 ms, ジャイロバイアス, Madgwick)
src/ahrs/                Madgwick (ハード非依存, クリーンルーム実装)
src/canvas/              28x28 軌跡キャンバス (240x240 仮想座標, 元実装とビット一致)
src/inference/           CNN (方式A ネイティブC), 推論スレッド, セルフテスト, 方式C ラッパ
src/display/             LCD 表示 (Display API, 4KB ストリップ)
src/event/               ボタン (短押し/長押し/ダブル), シリアルコマンド, 診断
src/datalog/             データ収集 (IMU リングバッファ, シリアル送信)
src/communication/       BLE GATT (Kconfig で有効化)
models/                  original/model.nnb, converted/ (C 配列, TFLite, JSON)
tests/                   golden データ, PC 用 C テスト, Python テスト
tools/                   NNB 解析・変換, 参照推論, シミュレータ, データ収集, ベンチ, ソーク試験
scripts/                 環境/ビルド/書込/モニタ/PC テスト
docs/                    設計・解析・レポート
```

ハード非依存部 (Madgwick, キャンバス, CNN, ボタン状態機械) は Zephyr API を使わない C で、PC 上でもそのままテストしています。
XIAO nRF52840 Sense への移植方針は [docs/architecture.md](docs/architecture.md) にあります。

## セットアップ・ビルド・書き込み

詳細は [docs/setup.md](docs/setup.md)。

```bash
mkdir wand-ws && cd wand-ws
git clone https://github.com/fooping-tech/M5AtomS3_MagicWand.git zephyr_magic_wand  # フォルダ名は west.yml に合わせる
cd zephyr_magic_wand
scripts/setup_workspace.sh   # 初回のみ: venv, west update, blobs, Zephyr SDK 1.0.1
scripts/build.sh             # 既定ビルド (build/fw)
scripts/flash.sh             # 書き込み (PORT=/dev/cu.usbmodemXXXX で指定可)
scripts/monitor.sh           # リセットして起動ログ表示
scripts/host_test.sh         # PC テスト
```

ビルドバリアント: `scripts/build.sh ble` (BLE), `nnablart` (方式C評価), `dense` (密な畳み込み)。

## 使い方

0. 持ち方: **画面を上、USB-C を手前**にして水平に持ち、前方を指します (この向きで LCD の文字が正しく見えるよう 180° 回転表示しています)。
1. 電源投入後 約1秒は静置 (ジャイロのバイアス測定)。LCD 右上が `CAL` → `RUN`。
2. 先端を左右に**振る** (水平に旋回) と横、上下に振ると縦に軌跡が描かれます。左右に**傾ける**動き (前後軸まわり) は描画に使われません (元の設計どおり)。
   左上 84x84 に軌跡、下に判定ラベル・確信度・推論時間が出ます。
3. ボタン / 振る
   * 短押し: 現在の判定を確定 (`#GESTURE` 出力, BLE 通知) して軌跡リセット
   * **強く左右に振る**: 軌跡リセット (振り始めと、揺れが収まった時の 2 回。`CONFIG_APP_SHAKE_*`)
   * 長押し (0.7 秒以上): 姿勢推定の再初期化 (ジャイロ再校正, 静置して下さい)
   * ダブルクリック: デバッグ表示 (roll/heading) 切替
4. USB シリアル (115200) コマンド

| キー | 動作 |
|---|---|
| `s` | 現在の 28x28 画像 + CNN 出力 + 姿勢 + 直近 IMU 時系列を送信 (データ収集) |
| `l` | ラベル番号 +1 (0..5 で循環, 元実装と同じ) |
| `p` | 28x28 画像をテキスト表示 |
| `r` | 軌跡リセット |
| `c` / `C` | 収集モード ON / OFF (ON の間、ボタン短押しで `s` と同じデータを送信) |
| `t` | CNN/キャンバスのセルフテスト (golden 比較) |
| `b` | 推論ベンチマーク |
| `d` | 診断 (IMU エラー, 周期, スタック使用量, ヒープ) |
| `h` | ヘルプ |

### データ収集

```bash
.venv/bin/python tools/collect_dataset.py --port /dev/cu.usbmodem1101 --out dataset/
#  s=保存 l=ラベル p=表示 r=リセット q=終了
```
`<label><番号>.csv` (元実装の SD 保存と同じ 28 行 x 28 列) と、IMU 時系列などを含む `.json` を保存します (CRC 確認付き)。

## モデル (4 クラス, 実機データで再学習)

ファームウェアは **`models/trained/model.nnb`** (EIGHT / CIRCLE / MINUS / NON の 4 クラス) を使います。

* GitHub の `example/Spresense_magic_wand/model/model.nnb` は出力 `[1,2]` の 2 クラス版でした
  (公式 `nnablart dump` で Affine `(250 2)`、出力 `(1 2)` を確認。ファイル 4,928 B に 4 クラス分の
  重みは入らない)。合成軌跡はほぼすべて CIRCLE になります ([docs/original_architecture.md](docs/original_architecture.md) 2.2)。
  元の `model.nnb` は `models/original/` にそのまま残しています。
* そのため AtomS3 で実機データを集めて、**同じ CNN 構造** (Conv 10ch 7x7 → MaxPool 4 → ReLU → Affine → Softmax)
  の出力だけを 4 に変えて再学習しました (2026-12-08)。
  * データ: `dataset/real/` EIGHT 30 / CIRCLE 29 / MINUS 30 / NON 30 件 (1 名、`collect_dataset.py --button`)。
    NON は静止に近い動きのみなので、横線を回転させた縦線・斜め線と、円を途中で切った円弧を NON として追加生成。
  * 拡張: 記録した heading/roll の時系列を元と同じキャンバス処理で再生し、大きさ・回転・位置・ノイズ・速さを変える
    (記録画像と再生画像のビット一致を確認: 118/119 件)。
  * 検証 (サンプル単位で 20% を除外、シード 4 通り): 95/96 正解。回転線・円弧の NON: 82〜87%。
    詳細 `docs/reports/train_report.json`。
  * 実機: 描いた形どおりにほぼ判定されることを使用者が確認。**1 人分のデータなので、他の人の描き方では精度が落ちる可能性があります。**
* 学習済み `.nnb` は元と同じレイアウト (`tools/nnb_write.py`) なので、公式 NNabla C Runtime / Spresense DNNRT でもそのまま使えます
  (PC で公式 Runtime と出力差 0、ネイティブ C 実装とも 16/16 一致、実機セルフテスト PASS)。

再学習の手順:
```bash
# 1. 収集 (クラスごと、描いてボタン短押し = 保存、強く振る = 保存せずリセット)
.venv/bin/python tools/collect_dataset.py --port /dev/cu.usbmodem1101 --out dataset/real --button CIRCLE --count 30
# 2. 学習 (TensorFlow が入った別 venv)
python tools/train_model.py --data dataset/real --final --out models/trained/model.nnb --report docs/reports/train_report.json
# 3. 変換 + golden 再生成 + PC テスト、ビルド・書き込み
scripts/update_model.sh models/trained/model.nnb && scripts/build.sh && scripts/flash.sh
```

## 結果の要約

| 項目 | 目標 | 実測 |
|---|---|---|
| CNN 推論時間 | 50 ms 以下 | 0.49〜12.0 ms (典型的な軌跡 0.9〜2.3 ms) |
| IMU 周期 | 100 ms | 99.996〜100.004 ms (20分連続, 取りこぼし 0) |
| 軌跡バッファ | 784 B | 784 B |
| PSRAM | 0 | 0 |
| FP32 モデルとの一致 | 同一クラス | 16/16 一致 (再学習モデル: 公式 Runtime と PC で差 0, 実機で最大差 1.2e-7) |
| メモリリーク | なし | 20分間ヒープ使用量一定 (60 B, システム) |

詳細: [推論レポート](docs/inference_report.md) / [メモリレポート](docs/memory_report.md) /
[アーキテクチャ](docs/architecture.md) / [ハードウェアチェックリスト](docs/hardware_checklist.md)
(軸の向き・LCD の向き・ボタン・振ってリセットは実機確認済み。BLE は未確認)

## ライセンス・出典
* 元プロジェクト: fooping-tech/Spresense_6dof_add_on (ソースは改変・コピーしていません。`model.nnb` のみ使用)
* Madgwick: 論文 (S. Madgwick, 2010) に基づく独自実装 (Arduino ライブラリのコードは使っていません)
* NNabla C Runtime (Apache-2.0): 方式C 評価ビルドと PC 参照でのみ使用
