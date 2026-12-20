# efinder_p4 — ESP32-P4 で動く Push-To 用 電子ファインダー(実験版)

ドブソニアンなどの手動望遠鏡に取り付けて、星の写真から現在の向きを求め(プレートソルブ)、
目標の天体へ押す向きを、ブラウザに表示します。SkySafari などへ、LX200 プロトコルで位置も送ります。

> **状態: 実験版・現状のまま公開(as-is)・サポートなし。非営利のみ。**
> 暗い夜空での実測は、まだ行っていません。数値は、すべて測定した条件を併記しています。

本プロジェクトは、PiFinder や Hopper などとは無関係の、独立した個人プロジェクトです。
リポジトリ名: `esp32p4-efinder`(説明的な名前です。ブランド名はありません)。

English summary: A small plate-solving electronic finder (Push-To) running on a Waveshare
ESP32-P4-WIFI6 board with an OV9281 global-shutter MIPI-CSI camera and a 16 mm F1.2 lens.
Star detection and plate solving run in C on the ESP32-P4. It is based on the ideas and code of
Cedar Solve / Cedar Detect / Cedar Server by Steven Rosenthal. Experimental, as-is, no support,
**non-commercial use only** (see License). Only this one hardware combination has been tested;
real-sky verification under a dark sky is not done yet.

## 動作を確認した構成(この構成だけ)

| 部品 | 内容 |
|---|---|
| ボード | Waveshare ESP32-P4-WIFI6(P4 rev v3.2、400 MHz、PSRAM 32 MB、フラッシュ 32 MB) |
| Wi-Fi | ボード上の ESP32-C6(esp-hosted、SDIO 接続)。本機が AP「efinder」になる |
| カメラ | OV9281 白黒グローバルシャッター MIPI-CSI モジュール(1280×720 RAW8) |
| レンズ | M12 16 mm F1.2(水平視野 約 14°) |
| 辞書 | `fov14.bin`(水平画角 14° 専用、約 9.7 MB) |
| 開発環境 | ESP-IDF 5.5.6 |

別のレンズでは、辞書の作り直しが必要です([CUSTOM_LENS.md](CUSTOM_LENS.md))。作者は、他の構成を試していません。

## できること

- 星の写真を取り込み(2×2 ビニングで 640×360)、プレートソルブ(CPU1)。
- 解けた位置を、LX200 で配信(SkySafari は 192.168.4.1 ポート 4030)。
- ブラウザ(http://192.168.4.1/)で、画像確認、ピント合わせ、設定、昼間の照準合わせ。
- 目標の指定: M / NGC / IC / Caldwell(13,435 天体)の名前または番号から。
  目標へ押す向き(上下左右と角度)を、リアルタイムに表示します。SkySafari の GoTo も、目標になります。
- 視野内の天体の一覧(明るい順、等級つき、タップで目標に)。
- 一定時間(既定 0.4 秒)解けなければ、古い位置を送らず、位置を無効にします。
- 露出の自動調整(星の数で短縮)と、固定露出。
- ログの SD カード保存(デバッグ用。起動直後からの全ログ)。
- 1 分ごとの要約ログ(星の数、解けた割合、露出)。

夜に望遠鏡へ取り付けた状態では、PC を繋げません。夜に決めたいことは、すべてブラウザから選べるようにしています。

## 測定結果(条件つき)

| 項目 | 値 | 条件 |
|---|---|---|
| 起動(電源 → Wi-Fi AP 起動) | 約 3.5 秒 | ログの時刻から |
| 消費電流 | ピーク 186 mA、最頻帯 140〜160 mA(5.19 V、約 0.75 W) | 暗箱、ソルブの段 σ5 で解読中、USB テスターの目視 |
| ソルブ速度(机上) | 7.4〜7.5 fps | 暗箱内の疑似星、露出 100 ms、σ8 のみ |
| **夜空・高い空(星 14〜24 個)** | **約 10 fps で安定**、ソルブ 12〜60 ms | 2026-12-17 の 1 夜、光害地、月明かり、露出 100 ms |
| **夜空・低い南の空(星 1〜8 個)** | **ほぼ解けない** | 同上。星が 8 個以上あれば解ける、7 個で不安定、6 個以下はほぼ失敗 |
| 露出 200 ms | 約 5 fps(露出で決まる上限) | 同上の夜。解けた割合の数字は、ログが失われて、ない |
| **暗い夜空での性能** | **未検証** | — |

fps は、露出時間で決まります(5〜10 fps)。星の数が少ない空では、露出を延ばす必要があり、fps が下がります。
これらは、1 か所・1 夜のデータです。他の場所・他の光学系で、同じになるとは限りません。

## 未検証・既知の問題

- 暗い夜空での解読率。露出の自動調整のしきい値(星 20 個/12 個)。
- 押す向きの表示が、実際の望遠鏡の動きと合うか(実機での向きの確認がまだ)。
- SkySafari の GoTo 連携、視野内の天体の一覧(いずれも、夜空での確認がまだ)。
- 起動時に esp-hosted のログに `major version mismatch` の赤い行が出る(C6 のファームが古い)。Wi-Fi・カメラ・ソルブは動作している。
- 起動時に、まれに Wi-Fi の AP が出ないことがある(原因は未調査)。
- カメラの取り付けの向きを変える設定は、まだない。向きが違うと、押す向きが逆になる。
- 昼間の照準は、500 m 以上先の目印を想定(それより近いと視差が出る)。
- Sync(位置合わせ)の補正の二重適用の有無は、実空での確認が必要。

## ディレクトリ構成

```
main/       本プロジェクト自身のコード(main.c と、機能ごとのヘッダー)
lib/        Cedar Solve / Cedar Detect / Cedar Server から C に移植したヘッダー(出典は NOTICE.md)
tools/      ブラウザ画面の生成(page.html → page_html.h)、カタログの生成、辞書の変換
licenses/   各ライセンスの全文
```

## ビルド

事前に、ESP-IDF 5.5.6 を入れてください。

```
idf.py set-target esp32p4
idf.py build flash monitor
```

`sdkconfig` は、git に入れません(`sdkconfig.defaults` が、設定の元です)。
`sdkconfig.defaults` を変えたときは、`rm sdkconfig && idf.py reconfigure` が要ります。

### 辞書(星のデータベース)

辞書は、フラッシュの `dict` 区画に、別に書き込みます(ファームウェアには含まれません)。
作り方と書き込み方は、[CUSTOM_LENS.md](CUSTOM_LENS.md) にあります。作者の `fov14.bin` は、
`tetra3-gen-db --max-fov 14 hip_main.dat t_default.npz` で作った辞書と、バイト単位で同じです。

```
python -m esptool --chip esp32p4 -p <PORT> -b 460800 write_flash 0x410000 fov14.bin
```

### Wi-Fi

既定の AP は「efinder」です。**パスワードの既定値は、公開されています。** `idf.py menuconfig` の
`EF_AP_PASS` で、必ず変更してください(既定値 `efinder123`)。
Change `EF_AP_PASS` (default `efinder123`) before use; the default is public.

## 安全上の注意

- リチウムイオン電池(モバイルバッテリー)を使う場合は、各自の責任で扱ってください。寒冷時の容量低下に注意。
- 暗い場所での脚立の上などでは、位置表示の遅れや途切れが危険につながります。本機は、古い位置を送らず無効にする設計ですが、完全ではありません。
- 本機は、事故・故障・損害について、一切の保証をしません。

## ライセンスと出典

**非営利でのみ公開しています。販売・商用利用は、できません。**

本プロジェクト自身の部分は、[PolyForm Noncommercial License 1.0.0](LICENSE) です
(OSI認定のオープンソースではなく、source-available です)。
Own code: PolyForm Noncommercial 1.0.0 (source-available, noncommercial only).
Copyright (c) 2026 hama-san.

本プロジェクトは、Steven Rosenthal 氏の Cedar Solve / Cedar Detect / Cedar Server に基づいています。
作者の許可を得て、非営利・as-is で公開しています。Cedar Detect の C への移植を含むため、
**商用利用は、Cedar Detect を別のものに置き換えない限り、できません**
(Cedar Detect と Cedar Server は、FSL-1.1-MIT です。競合する商用利用が禁じられています)。

出典の一覧と、各ライセンスの全文は、[NOTICE.md](NOTICE.md) と `licenses/` にあります。

## 謝辞

プレートソルブと星検出の優れた仕事を公開してくださっている Steven Rosenthal 氏、
tetra3 を作られた ESA の皆さん、OpenNGC を整備されている Mattia Verga 氏に感謝します。
