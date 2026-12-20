# ビルド時間

ビルドの設定 (ジョブ数、PCH、ccache、ヘッダの分け方) がいまの形になっている理由と、
測り直す手順。2026-12-05 に計測して直した (`build-time-profile` と `header-split` の
ブランチ)。そのときの計測表と案の一覧は git の履歴にある
(`git log --follow docs/build-time-profile.md`)。

当時の効果 (carve + carve-render + carve-tests、Ninja、Release、Apple M2 Pro):
クリーンビルドは 95 s → 71 s、`SongModel.h` の変更は CPU 204 s → 108 s、
エディタのヘッダ 1 つの変更は 9〜10 s → 2〜3 s。リンク (ld-prime) は 3 本で 0.5 s
で、ボトルネックではない。

## `--parallel` には必ずジョブ数を渡す

`cmake --build` に数のない `--parallel` を付けると、Makefile ジェネレータでは `make -j` (無制限) になる。
10 コアの Mac でクリーンビルドの clang が最大 145 本同時に走り、sys 時間が 8 倍、
壁時計が `-j10` の 2〜3 倍になっていた。

- `run.sh`: `--parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-$(getconf _NPROCESSORS_ONLN)}"`
- `scripts/release.sh`: `--parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-$(sysctl -n hw.ncpu)}"`
- README / DEVELOPMENT.md / `scripts/package-linux.sh` の手順も数を付けている

## JUCE のモジュールのプリコンパイル (PCH)

`src/JucePch.h` (JUCE の audio_devices / audio_formats / audio_utils / dsp / gui_extra) を
`CARVE_USE_PCH` (Mac では既定 ON) で carve-core / carve / carve-render にプリコンパイルしている
(`target_precompile_headers`)。

もとは `tracktion_engine.h` (エンジンと JUCE の全体) を PCH にしていて、include する
自前ソース 1 本あたり約 3 秒のパースだった。tracktion を外した後 (M3 13d、2026-12-13) に
JUCE だけで測り直すと、1 本あたり PCH ありで 1.0〜3.2 秒、なしで 2.0〜4.2 秒
(`CoreRender.cpp` 1.2 / 2.3、`LiveSync.cpp` 1.0 / 2.0、`MainComponent.cpp` 3.2 / 4.2、
`SongModel.cpp` 1.6 / 2.2。M2 Pro、Release、2 回の速いほう)。まだ 1 本 0.6〜1 秒縮むので残している。

- ターゲットごとに 1 つ (定義が違うので共有できない)。1 ソースしかない
  carve-sync-tests には付けない
- `-fpch-instantiate-templates`: ヘッダ内のテンプレートを PCH 側で 1 回だけ
  インスタンス化する。CMake は Clang には付けるが AppleClang には付けないので明示した
- PCH を使わないソース: Objective-C++ (`.mm`) と、独自の数値フラグを持つ 2 ファイル
  (`VocalModel.cpp` / `VocalScore.cpp` の `-ffp-contract=off`)
- ccache との両立: 素の PCH では PCH を使うコンパイルが ccache で
  「Could not use precompiled header」になる。PCH を使うターゲットのランチャーにだけ
  `-Xclang -fno-pch-timestamp` と `sloppiness=pch_defines,time_macros` を付けている
  (`time_macros` は `__DATE__` / `__TIME__` を読むソースでは誤りになるが、自前コードには
  ない)。CI のように `-DCMAKE_CXX_COMPILER_LAUNCHER=ccache` が渡された場合も同じ
- Linux / Windows / iOS / Xcode ジェネレータでは既定 OFF (未計測。MSVC はこの大きさの
  PCH で `/Zm` が要ることがある。GCC には `-fpch-instantiate-templates` 相当がない)

**注意**: PCH は全ソースの先頭に入るので、JUCE の `#include` を書き忘れた
ソースも Mac ではビルドが通ってしまう。PCH のない Linux / Windows の CI で見つかる。
Mac で確かめるときは `-DCARVE_USE_PCH=OFF`。

### PCH と ccache: 別のチェックアウトで作られた PCH が返ってくる (2026-12-05 修正)

**症状**: 別の worktree で新しくビルドすると、PCH を使うコンパイルが
`malformed or corrupted precompiled file: 'could not find file '<別の worktree>/build/CMakeFiles/carve-core.dir/cmake_pch.hxx.cxx' ...` で失敗する。PCH を作った worktree は削除済み。

**原因**: clang の PCH は、作ったときの入力ファイルの絶対パスを持ち、読むたびにその存在と
サイズを確かめる。

1. PCH を作るコンパイルも ccache を通り、`base_dir` によりチェックアウト間で同じキーになる。
   最初に作ったチェックアウト A の `.pch` が B にそのまま返り、B はヒットしている間は気づかない。
   キャッシュミスした最初のコンパイルで PCH が読まれ、A が消えていれば失敗する
2. clang は PCH の入力ファイルも依存として出すので、PCH を使うコンパイルの ccache の
   manifest に A の `cmake_pch.hxx.cxx` の絶対パスが残る (`base_dir` の下でも相対にならない)。
   A を消すとこれらが全部ミスし、1. の PCH を読んで失敗する

**対策** (`scripts/ccache-pch-launcher.sh`、CMakeLists.txt の `carve_precompile_engine`):

- PCH を作るコンパイル (`-emit-pch`) だけ `base_dir` を外して ccache に渡す。キーにこの
  チェックアウトの絶対パスが入り、別のチェックアウトの PCH は返らない
- 作った後に `<pch>.sum` を書く: コンパイルの引数と、PCH の依存ファイルに並ぶ全ファイルの
  SHA-256 (チェックアウトのパスは `@CHECKOUT@` に置き換える)。PCH を使うコンパイルには
  `pch_external_checksum=true` を付け、PCH の代わりに `.sum` をハッシュさせる。PCH の
  バイト列はチェックアウトごとに違っても `.sum` は同じなので、共有される
- PCH を使うコンパイルには `ignore_headers_in_manifest=<ビルドディレクトリ>/CMakeFiles/<target>.dir/cmake_pch.hxx.cxx`
  も付け、原因 2 のパスを manifest に入れない (中身は CMake が書く固定のコメント 1 行)
- 代償: 新しいチェックアウトのウォームビルドは PCH 3 つを作る分 (約 6 s) 遅い

試して採らなかったもの: `-Xclang -fmodules-embed-all-files` (PCH は読めるようになるが、
依存出力 `.d` に A のパスが残り、A を消すと ninja が毎回作り直す)。PCH 作成だけ ccache を
通さない案 (PCH の中身がチェックアウトごとに違うので、PCH を使うコンパイルが一切共有されない)。

carve-playground の PCH (JUCE のヘッダ) はこの仕組みの外で、ccache は PCH の作成も利用も
キャッシュしない。そのためこの問題も起きない。

## GUI モジュールを `SongModel.h` とテスト用 JUCE に入れない

- `src/model/SongModel.h` は `juce_audio_processors_headless.h` を include する
  (`juce::PluginDescription` はこちらにある)。`juce_audio_processors.h` は
  `juce_gui_extra` / `juce_gui_basics` を連れてくるので、モデル層のテストまで GUI の
  ヘッダをパースしていた
- carve-tests-juce は `juce_audio_processors_headless` + `juce_graphics` (`src/visual` の
  `juce::Image` のため)。GUI モジュールが外れて 184 s → 110 s (time-trace)

## ヘッダに実装を書かない

エディタ群がヘッダに実装されていたため、UI のどのヘッダを触っても `MainComponent.cpp`
(9〜22 s) と `Main.cpp` が作り直しになっていた。

- エディタなどのメンバ関数の本体は `.cpp` に置く (ヘッダには宣言、コメント、1 行の本体、
  `constexpr`、データメンバだけ)。`GeneratorWindow.h` はエディタのヘッダを include せず、
  ポインタで持つものは前方宣言にする
- `Main.cpp` は `MainComponent.h` を include せず、`src/app/MainComponentActions.h`
  (メニューと起動が使う操作だけの抽象クラスと `createMainComponent`) を通す

`SongModel.h` の分割は見送った。依存する 74 TU のうち 45 TU が `Song` を名指しし、`Song`
はほぼ全部のクラスを持つので、分けても作り直しを免れる TU は 3 割弱にとどまる。効かせるなら、
`Song` を使わない TU (`PianoRollComponent` の周り、`voice/`、一部のテスト) が
`SongModel.h` を include しないようにする方向。

## carve-tests の重複コンパイルは意図どおり

`build/` のように carve と carve-tests を同じディレクトリでビルドすると、carve-tests-juce と
src/ のモデル層のファイルが carve-engine / carve-core とは別フラグでもう一度コンパイルされる。
テストがエンジンをリンクしないのは意図どおり (build-tests だけを作るときに carve-engine の
コンパイルを払わずに済む)。アプリだけ作るなら `cmake --build build --target carve`
(run.sh はこれ)。

## carve-core (Rust) は release でもインクリメンタルにする

carve-core は 1 つのクレート (約 4.5 万行) なので、release の既定 (incremental なし) では
どの `.rs` を変えてもクレート全体を型検査し直し、LLVM で最適化し直す。
`carve-core/Cargo.toml` の `[profile.release]` で `incremental = true` にしている (2026-12-20)。

計測 (`cargo build --lib --release --no-default-features`、CMake と同じ。Linux、4 コア):

| | クリーン | 1 ファイル変更後 |
|---|---|---|
| incremental なし | 16.9 s | 13.2〜14.2 s |
| incremental あり | 18.9 s | 1.5〜1.8 s |

Mac (Apple silicon、`--jobs 8`、`src/player.rs` の末尾に関数を足して 3 回。2026-12-21):

| | クリーン | 1 ファイル変更後 |
|---|---|---|
| incremental なし | 11.0 s | 7.0〜7.5 s |
| incremental あり | 11.0 s | 2.9〜3.2 s |

内訳 (`RUSTC_BOOTSTRAP=1 cargo rustc ... -- -Z time-passes`、incremental なし):
型検査と借用検査で約 2 s、メタデータ 1.4 s、LLVM の最適化とローカル ThinLTO で約 8 s。
incremental では変えた関数の属するコード生成単位だけがやり直しになる。

- `songs/` の 3 曲を `carve-core-render` で書き出した WAV は、あり / なしでバイト単位で
  同じ。書き出しの時間も同じ (`all-demo` 0.89 s)。Mac でも `songs/` の 4 曲で同じだった
- 配布物は従来どおり: `scripts/release.sh` が `CARGO_INCREMENTAL=0` を付ける
  (環境変数がプロファイルの設定に勝つ)。その代わり、同じ `build/` で開発用のビルドに
  戻ると、carve-core を 1 回作り直す。CI のうち `Swatinem/rust-cache` を使うジョブも
  `CARGO_INCREMENTAL=0` になる
- `target/` に `incremental/` が増える (約 250 MB)

試して採らなかったもの:

- `debug = "line-tables-only"` / `debug = 0`: 変更後の再ビルドが 1〜2 s 縮むだけで、
  incremental のあとでは誤差。`debug = 1` (スタックトレースの行番号) を残した
- Song を `from_str` ではなく `Value` 経由で読み、serde の生成コードを `from_value` の 1 系統に
  まとめる: LLVM IR が 4% 減るだけで、型の誤りの行・列がエラーメッセージから消える
  (`cargo llvm-lines` で測った。IR の約 3 割が serde の生成コード)
- クレートを分ける (DSP の基礎 / 楽器 / エフェクト / 再生と FFI): incremental で変更後の
  再ビルドはすでに 2 s を切っており、クレートをまたぐと `#[inline]` のない小さな関数
  (`libm` など、音声経路で毎サンプル呼ばれる) がインライン化されなくなる。
  クリーンビルドの並列度は上がるが、得るものに対して変更が大きい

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

# 別のチェックアウトの PCH が返っていないこと (このビルドディレクトリのパスだけが出る)
strings bt/CMakeFiles/carve-core.dir/cmake_pch.hxx.pch | grep -m3 cmake_pch.hxx
# 1 つのコンパイルがなぜミスしたか
CCACHE_LOGFILE=/tmp/ccache.log cmake --build bt --target carve
grep -E 'Using pch.sum|Result:' /tmp/ccache.log | sort | uniq -c
```

- 主指標は CPU 時間 (user + sys)。壁時計は他のビルドや Spotlight で大きく揺れる
- 比べたい 2 つ (修正前は `git archive HEAD` で展開したコピー) を交互に流し、`uptime` の
  load average を一緒に控える
- ccache を使う計測は `CCACHE_DIR` を一時ディレクトリに向け、ユーザーのキャッシュを汚さない。
  ccache ありのインクリメンタルは `touch` ではヒットするので、ヘッダ末尾に毎回違う
  `inline constexpr int` を足して実際の編集にする (計測後に戻す)
- 挙動が変わっていないことは、carve-render の書き出し (`--demo` とサンプル曲) の md5 が
  修正前後で一致すること、`carve-playground --snapshot-all` が一致することで確かめられる
