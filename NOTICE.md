# NOTICE — 出典とライセンス / Attributions and licenses

This project (efinder_p4) is an experimental, non-commercial, as-is project.
It is based on, and includes material from, the works listed below.
Full license texts are in the `licenses/` directory.

本プロジェクトは、以下の成果に基づく、または含みます。ライセンスの全文は `licenses/` にあります。

## 本プロジェクト自身の部分

Copyright (c) 2026 hama-san

本プロジェクト自身の部分(作者が書いたコード)は、PolyForm Noncommercial License 1.0.0
(リポジトリ直下の `LICENSE`)で公開します。非営利目的でのみ利用できます。
OSI認定のオープンソースではなく、ソース公開(source-available)のライセンスです。
下記の第三者の成果には、このライセンスは及びません。それぞれの元のライセンスに従います。
商用利用には、Cedar Detect を別の星検出器に置き換えることも必要です(下記)。

## Cedar Solve(プレートソルバ)

- Copyright: Steven Rosenthal
- License: Apache License 2.0 (`licenses/LICENSE-cedar-solve-Apache-2.0.txt`)
- Source: https://github.com/smroid/cedar-solve
- Cedar Solve は、ESA の tetra3(Apache License 2.0)の派生です。
- 本プロジェクトでは、ソルバの考え方とアルゴリズムを、C で書き直して使っています。
  辞書(`fov14.bin` など)は、tetra3 / Cedar Solve のコードで作ります。

## Cedar Detect(星の検出)

- Copyright 2025 Steven Rosenthal
- License: Functional Source License 1.1, MIT Future License (FSL-1.1-MIT)
  (`licenses/LICENSE-cedar-detect-FSL-1.1-MIT.md`)
- Source: https://github.com/smroid/cedar-detect
- 本プロジェクトの星検出は、Cedar Detect の C への移植を含みます。
- **FSL-1.1-MIT は、「競合する商用利用」を禁じます。** 本プロジェクトは、非営利でのみ公開しています。
  商用で使うには、Cedar Detect の部分を別のアルゴリズムに置き換える必要があります(作者の助言)。

## 移植したコード (`lib/`) の出典

| ファイル | 出典 | ライセンス |
|---|---|---|
| `lib/solver_part*.h`、`lib/pipeline.h` | Cedar Solve / tetra3 (Python) の C への移植 | Apache-2.0 |
| `lib/star_detect.h` | Cedar Detect の `get_stars_from_image()` の C への移植 | FSL-1.1-MIT |
| `lib/autoexp.h` | Cedar Server の `detect_engine.rs` / `calibrator.rs` の運用モードの C への移植 | FSL-1.1-MIT |
| `lib/lx200.h` | Cedar Server の `lx200_server.rs`(Copyright 2025 Omair Kamil)の動作に合わせた実装 | FSL-1.1-MIT |

各ファイルの冒頭に、原著作物の著作権表示があります。移植・改変したものであることを、ここに明記します。

## Cedar Server(露出制御・LX200 などの考え方)

- Copyright 2024 Steven Rosenthal
- License: FSL-1.1-MIT
- Source: https://github.com/smroid/cedar-server
- License text: `licenses/LICENSE-cedar-server-FSL-1.1-MIT.md`

## Cedar の名称について

"Cedar" と "Cedar Detect" は、Steven Rosenthal 氏の商標です。本プロジェクトは、
作者の関与や推奨を意味するものではありません。「Cedar に基づく」という事実の表示にのみ使っています。

## OpenNGC(天体カタログ)

- Data: OpenNGC, https://github.com/mattiaverga/OpenNGC
- Copyright: Mattia Verga ほか
- License: Creative Commons Attribution-ShareAlike 4.0 International (CC BY-SA 4.0)
  https://creativecommons.org/licenses/by-sa/4.0/
- `main/catalog_data.h` は、OpenNGC を加工(M / NGC / IC / Caldwell の抽出、座標の度への変換、
  等級の整理)した派生データです。同じ CC BY-SA 4.0 で、出典を明記して、再配布してください。
  生成は `tools/gen_catalog.py` で再現できます。

## Hipparcos 星表(辞書の元データ)

- The Hipparcos and Tycho Catalogues, ESA SP-1200 (1997)
- 辞書 (`fov14.bin`) は、`hip_main.dat`(CDS カタログ I/239)から作ります。星表そのものは、同梱していません。

## ESP-IDF、esp-hosted、そのほかの Espressif のコンポーネント

- License: Apache License 2.0 (主に)
- Source: https://github.com/espressif/esp-idf , https://github.com/espressif/esp-hosted
- ビルド時に取得されるコンポーネントは、それぞれのライセンスに従います。
