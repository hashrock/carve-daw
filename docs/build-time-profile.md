# ビルド時間のプロファイル

ビルド時間を計測し、どこに時間がかかっているかを数字で確かめ、低リスクで
効くものを直した記録。計測は 2026-12-05、ブランチ `build-time-profile`
(ベースは `4981fea`)。

## 結論

| 場面 (carve + carve-render + carve-tests, Ninja, Release) | 修正前 | 修正後 |
|---|---|---|
| クリーンビルド (ccache なし) | 94.8 s / CPU 804 s | **70.6 s / CPU 589 s** |
| `SongModel.h` を変えた後 (ccache なし, 66 ステップ) | 26.6 s / CPU 204 s | **18.3 s / CPU 108 s** |
| `TouchUi.h` を変えた後 | 14.7 s / CPU 81 s | **10.5 s / CPU 34 s** |
| `EditSync.h` を変えた後 | 17.7 s / CPU 77 s | **12.3 s / CPU 33 s** |
| `./run.sh` の初回ビルド相当 (Makefile, clean) | 219〜291 s (`-j` 無制限) | **95 s** (`-j10` + PCH) |
| テストだけのクリーンビルド (Debug, carve-tests) | 28〜31 s / CPU 221〜229 s | **21〜27 s / CPU 178〜194 s** |
| ccache ウォーム (同じディレクトリ / 別チェックアウト) | 3.0 s / — | 3.5 s / 6.0 s |

効いた原因は 3 つ。

1. **`run.sh` の `--parallel` にジョブ数がない** → Makefile では `make -j` (無制限)。
   クリーンビルドで clang が最大 145 本同時に走り、sys 時間が 8 倍、壁時計が 2〜3 倍になっていた。
2. **`tracktion_engine.h` (エンジン + JUCE 全体) を 60 個の自前ソースが毎回パースしていた。**
   1 TU あたり約 3 秒、自前コード (carve-core / carve / carve-render) のコンパイル時間 481 s のうち
   192 s。ヘッダを変えたときのコストの大半もこれだった。→ PCH にした。
3. **`SongModel.h` が `juce_audio_processors` を include していた。** 使っているのは
   `juce::PluginDescription` だけで、これは `juce_audio_processors_headless` にある。
   前者は `juce_gui_extra` / `juce_gui_basics` を連れてくるので、モデル層のテストまで GUI の
   ヘッダをパースし、carve-tests 用の JUCE ライブラリが GUI モジュールをコンパイルしていた。

リンク (ld-prime) は 3 実行ファイル合計 0.5 s で、ボトルネックではない。
残る壁時計の律速は `MainComponent.cpp` (単体で 9〜22 s) で、これはヘッダに実装された
エディタ群をまとめてコード生成しているため。直すにはヘッダ分割が要るので提案に回した。

## 計測方法

### 環境

- Apple M2 Pro (10 コア: P 6 + E 4)、メモリ 16 GB、macOS 27.2
- Apple clang 21.0.0 (clang-2100.4.1.1)、ld-27106.1 (ld-prime)
- CMake 4.2.3、Ninja 1.13.2、ccache 4.13.2
- tracktion_engine v3.2.0 + JUCE 8.0.17-security (`CARVE_DEPS_DIR` の共有チェックアウト)

### ノイズについて

計測中、同じマシンで他のセッションのビルド・テストと Spotlight (`mds_stores` が 130% CPU)
が動いていて、load average は 3〜70 の間で揺れた。そのため:

- **主指標は CPU 時間 (user + sys)**。壁時計は参考値。
- 比較は修正前と修正後を**交互に**実行した (A/B)。修正前は `git archive HEAD` で展開した
  コピーを scratch に置き、同じ `CARVE_DEPS_DIR` (tracktion) を使ってビルドした。
- 各計測で開始時の load average も記録した。同じ条件の繰り返しでは差は 1〜3% だった。

### 道具

- `/usr/bin/time -p cmake --build ...` で壁時計と user / sys (子プロセス込み)
- `.ninja_log` を計測ごとに切り出して、ステップ数・各ステップの時間・ターゲット別の合計
- `-ftime-trace -ftime-trace-granularity=200` を付けたビルドを別ディレクトリで取り、
  JSON を集計 (ClangBuildAnalyzer は入っていないので、同じ集計 — TU 別、ヘッダ別の
  包含パース時間、クラス / 関数テンプレートのインスタンス化 — を Python で書いた)
- `nm` でオブジェクトの中身をクラス別に (`MainComponent.cpp.o`)
- 並列度は 2 秒ごとに `clang -cc1` の数とメモリの空きをサンプリング

ccache を使う計測は、ユーザーのキャッシュ (`~/Library/Caches/ccache`) を汚さないよう
`CCACHE_DIR` を scratch に向けた。インクリメンタルは ccache なしでは `touch`、
ccache ありでは `touch` だとヒットしてしまうので、ヘッダ末尾に毎回違う
`inline constexpr int` を追記して実際の編集にした (計測後に元に戻した)。

## 計測結果 (修正前)

### クリーンビルド

carve + carve-render + carve-tests、Release。

| 構成 | 壁時計 | CPU (user+sys) | 備考 |
|---|---|---|---|
| Ninja, ccache なし | 92.4〜109.8 s | 804〜814 s | Ninja の既定 `-j12` |
| Ninja, ccache コールド | 152.6 s | 941 s | 同条件の ccache なし (148.7 s / 871 s) に対し CPU +8% |
| Ninja, ccache ウォーム | 3.0 s | 16 s | 400/401 ヒット |
| Make, `--parallel` (= `-j` 無制限) | 219〜291 s | 1295〜1433 s (sys 442〜500 s) | clang 同時 145 本、空きメモリ 34% |
| Make, `--parallel 10` | 108〜141 s | 775〜832 s | |

ccache のコールドは +8% 程度のオーバーヘッドで、ウォームなら 3 秒。worktree 間の共有
(`base_dir` と共有の tracktion) はうまく働いている。

### ターゲット別のコンパイル時間 (-ftime-trace、TU ごとの合計)

| ターゲット | TU | 合計 | うち `tracktion_engine.h` のパース |
|---|---|---|---|
| carve-engine (tracktion + JUCE) | 35 | 394 s | — |
| carve-core | 59 | 227 s | 97 s |
| carve (GUI) | 27 | 193 s | 63 s |
| carve-render | 10 | 61 s | 32 s |
| carve-tests | 48 | 142 s | 0 |
| carve-tests-juce (テスト用 JUCE) | 20 | 184 s | 0 |
| Catch2 / RapidCheck / WORLD | 164 | 106 s | 0 |

重い TU (クリーン時、壁時計で計った 1 TU の時間):

| 時間 | TU |
|---|---|
| 36.6〜38.8 s | tracktion_engine_playback.cpp |
| 28〜33 s | juce_graphics.mm, juce_graphics_Harfbuzz.cpp (carve-engine と carve-tests-juce で 2 回ずつ) |
| 30〜33 s | tracktion_engine_model_1.cpp |
| 21.6〜25.1 s | **src/app/MainComponent.cpp** (自前で最大。フロント 6〜9 s、バックエンド 16 s) |
| 9.4 s | src/app/Main.cpp (フロントエンドが 8.1 s) |
| 8〜9 s | PlaylistComponent.cpp, GeneratorController.cpp, EditSync.cpp, FactoryPresets.cpp |

重いヘッダ (包含パース時間を TU で合計):

| 合計 | TU 数 | 平均 | ヘッダ |
|---|---|---|---|
| 209 s | 68 | 3.07 s | `tracktion_engine/tracktion_engine.h` |
| 115 s | 174 | 0.66 s | `juce_core.h` |
| 93 s | 116 | 0.80 s | `juce_gui_basics.h` |
| 56 s | 102 | 0.55 s | `juce_audio_processors.h` |
| 42 s | 61 | 0.69 s | `src/model/SongModel.h` (1843 行) |

テンプレートのインスタンス化は合計 413 s (クラス 213 s + 関数 200 s)。上位は
`std::vector` (関数 155 s / 41157 回)、`juce::ListenerList` (63 s)、`std::unique_ptr` (42 s)
で、ほとんどが JUCE / tracktion のヘッダ由来。一か所に集中した「直せる」ホットスポットは
なかった。PCH の `-fpch-instantiate-templates` で、ヘッダ由来の分はまとめて減った (後述)。

### インクリメンタル

carve + carve-render + carve-tests、Ninja、ccache なし (`touch`)。

| 変えたファイル | 再ビルドされるステップ | 壁時計 | CPU |
|---|---|---|---|
| `src/model/SongModel.h` | 66 | 26.6 s | 204 s |
| `src/sync/EditSync.h` | 22 | 17.7 s | 77 s |
| `src/plugins/UtauPlugin.h` | — | 16.2 s | 57 s |
| `src/app/TouchUi.h` | 21 | 14.7 s | 81 s |
| `src/app/PianoRollComponent.h` | 6 | 11.1 s | 20 s |
| `src/app/MainComponent.cpp` | 3 | 10.9 s | 11 s |
| `src/app/PianoRollComponent.cpp` | 3 | 2.7 s | 3 s |
| (何も変えない) | 1 | 0.2 s | — |

ccache あり (実際の編集):

| 変えたファイル | 壁時計 | CPU |
|---|---|---|
| `SongModel.h` | 28.4〜29.4 s | 230〜234 s |
| `TouchUi.h` | 15.7〜16.4 s | 91〜95 s |
| `EditSync.h` | 18.2 s | 79 s |

ヘッダの編集では ccache は効かない (内容が変わるので全部ミス) ので、ccache なしとほぼ同じで、
ミスの分のオーバーヘッドが少し乗る。UI ヘッダを変えたときの壁時計はほぼ常に
`MainComponent.cpp` (約 11 s) で決まる。`PianoRollComponent.h` は 3 ファイルからしか
include されていないが、`GeneratorWindow.h` → `PianoRollWindow.h` 経由で `MainComponent.h` に
入っているので、`MainComponent.cpp` と `Main.cpp` も作り直しになる。

Make と Ninja の差はインクリメンタルでは小さい (`SongModel.h`、carve だけ: Make `-j` 無制限
27.0 s、Make `-j10` 24.5 s、Ninja 23.5 s)。

### リンク

実行ファイルを消して作り直した時間: 3 本 (carve / carve-render / carve-tests) で 0.45〜0.86 s。
carve 単体のリンクは 0.24 s。`-Wl,-ld_classic` を付けても 0.23 s で変わらない。
リンカは問題ではない (LTO は使っていない)。

## 原因の検証

依頼にあった仮説を一つずつ数字で確かめた結果。

| 仮説 | 結果 | 根拠 |
|---|---|---|
| 巨大ヘッダの多重 include | **該当 (最大の原因)** | `tracktion_engine.h` が 68 TU × 3.07 s = 209 s。自前コード 481 s のうち 192 s |
| ヘッダ実装 (.h に実装が多い) | **該当** | `MainComponent.cpp.o` のコード 790 KiB のうち MainComponent 自身は 125 KiB。残りはヘッダに書かれた各エディタ (GabberKickEditor 62 KiB、PianoRollContent 42 KiB、ElectricBassEditor 40 KiB、…) |
| 並列度 | **該当 (run.sh)** | Make の `-j` 無制限で 145 並列、`-j10` の 2〜3 倍遅い |
| ターゲット間のオブジェクト重複 | **一部該当** | エンジン (carve-engine) とモデル層 (carve-core) はすでに 1 回だけ。ただし carve-tests は JUCE モジュールを carve-tests-juce で別にコンパイル (184 s) し、src/ の 25 ファイルも carve-core とは別にコンパイル (53 s) している |
| JUCE モジュールの再コンパイル | 該当しない (アプリ側) | carve-engine に 1 回。ccache でチェックアウト間も共有済み |
| リンカ (ld64 / ld-prime / lld) | 該当しない | 0.2〜0.5 s |
| Debug / Release | 影響あり (設定の問題ではない) | 自前コードも `-O3`。PCH 後はバックエンド (最適化 + コード生成) が自前コードの 6 割強 |
| unity build | 試していない | PCH で「同じヘッダを何度もパースする」分はほぼ消えたので、残りの利得は小さく、無名名前空間の衝突などのリスクの方が大きい |
| PCH | **なかった → 入れた** | 後述 |
| ccache | 正常 | コールド +8%、ウォーム 3 s |

## 実施した対策と効果

すべて A/B (修正前のコピーと交互) で計った。数字は壁時計 / CPU。

### 1. run.sh などで `--parallel` にジョブ数を渡す

`cmake --build --parallel` (数なし) は Makefile ジェネレータでは `make -j` (無制限) になる
(test.yml のコメントにもある既知の挙動)。`run.sh` と `scripts/release.sh` がこれを使っていた。

- `run.sh`: `--parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-$(getconf _NPROCESSORS_ONLN)}"`
- `scripts/release.sh`: `--parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-$(sysctl -n hw.ncpu)}"`
- README / DEVELOPMENT.md / `scripts/package-linux.sh` の手順の `--parallel` にも数を付けた

| | 壁時計 | CPU | sys |
|---|---|---|---|
| Make `--parallel` (無制限、修正前の run.sh) | 219〜291 s | 1295〜1433 s | 442〜500 s |
| Make `--parallel 10` | 108 s | 775 s | 51 s |

### 2. `tracktion_engine.h` をプリコンパイル (PCH)

`CMakeLists.txt` に `CARVE_USE_PCH` (Mac では既定 ON) を足し、carve-core / carve /
carve-render に `target_precompile_headers(<tracktion_engine/tracktion_engine.h>)`。

- ターゲットごとに 1 つ (定義が違うので共有できない)。1 ソースしかない carve-sync-tests には付けない
- `-fpch-instantiate-templates`: ヘッダ内のテンプレートを PCH 側で 1 回だけインスタンス化する。
  CMake は Clang には付けるが AppleClang には付けないので明示した
- PCH を使わないソース: Objective-C++ (`.mm`、C++ の PCH は使えない) と、独自の数値フラグを
  持つ 4 ファイル (`VocalModel.cpp` / `VocalScore.cpp` の `-ffp-contract=off`、
  `DrumModelModal.cpp` / `DrumModelSnare.cpp` の `-ffast-math`)
- **ccache との両立**: 素の PCH では、PCH を使う 91 個のコンパイルが ccache で
  「Could not use precompiled header」になり、毎回コンパイルされていた (ウォームでも 23 s)。
  ccache の条件どおり `-Xclang -fno-pch-timestamp` と
  `sloppiness=pch_defines,time_macros` を、PCH を使うターゲットのランチャーにだけ付けた
  (`time_macros` は `__DATE__` / `__TIME__` を読むソースでは誤りになるが、自前コードには
  ない。JUCE の `juce_core_CompilationTime.cpp` は carve-engine 側で、こちらは元のまま)。
  CI のように `-DCMAKE_CXX_COMPILER_LAUNCHER=ccache` が渡された場合も同じように足す
- Linux / Windows / iOS / Xcode ジェネレータでは既定 OFF (未計測。MSVC はこの大きさの
  PCH で `/Zm` が要ることがある)

time-trace (同条件で修正前後をクリーンビルド):

| ターゲット | 修正前 | 修正後 | `tracktion_engine.h` のパース |
|---|---|---|---|
| carve-core | 227 s | 84 s | 97 s → 3.5 s |
| carve | 193 s | 81 s | 63 s → 5.5 s |
| carve-render | 61 s | 21 s | 32 s → 6.1 s |
| 3 つの合計 | 481 s | 186 s (PCH 生成 20 s 込み) | 192 s → 15 s |

フロントエンドが 372 s → 69 s。`tracktion_engine.h` のパース分 (177 s) より多く減っているのは、
`-fpch-instantiate-templates` でヘッダ由来のテンプレートのインスタンス化も 1 回になったため
(このフラグなしの PCH では `SongModel.h` 変更時の CPU が 133 s、ありで 108 s)。

ビルド (A/B、ccache なし):

| 場面 | 修正前 | 修正後 (PCH + 3.) |
|---|---|---|
| クリーン (Ninja) | 94.8 s / 804 s | 70.6 s / 589 s |
| クリーン (Make `-j10`) | 108.0 s / 775 s | 94.8 s / 573 s |
| `SongModel.h` | 26.6 s / 204 s | 18.3 s / 108 s |
| `EditSync.h` | 17.7 s / 77 s | 12.3 s / 33 s |
| `UtauPlugin.h` | 16.2 s / 57 s | 11.7 s / 25 s |
| `TouchUi.h` | 14.7 s / 81 s | 10.5 s / 34 s |
| `PianoRollComponent.h` | 11.1 s / 20 s | 9.3 s / 14 s |
| `MainComponent.cpp` | 10.9 s / 11 s | 9.3 s / 10 s |
| `PianoRollComponent.cpp` | 2.7 s / 3.2 s | 1.9 s / 2.3 s |

ccache あり:

| 場面 | 修正前 | 修正後 |
|---|---|---|
| コールド | 152.6 s / 941 s (高負荷時) | 76.6 s / 661 s |
| ウォーム、同じビルドディレクトリ | 3.0 s | 3.5 s (397/397 キャッシュ可能、99.5% ヒット) |
| ウォーム、別のチェックアウト (別パス) | — | 6.0 s (99.2% ヒット) |
| `SongModel.h` を実際に編集 | 28.4〜29.4 s / 230〜234 s | 19.3〜19.5 s / 132〜133 s |
| `TouchUi.h` を実際に編集 | 15.7〜16.4 s / 91〜95 s | 11.5〜12.3 s / 46〜50 s |
| `EditSync.h` を実際に編集 | 18.2 s / 79 s | 14.0 s / 42 s |

PCH はビルドディレクトリごとに 3 つ (各 93 MB)。

**注意**: PCH は全ソースの先頭に入るので、JUCE や tracktion の `#include` を書き忘れた
ソースも Mac ではビルドが通ってしまう。PCH のない Linux / Windows の CI で見つかる。
Mac で確かめるときは `-DCARVE_USE_PCH=OFF`。

### 3. `SongModel.h` とテスト用 JUCE から GUI モジュールを外す

- `src/model/SongModel.h`: `juce_audio_processors.h` → `juce_audio_processors_headless.h`
  (`juce::PluginDescription` はこちらにある)
- carve-tests-juce: `juce::juce_audio_processors` → `juce::juce_audio_processors_headless` +
  `juce::juce_graphics` (`src/visual` の `juce::Image` のため)。`juce_gui_basics` (5 TU)、
  `juce_gui_extra`、`juce_audio_processors` がテストのビルドから消えた

| | 修正前 | 修正後 |
|---|---|---|
| carve-tests-juce (time-trace) | 20 TU / 184 s | 13 TU / 110 s |
| carve-tests (time-trace) | 142 s | 115 s |
| テストだけのクリーンビルド (Debug、`./run.sh --test` / CI と同じ形) | 28.1〜31.4 s / 221〜229 s | 21.1〜26.6 s / 178〜194 s |

アプリ側は `tracktion_engine.h` が全部 include するので変わらない。

## 挙動が変わっていないことの確認

- carve-tests: Release / Debug とも全件パス (198 test cases, 40177 assertions)。
  `./run.sh --test` (新しい Makefile のビルドディレクトリ) でもパス
- carve-sync-tests: 全件パス (10 test cases, 1087 assertions)
- carve-render は決定的 (同じ曲は同じビット列) なので、修正前と修正後のバイナリで
  `--demo` とサンプル曲 4 曲を書き出して md5 を比べた: **5 曲ともビット一致**
- `--check-signal-path` / `--check-note-offs`: 終了コード 0、出力は一時ディレクトリ名以外同一
- `-DCARVE_USE_PCH=OFF` (Linux / Windows と同じ条件) でも carve / carve-render /
  carve-tests / carve-sync-tests が警告の増加なくビルドできる
- 警告: 既存の 5 件 (`tests/UtauMemoryBench.cpp` の暗黙変換 4 件、`tests/WavetableAnalysis.cpp` の
  deprecated 1 件) のみ。修正前のビルドでも出ている
- GUI (carve) はビルドとリンクまで確認。起動しての目視確認はしていない
- Linux / Windows の CI そのものは走らせていない。両方とも PCH は既定 OFF で、
  変わるのは `SongModel.h` の include だけ (上の PCH OFF ビルドで確認)

なお Debug の carve-tests は、修正前のバイナリでも終了時に
`*** Leaked objects detected: 8 instance(s) of class FFT` が間欠的に出る (終了コードは 0)。
今回の変更とは関係ない。

## 提案 (今回は直していないもの)

### P1. ヘッダに実装されたエディタを .cpp に移す (効果: 大、作業: 大)

`MainComponent.h` → `GeneratorWindow.h` → 各エディタ (`GabberKickEditor.h` 1104 行、
`ElectricBassEditor.h` 1074 行、`AcousticDrumsEditor.h` 1070 行、`PianoRollWindow.h` 2177 行、…)
がすべてヘッダに実装されているので、`MainComponent.cpp` が 137 個の自前ヘッダを読み、
それら全部のコードを `-O3` で生成している (オブジェクトの 84% が MainComponent 以外)。
UI のどのヘッダを触っても `MainComponent.cpp` (修正後も 9〜22 s) と `Main.cpp` が作り直しになり、
これがインクリメンタルの壁時計の下限になっている。

- 各エディタの実装を `XxxEditor.cpp` に移し、ヘッダはクラス宣言だけにする
- `GeneratorWindow.h` は各エディタの型を `std::unique_ptr<Component>` 越しに持てば
  エディタのヘッダを include しなくて済む
- 見込み: `MainComponent.cpp` は自前分 (16%) + JUCE 分に縮み、エディタ 1 つの変更は
  そのエディタの .cpp 1 本 (数秒) で済む。並列にも効く

### P2. `Main.cpp` から `MainComponent.h` を外す (効果: 中、作業: 中)

`Main.cpp` はメニューと起動のために `MainComponent` のメンバを十数か所呼ぶだけだが、
`MainComponent.h` 経由で 137 個のヘッダを読む (9.4 s、うちフロントエンド 8.1 s)。
メニューが使う操作だけの小さなインターフェイスか、`MainComponent.cpp` 側の生成関数を
用意すれば、UI ヘッダの変更で `Main.cpp` が作り直しにならない (CPU で約 8 s / 回)。

### P3. `SongModel.h` を分ける (効果: 中、作業: 大)

1843 行で 61 TU が include する。修正後でも `SongModel.h` の変更は 66 ステップ・CPU 108 s。
領域 (トラック / クリップ / パターン / テンポ…) ごとにヘッダを分け、使う側が必要な部分だけを
include するようにすれば、変更の波及が小さくなる。

### P4. run.sh の新しいビルドディレクトリを Ninja にする (効果: 小〜中、作業: 小)

修正後のクリーンビルドは Make `-j10` 94.8 s に対し Ninja 70.6 s。インクリメンタルでは差は
5% 程度。`ninja` があれば `-G Ninja` で configure するだけだが、既存の build/ を作り直す
ことになるので見送った。

### P5. Linux / Windows でも PCH を計測して有効にする (効果: 中、作業: 小)

`-DCARVE_USE_PCH=ON` で CI のビルド時間を比べる。MSVC で C3859 / C1076 が出たら `/Zm` を足す。
GCC は `-fpch-instantiate-templates` 相当がないので、Mac ほどは減らない見込み。

### P6. carve-tests の重複コンパイル (効果: 小〜中)

`build/` のように carve と carve-tests を同じディレクトリでビルドすると、
carve-tests-juce (110 s) と src/ の 25 ファイル (53 s) が carve-engine / carve-core と
別フラグでもう一度コンパイルされる。テストがエンジンをリンクしないのは意図どおり
(build-tests だけを作るときは carve-engine 394 s を払わずに済む) なので、今の形は妥当。
アプリだけ作るなら `cmake --build build --target carve` (run.sh はこれ) で払わない。

### P7. 開発用の最適化レベル (効果: 中、作業: 小、要相談)

PCH 後、自前コードの時間の 6 割強はバックエンド (`-O3`)。UI を触るだけの反復には
`-O1` 程度の構成 (test.yml の RelWithDebInfo + `-O1` と同じ考え方) を用意すると速くなる。
ただし DSP の実行速度が変わるので、既定は変えずに別のビルドディレクトリとして。

### P8. Spotlight の索引からビルドディレクトリを外す (環境)

計測中、`mds_stores` が 130% 前後の CPU を使い続けていた。システム設定の Spotlight の
プライバシーに worktree の `build*` / `CARVE_DEPS_DIR` / ccache のディレクトリを入れると、
ビルドと取り合う CPU が減る (今回は効果を計測していない)。

## 再計測の手順

```sh
# クリーンビルド (ccache なし)
cmake -B bt -G Ninja -DCMAKE_BUILD_TYPE=Release -DCARVE_USE_CCACHE=OFF
/usr/bin/time -p cmake --build bt --target carve carve-render carve-tests

# インクリメンタル
touch src/model/SongModel.h
/usr/bin/time -p cmake --build bt --target carve carve-render carve-tests

# 何がどれだけかかったか (ninja のログ: 開始 / 終了 ms、出力)
awk -F'\t' '!/^#/{printf "%7.1f %s\n", ($2-$1)/1000, $4}' bt/.ninja_log | sort -rn | head -30

# TU ごとの時間の内訳 (Chrome の chrome://tracing や Perfetto で開ける)
cmake -B bt-trace -G Ninja -DCMAKE_BUILD_TYPE=Release -DCARVE_USE_CCACHE=OFF \
      -DCMAKE_CXX_FLAGS="-ftime-trace -ftime-trace-granularity=200"
cmake --build bt-trace --target carve
#   → bt-trace/CMakeFiles/carve.dir/src/app/MainComponent.cpp.json など

# PCH の有無を比べる
cmake -B bt-nopch -G Ninja -DCMAKE_BUILD_TYPE=Release -DCARVE_USE_PCH=OFF

# ccache の効き (PCH を使うコンパイルが "Could not use precompiled header" に
# 入っていないこと)
ccache -z && cmake --build bt --target carve && ccache -s -v
```

他のビルドが同時に走っていると数字が大きく揺れるので、`uptime` の load average を
一緒に控え、比べたい 2 つを交互に流すこと。
