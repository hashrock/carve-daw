# AGENTS.md

コーディングエージェント向けの入口。ツールで強制できない判断と、変更ごとに回す検査だけを書く。
手順の詳細は [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) にある。ここと食い違ったら DEVELOPMENT.md が正しい。

## 変更したら回すもの

迷ったら `./run.sh --check-full`。

**main へは PR を作らず直接マージしてよい。** Mac でビルドが通り、`./run.sh --check` が通れば、`git merge origin/main` (rebase はしない) のうえで main に push する。CI の結果は待たない。Linux / Windows でしか落ちないもの (PCH が隠す `#include` 漏れ、基底クラスのメンバーと同名のローカル変数) は `--check` が手元で落とすので、CI は後追いの確認になる。push ごとの CI に macOS はない: `carve-sync-tests` と音の検査 (`carve-render --check-...`) は dmg を作るとき (`macos.yml`) まで CI では回らないので、下の表のとおり手元で回す。CI が落ちたら、気づいた人がすぐ main で直す。

| 変えたもの | 回すもの |
|---|---|
| どれでも | `./run.sh --check` (層・翻訳・孤立ファイル・ジョブ数・型の分岐・PCH なしのコンパイル・shadow・`carve-tests`。`spec/` を変えたときは Quint も)。clang-tidy は `--check-full`。PCH なしのコンパイルと shadow は `build/` の生成物を読むので、先に一度 `build` をビルドしておく |
| `src/model` | 上に加えて、該当するプロパティテストを多めに: `RC_PARAMS="max_success=2000" ./run.sh --test "<名前>"` |
| `src/sync`、undo / 保存まわり | `./run.sh --sync-test`。挙動を変えたら `spec/` の該当モデルも直して `scripts/check-specs.sh`。`spec/document.qnt` を変えたら `python3 scripts/quint-traces.py --spec document` でトレースを作り直す |
| carve-core の再生の制御 (`player.rs` の `Controller`・`Session`・コマンドの適用・差し替え・ループ・停止) | `cd carve-core && cargo test --release` (`trace_tests` が `spec/transport.qnt` のトレースを本物のプレイヤーで再生する)。挙動を変えたら `spec/transport.qnt` も直して `scripts/check-specs.sh spec/transport.qnt`、`python3 scripts/quint-traces.py --spec transport` と `--spec transport-app` (後のほうは `carve-sync-tests "[quint]"` が `CorePlayback` で再生する) |
| 指の操作 (`TouchUi.h`、`OneFinger`、`FingerEdit`、`TouchSettings`、`FingerReach`、`FirstFingerWait`、`LongPress`、`VolumeFaderPopup`、Playlist のドラッグの始まりと取り消し) | `carve-sync-tests "[two-finger],[touch-trace],[volume-popup]"` と `carve-tests "[finger-edit]"`。挙動を変えたら `spec/touch.qnt` も直して `scripts/check-specs.sh spec/touch.qnt`、`python3 scripts/quint-traces.py --spec touch` |
| 音声経路 (`src/plugins`、`src/voice`、`src/kernels`、`carve-core/src/singing`、ミキサー、`src/sync/Core*`) | `./run.sh --render --check-signal-path`、`--check-note-offs`、`--check-core-export`、`--check-core-playback`。音を変えないはずの変更は、main のビルドと WAV を `cmp` で比べる (DEVELOPMENT.md の「Sanitizer」の末尾) |
| 録音 (`src/sync/AudioRecorder`、`src/sync/Click`、`src/app/AudioRecording`、`AudioInput`) | `carve-sync-tests "[recorder],[recording]"`、`./run.sh --sanitize thread --sync-test "[recorder],[recording]"` (入力と出力とディスクが別のスレッド)。進み方を変えたら `spec/recording.qnt` も直して `scripts/check-specs.sh spec/recording.qnt` |
| Slate の音 (`carve-core/src/instruments/slate.rs`、`SlatePresets.cpp`) | `./run.sh --render --check-slate-level` (`--check-full` には入っていない) |
| オーディオスレッドで呼ばれる C++ のコールバックを足す・触る | 先頭に `CARVE_REALTIME_SCOPE;`。`./run.sh --sanitize realtime --render --demo out.wav` |
| ファイルの読み込み (`.carve`、`.ust`、MIDI、GIF、UTAU) | `scripts/fuzz.sh --replay`。直したら再現入力を `fuzz/corpus/` に置き、`scripts/fuzz.sh --seconds 60 <対象>` も回す (DEVELOPMENT.md「ファジング」) |
| Web 版 (`web/`)、またはそこへ移した C++ の規則 (曲の読み込み `SongLoad.cpp`・`LegacyInstruments.cpp`、配置を MIDI にする `ClipContent.cpp`・`TriggerContent.cpp`・`CoreSong.cpp`、UTAU の歌の頼み方 `UtauSinger.cpp`、UST と `.ustx` の取り込み `UstImport.cpp`・`UstxImport.cpp`・`UstSongImport.cpp`、歌うピッチの線 `Singing.h`、歌い手の交換 `SingerSwap.cpp`、クリップボード `NoteClipboard.h`・`PlaylistClipboard.cpp`、Break の切り分け `BreakModel.cpp`・`BreakAnalysis.cpp`、SFZ の読み取り `SfzFile.cpp`・`SfzKernel.cpp`、動画の行と絵 `QuickVideo.cpp`・`VisualNotes.cpp`・`SongOverlays.cpp`・`LogoEnding.cpp`、テンポ、型とつまみの表) | `scripts/check-web-song.sh` (アプリと Web 版が同じ曲・同じ音になるか)。`web/` を変えたら `cd web && CARGO_TARGET_DIR=../carve-core/target cargo test --release` と `scripts/web-app.sh --once && node web/check.mjs` も。対応は [web/README.md](web/README.md) |
| Android 版 (`android/`、`src/app/AndroidApp`・`FileChooser.h`、`src/base/AndroidBridge`、`JUCE_ANDROID` の分岐) | `cd android && ./gradlew :app:assembleDebug` と、エミュレータで起動して触る ([docs/android.md](docs/android.md))。CI では回らない |
| UI | `./run.sh --playground --story <名前> --snapshot` で前後を見比べる ([docs/ui-playground.md](docs/ui-playground.md)) |
| 文言 (`TRANS`) | `Translations_ja.h` に訳を足す。DAW / Carve の概念名 (Generator、Pattern、Mixer など) は訳さず英語のまま (ファイル冒頭の方針) |

RapidCheck が落ちたら、ログの `RC_PARAMS="reproduce=..."` をそのまま付けて再現する。シードに依存する失敗も、たまたまでは済ませない。

## 守ること

- **層**: `base ← kernels ← voice/visual ← model ← plugins ← sync ← export ← app`。下の層から上の層を `#include` しない (`scripts/check-layers.py`)。
- **型ごとの違いは表に書く**: ジェネレーターは `src/model/GeneratorTypes.cpp`、エフェクトは `src/plugins/EffectTypes.cpp`。型の名前で分岐するコードを増やさない (DEVELOPMENT.md「ジェネレーターの型を足す」)。
- **曲のツリーの子を undo なしで足したり消したりしない**: JUCE の undo 履歴は子を index で覚える。プロパティの書き換えや末尾への追加ならよい (`Generator::setInternalState` のコメント)。
- **未保存の判定は比べて決める**: フラグを立てない。`MainComponent::capturedDocument` と `model::isSameDocument`。
- **ビルドのジョブ数は必ず書く**: `cmake --build build --parallel 8`。素の `--parallel` は make で `-j` 無制限になる。
- **PCH**: Mac では JUCE のモジュール (`src/JucePch.h`) を PCH にしている。そのため `#include` の書き忘れが Mac のビルドでは見えない。`--check` の `scripts/check-no-pch.py` が、変えたソースを PCH なしで構文だけコンパイルして見つける。全部を確かめるなら `scripts/check-no-pch.py --all` か `-DCARVE_USE_PCH=OFF` のビルド ([docs/build-time-profile.md](docs/build-time-profile.md))。
- **警告はエラー**: 自前のターゲットでは switch・return-type・uninitialized・shadow がエラーになる。JUCE の基底クラスのメンバーと同じ名前のローカル変数 (`text`、`cursor` など) も、GCC と MSVC では shadow になる (private なメンバーも数える)。MSVC は、入れ子のクラスを囲むクラスのメンバーと同じ名前のローカル変数も shadow にする。Mac の clang は自分のクラスのメンバーしか見ないので、`--check` の `scripts/check-shadow.py` が残りを見る。
- **コードのコメントは英語**: 既存のコメントと同じく、なぜそうしたかを書く。ドキュメント (`docs/`) は日本語。
- **`LIVE()` は UI の数値を詰める間だけ**: 動いているアプリがソースの保存を拾う定数 (DEVELOPMENT.md「動いているアプリで UI の数値を詰める」)。メッセージスレッドでだけ読む。詰め終わったら素の数値に戻してコミットする。

## 規則と、それを守らせるもの

上の規則と、表の「変えたもの」ごとの検査を、何が落とすかで並べたもの。「なし」の行は、守らなくても何も落ちない。

| 規則 | 守らせるもの |
|---|---|
| 下の層から上の層を `#include` しない | `scripts/check-layers.py` (`--check`、CI) |
| 型ごとの違いは表に書く | `scripts/check-type-branches.py` (`--check`、CI)。ファイルごとの数が増えたら落ちる (減ったときは知らせるだけ) |
| ビルドのジョブ数は必ず書く | `scripts/check-build-jobs.py` (`--check`、CI) |
| Web 版のアイコンはアプリの割り当て (`IconButton.h`) から作る。文字や手書きの SVG で足さない | 割り当てとの食い違いは `scripts/generate-iconoir.py --check` (`--check`、CI)。文字や手書きの SVG を足しても落ちるものは**なし** |
| Web 版の画面のアニメーションは EaseOutQuint (CSS は `style.css` の `--ease`、JS は `1 - (1 - t) ** 5`)。動画の中身 (終わりのロゴなど) は、アプリと同じ動き | **なし** |
| `#include` の書き忘れ (PCH で隠れる) | `scripts/check-no-pch.py` (`--check`。変えたソースだけ)。全部は CI の `build-linux.yml` (Linux は PCH なし。main への push ごと) |
| switch・return-type・uninitialized・shadow | コンパイラ (自前のターゲットではエラー) |
| 基底クラス・囲むクラスのメンバーと同じ名前のローカル変数・引数 (GCC と MSVC だけが shadow にする) | `scripts/check-shadow.py` (`--check`。変えたソースだけで、`git add` 前の新しいファイルも入る。libclang で GCC と MSVC の規則を合わせたもの。ラムダの引数が外のローカルと同じ名前なのは**見つけない**: GCC だけがエラーにする)。全部は CI の Linux / Windows のビルド |
| JUCE の Mac / iOS だけの API (`String::convertToPrecomposedUnicode` など) は、`#if` の外で使わない | 手元では**なし** (Mac ではビルドが通る)。CI の `build-linux.yml` が main への push ごとに落とす。Windows でだけ落ちるものは、`windows.yml` (Nightly・手動・タグ) |
| `juce::String` の `begin()` / `end()` を `std::all_of` などに渡さない (イテレーターの型情報がなく、libstdc++ では通らない)。範囲 for か `containsOnly` を使う | 手元では**なし** (Mac の libc++ では通る)。CI の `build-linux.yml` |
| ファイル選択は `juce::FileChooser` でなく `FileChooser` (`src/app/FileChooser.h`) を作る (Android では選んだものにパスがなく、取り込んでから渡す)。フォルダーを選ばせる所は `appfiles::canChooseFolders` で囲む | **なし** |
| 文言は `TRANS` に、訳を `Translations_ja.h` に | `scripts/check-translations.py` (`--check`、CI) |
| 曲のツリーの子を undo なしで足したり消したりしない | Generator の Instrument 状態についてだけ、`carve-sync-tests "[quint]"` (Quint のトレースを、model と carve-core の `ModelInstances` で再生)。ほかの子は**なし** |
| 行のメニューと追加メニューの項目番号は `GeneratorController.cpp` の `MenuItem` に足す。数字を直に書かない (重なると、選んだものと別の操作が動く) | `carve-sync-tests "[generator-menu]"` (行のメニューだけ。番号の重なりと、選んだ楽器になること) |
| 指の操作の設定は `TouchSettings.h` の `meaningOf` でだけ読む (Playlist やピアノロールに設定ごとの分岐を書かない) | **なし**。どの設定でも崩れてはいけないことは `carve-tests "[finger-edit]"` と `spec/touch.qnt` の `initAny` が全部の組み合わせで見る |
| 未保存の判定は比べて決める | 「*」の判定は `carve-sync-tests "[quint]"` が実物の `isSameDocument` で確かめる。フラグを足しても落ちるものは**なし** |
| オーディオスレッドのコールバックの先頭に `CARVE_REALTIME_SCOPE` | 今あるのは `CorePlayback::audioDeviceIOCallbackWithContext`、`AudioInput` の同名の関数、`AudioRecorder` の `input` と `blockPlayed` で、そこには書いてある。新しいコールバックには**なし** (RTSan は nightly だけ) |
| テストで「何 ms 待ったからタイマーやメッセージが来たはず」としない (遅い CI では来ない) | **なし**。指の待ち時間と長押しは `tests/ManualGestureClock.h` で時計を進め、メッセージは `tests/MessagePump.h`、ほかは起きるまで待つ。`taskpolicy -b` を付けて回すと、遅い機械での失敗が手元で出る |
| テストを `--shard-count` で分けて並列に回すときは、全部を同じ並び順にする (並び順はプロセスごとの乱数なので、そのままだとどの分割にも入らないテストが出る) | `carve-sync-tests` は `main` が分割のときの乱数の種を揃える。`carve-tests` には**なし** (`--rng-seed 1` を付ける) |
| 送れるパネルに置く `juce::Slider` には `setViewportIgnoreDragFlag (true)` (ないと、指で動かすとパネルも送られる)。つまみは `RotaryDial` が自分で付ける | 詳細・トラック・SFZ のパネルは `carve-sync-tests "[finger-scroll]"`。新しいパネルには**なし** |
| 上のバーに足すボタンは `LeavesReturn` で包む (包まないと、クリックした後の Return が「先頭へ」でなくそのボタンをもう一度押す)。クリックすると鍵盤の対象になるパネルの `juce::Viewport` も Home を横取りする (`LeavesHomeViewport`) | 上のバーと Playlist とピアノロールは `carve-sync-tests "[return-to-start]"`。ほかのパネルには**なし** |
| 曲が鳴らした音は、鳴らした回数だけ離す (離鍵は `player.rs` の `send_releases` を通す。重なった音符は MIDI の離鍵が 1 つしかない) | carve-core の `release_tests`、`carve-sync-tests "[stuck-note]"` |
| テストは本物の設定 (`~/Library/Carve DAW`) を読み書きしない | `carve-sync-tests` の `main` が、全部のテストの前に `AppSettings::useFolder` で一時フォルダーに向ける。ほかの入口には**なし** |
| コードのコメントは英語 | **なし** |
| `LIVE()` はメッセージスレッドでだけ読む | Debug ビルドの jassert (アプリと Playground のウィンドウで監視が動いているときだけ) |
| 詰め終わった `LIVE()` は素の数値に戻す | **なし** (残っても `CARVE_LIVE_TWEAKS` が OFF の配布物ではただの定数) |

直されたら、その間違いを直したうえで、この表に行を足す。すでに行があって「なし」なら、二度目なので、同じ変更でいちばん上の段 (設計 → 型 → 直し方をエラーで示す検査 → テスト) で防ぐ。間違いが起こり得なくなった行は消す。

## よくある変更の手順

必要なときだけ読む。

- ジェネレーターの型を足す / エフェクトを足す: DEVELOPMENT.md の同名の節
- ジェネレーターをカーネルに切り出す: [docs/kernels.md](docs/kernels.md)
- 状態遷移のバグを疑うとき: `spec/` の Quint モデル ([spec/README.md](spec/README.md))
