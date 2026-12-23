# 別のレンズ・画角で使うには (辞書の作り直しとリビルド)

English summary: the star dictionary (`dict` partition) and three build-time settings
(`EF_FOV_EST`, `EF_FOV_ERR`, `EF_DIST_K0`) depend on the lens. For a different lens,
compute the horizontal FOV, build a single-scale tetra3 database with `max_fov` equal to
(or slightly above) that FOV, convert it with `export_db.py`, flash it to the `dict`
partition, change the three settings, rebuild, then measure the real FOV and distortion
from the log and repeat once. Untested with any lens other than 16 mm F1.2.

> **状態:** この手順は、作者の 16 mm F1.2 以外では試していません。
> 同梱の辞書 `fov14.bin` は、3. の手順で作ったものと、バイト単位で一致することを確認済みです。

## 1. 何が、レンズに依存するか

| もの | どこ | 内容 |
|---|---|---|
| 辞書 (星のデータベース) | フラッシュの `dict` 区画 | 画角に合わせて作る。画角が違うと、解けない |
| `EF_FOV_EST` | menuconfig / `sdkconfig.defaults` | 水平画角の見積り [度] |
| `EF_FOV_ERR` | 同上 | 画角の許容誤差 [度]。実測前は広め、実測後は絞る |
| `EF_DIST_K0` | 同上 | レンズの歪み。ログの `k=` の中央値 |
| 露出の既定 | `EF_EXP_*` | 星の明るさは口径の 2 乗に比例する (下の 6.) |

画像の大きさ (640×360)、星の検出、LX200、ブラウザは、レンズに依存しません。
カメラモジュールを OV9281 以外に替えるときは、別の作業 (ドライバ) が要ります。この文書の範囲外です。

## 2. 画角を計算する

水平画角 = 2 × atan( 有効な幅 / (2 × 焦点距離) )

有効な幅 = 使う水平画素数 × 画素ピッチ。OV9281 は、1280 画素 (ピッチはデータシートで確認)。
計算値は、実測と数 % ずれます。**正しいのは、実機のログの `fov=` です** (手順 6.)。
画像を 2×2 ビニングしても、画角は変わりません。

## 3. 辞書を作る

必要なもの: cedar-solve (https://github.com/smroid/cedar-solve) の Python 環境、星表 (Hipparcos の `hip_main.dat`)。
cedar-solve を clone して、仮想環境を作り、`pip install -e .` で入れてください (入れ方は、cedar-solve の README に従う)。

```
. <cedar-solve の仮想環境>/bin/activate
tetra3-gen-db --max-fov <画角> <hip_main.dat のパス> fovXX.npz
```

作者の `fov14.bin` は、`--max-fov 14` だけを指定し、ほかは既定値で作りました (確認済み)。

- `--max-fov`: 手順 2. の画角と同じか、わずかに大きい値。`--min-fov` は、省略すると同じ値 (単一スケール) になります。
- 既定値: `--lattice-field-oversampling 100`、`--patterns-per-lattice-field 50`、`--verification-stars-per-fov 150`、`--pattern-max-error 0.001`。限界等級は、画角から自動で決まります (14° では 7.25)。
- `--epoch-proper-motion` の既定は `now` (実行した年の位置になる)。年が変わると、辞書も、ごくわずかに変わります。
- ハッシュ表は、`quadratic_probe` (既定) です。`--linear-probe` は、付けません。
- 星表は、`hip_main.dat` というファイル名のままにしてください (名前で形式を判断します)。

## 4. 組み込み用の .bin に変換する

```
python tools/export_db.py fovXX.npz fovXX.bin     # 同じ仮想環境で実行 (tetra3 を読み込みます)
```

出力のサイズが、**25 MB (`dict` 区画 = 0x1900000) 以下**であることを確認してください。
また、PSRAM (32 MB) に辞書を丸ごと読み込むので、大きすぎると、ほかの用途の分が足りなくなります。

目安 (デフォルトの星データから作った**シミュレーション用**の辞書の大きさ。本物の星表では変わります):
画角 14° で約 10 MB、11° で約 16 MB、9° で約 23 MB。画角が狭いほど大きくなります。
大きすぎるときは、`--star-max-magnitude` を小さくする (暗い星を捨てる) と小さくなりますが、
解ける割合は下がる可能性があります。

## 5. 書き込んで、ビルドする

辞書の書き込み先は、`partitions.csv` の `dict` の Offset を見てください (現在 0x510000)。

```
python -m esptool --chip esp32p4 -p <PORT> -b 460800 write_flash 0x510000 fovXX.bin
```

`sdkconfig.defaults` の下の 3 行を書き換えます (行がなければ足す)。

```
CONFIG_EF_FOV_EST="<画角>"
CONFIG_EF_FOV_ERR="<画角の 10% くらい>"
CONFIG_EF_DIST_K0="0.0"
```

`sdkconfig.defaults` を変えたときは、`sdkconfig` を作り直す必要があります。

```
rm sdkconfig && idf.py reconfigure
idf.py build flash monitor 2>&1 | tee ~/Downloads/lens.log
```

(`sdkconfig` は、git に入れません。`sdkconfig.defaults` は入れます。)

## 6. 実測して、合わせる

1. 星が見える空 (または、画面に出した星図でもよい) に向け、ソルブを開始する。
2. ログの、解けた行の `fov=` と `k=` を、10 個ほど読み、中央値を出す。
3. `EF_FOV_EST` を `fov=` の中央値、`EF_DIST_K0` を `k=` の中央値にして、`EF_FOV_ERR` を 3% 程度に絞る。
4. `max_fov` が実測の画角より 10% 以上大きければ、実測値で、辞書を作り直す (3. から)。
5. 1 分ごとの要約ログ (`sum` の行) で、**解けた割合**と、**星が 8 個未満の割合**を見る。
   星が 8 個未満の割合が高いなら、露出かゲインが足りません。

### 露出の見当

点光源の明るさは、口径 (焦点距離 ÷ F値) の 2 乗に比例します。
16 mm F1.2 (口径約 13 mm) の既定 200 ms に対し、口径が半分のレンズなら、同じ星の見え方に、およそ 4 倍の露出が要ります。
ただし、露出が長いと、フレームレートが下がり、動きのブレも増えます。実測で決めてください。

## 7. うまくいかないとき

| 症状 | 見るところ |
|---|---|
| 全然解けない | `EF_FOV_EST` と辞書の画角の差。ログの星の数 (8 個以上あるか) |
| 解けるが、位置がずれる | `EF_DIST_K0`。`rmse` (秒角) |
| 辞書の書き込み後に起動しない | サイズが区画を超えていないか。Offset の間違い |
| 星の数が足りない | ゲイン、露出、ピント。F値が暗いレンズか |
