# Carve DAW 開発メモ

ビルド・テスト・CLI・配布の詳細と、実装上の判断の記録。README には最短の
手順だけを置いている。

## ビルドと起動

```sh
./run.sh                # ビルドして GUI 起動 (初回は JUCE 取得で ~300MB)
./run.sh --asan         # AddressSanitizer ビルドで起動
./run.sh --render ...   # ヘッドレスレンダラ (引数はそのまま渡る)
./run.sh --test         # プロパティテスト (モデル層)
./run.sh --sync-test    # プロパティテスト (エンジンに同期した結果)
./run.sh --playground   # UI Playground (コンポーネント単体の表示、下記)
./run.sh --check        # 速い検査一式 (下の「検査」)
./run.sh --check-full   # 大きな変更の前後に: --check + エンジンを使う検査とビルド確認
./run.sh --sanitize address --test   # テスト / レンダラを Sanitizer 付きで (下記「Sanitizer」)
```

素の CMake なら `cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build --parallel 8`。ジョブ数は省かないこと (Makefile では `-j` 無制限になる。[build-time-profile.md](build-time-profile.md))。

曲を鳴らし、書き出し、解析するのは carve-core (Rust、`carve-core/`) だけなので、ビルドには Rust (cargo、<https://rustup.rs>) が要る。carve-core はいつもリンクする (M3 段階 3 の 13c で tracktion の再生をやめ、13d で tracktion_engine をビルドから外した。[carve-core/docs/README.md](../carve-core/docs/README.md))。

Mac では JUCE のモジュール (`src/JucePch.h`) をプリコンパイルする (`CARVE_USE_PCH`、既定 ON)。PCH が
全ソースの先頭に入るので、JUCE の `#include` を書き忘れても Mac では通って
しまう。`./run.sh --check` の `scripts/check-no-pch.py` が、変えたソースを PCH なしで構文だけ
コンパイルして見つける (下の「検査」)。全部なら `scripts/check-no-pch.py --all` (8 並列で 40 秒ほど)
か `-DCARVE_USE_PCH=OFF` のビルドで (Linux / Windows は既定で OFF)。

ccache があれば自動で使い、`base_dir` でチェックアウト (worktree) 間でキャッシュを
共有する (`CARVE_USE_CCACHE`)。ただし PCH だけは共有しない。clang の PCH は作ったときの
`build/CMakeFiles/<target>.dir/cmake_pch.hxx(.cxx)` の絶対パスを持ち、読むたびに確かめるので、
別の worktree の PCH がキャッシュから返ると、その worktree を消した後に
`malformed or corrupted precompiled file: 'could not find file ...'` で失敗していた。
いまは `scripts/ccache-pch-launcher.sh` が PCH をチェックアウトごとに作り、パスを除いた
入力のハッシュ (`<pch>.sum`) を書く。PCH を使うコンパイルはこれをキーにして、チェックアウト間で
共有される。そのため新しい worktree の初回ビルドでは PCH 3 つを作る数秒が乗る。
詳細は [build-time-profile.md](build-time-profile.md#pch-と-ccache-別のチェックアウトで作られた-pch-が返ってくる-2026-12-05-修正)。
このエラーが修正前のブランチで出たら、`rm build/CMakeFiles/*/cmake_pch.hxx.pch` で
PCH を消し、`CCACHE_DISABLE=1 cmake --build build` で作り直す。

### Linux (Ubuntu 22.04/24.04)

Linux でビルドするには JUCE の依存パッケージが必要 (README の手順はここにしかない):

```sh
sudo apt-get install -y \
  libasound2-dev libfreetype-dev libfontconfig1-dev \
  libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev \
  libcurl4-openssl-dev

cmake -B build-linux -DCMAKE_BUILD_TYPE=Release
cmake --build build-linux --target carve carve-render --parallel $(nproc)
./build-linux/carve_artefacts/Release/Carve\ DAW
```

`./run.sh` も Linux と macOS の両方で動く。ビルド成果物は `build-linux/carve_artefacts/Release/`
にでき、`Content/` フォルダ、`THIRD_PARTY_NOTICES.txt` も
同じフォルダにコピーされる。動画の書き出しには実行時に ffmpeg が要る (同梱しない)。

Linux 配布物は `tar.gz` として CI (`build-linux.yml`) でビルドされ、GitHub Actions の
Artifacts からダウンロードできる。`v*` タグの push では、そのタグのドラフトの Release にも
添付される (Windows の zip と同じリリース)。配布物には以下が含まれる:
- `Carve DAW` (GUI アプリ)
- `carve-render` (ヘッドレスレンダラ)
- `Content/` (ファクトリードラムキットとドラムループ)
- `THIRD_PARTY_NOTICES.txt`

**Linux での既知の制限:**
- VST3 プラグインのホスティングは有効だが、Audio Units (AU) は macOS のみ
- オーディオは ALSA で再生する (JACK には対応していない。`JUCE_JACK` は 0 のまま)
- サンドボックスアクセス関連の機能は不要（macOS 専用）

ロゴを変更するときは `carve.svg` を編集して `python3 scripts/generate-icons.py` を実行する。
アプリ内ロゴ・アプリアイコン・Web 用ロゴと favicon を一括更新する（librsvg が必要。
macOS では `brew install librsvg`）。その後のビルドで macOS の `.icns` にも反映される。

## UI Playground

`src/app` のコンポーネントを、エンジンも曲も立ち上げずに 1 つずつダミーデータで表示する
Storybook 風の開発用アプリ (`carve-playground`)。carve-core をリンクしないので、
コンポーネントを 1 つ直してからの再ビルドは 1〜2 秒。

```sh
./run.sh --playground                          # ウィンドウ: 左でストーリー、上でバリエーションを選ぶ
./run.sh --playground --story PhonemeBand      # 指定したストーリーを開いて起動
./run.sh --playground --list                   # ストーリーとバリエーションの一覧

PG=build/carve-playground_artefacts/Release/carve-playground.app/Contents/MacOS/carve-playground
$PG --story Knob --variant Values --snapshot knob.png   # ウィンドウを出さずに PNG を書いて終了
$PG --snapshot-all shots/                               # 全ストーリーを PNG に
```

GUI の変更を確かめるときは、アプリを起動して画面を操作する前にまずこれで
スナップショットを撮る (画面にもアクセシビリティ権限にも触れない)。ストーリーは
`src/playground/stories/*.cpp` に `CARVE_STORY ("Group", "Name") { story.add (...); }` を
書けば増える (CMakeLists.txt の変更は不要)。設計・載せ方・どのコンポーネントが
載せられるかの分類・ビルド時間は [ui-playground.md](ui-playground.md)。

Playground は CI (`test.yml`) と `./run.sh --check-full` でビルドだけ確かめている。
コンポーネントの API を変えたら、手元でも `cmake --build build --target carve-playground` を通しておくと早い。

### ショートカットを足す

ユーザーが変えられるキーは `src/app/Shortcuts.h` の `Command` と、`Shortcuts.cpp` の表 (`definitions()`) に
1 行足す。設定画面の行、保存、重なりの判定はこの表から作られる。

- キーを受けるところは `key == juce::KeyPress (...)` ではなく `shortcuts::matches (key, Command::...)` と書く
- 文言にキーを書くときは `TRANS ("Draw (<drawTool>)")` のように id を `<>` で囲む。`IconButton` の
  ツールチップと `ShortcutHelpBar` は表示のたびに今のキーへ置き換える。ほかは `shortcuts::fill` を通す
- ドラッグ中の修飾キーは `SelectionModifiers.h` の関数で聞く (`mods.isCommandDown()` を直接見ない)。
  文言では `<copyKey>` / `<snapKey>` / `<selectKey>`

## 動いているアプリで UI の数値を詰める (`LIVE()`)

余白・角の丸み・色などの定数を `LIVE()` で包むと、起動中のアプリ (または Playground のウィンドウ) が
ソースの保存を拾って、再ビルドなしで描き直す。エージェントが `LIVE (12)` を `LIVE (16)` に書き換えて
保存すれば、0.3 秒ほどで画面に出る。

```cpp
#include "base/LiveTweaks.h"

auto padding = LIVE (12);
auto radius  = LIVE (6.0f);
auto colour  = juce::Colour (LIVE (0xff333333));
```

- **効くとき**: CMake のオプション `CARVE_LIVE_TWEAKS` が ON のビルドだけ。手元のビルドは既定で ON
  (Release でも)。CI (環境変数 `CI` がある)・App Store・iPad では OFF で、`scripts/release.sh` も OFF にして
  ビルドする (そのあと手元の `build/` に戻すには `cmake -B build -DCARVE_LIVE_TWEAKS=ON`)。
  OFF のとき `LIVE(x)` はただの `(x)` で、コストはない。つまり**ソースに書いてある数値がそのまま出荷される値**。
- **使い方**: 数値を書き換えて保存するだけ。保存されるたびにアプリのログ (標準エラー) に
  `LIVE: Knobs.h:145 = 0.4` のように出る。書けるのは数値リテラル: 整数・負の数・`6.0f`・`1e3`・`0xff333333`
  (型は書いたリテラルのもの)。
- **ビルドし直すとき**: `LIVE()` を足したり消したりしたら。そのファイルは「形が変わった」とログに 1 回出て、
  ビルドし直すまで値は変わらない (どの `LIVE()` がどれか取り違えないため)。ほかの行を足したり消したりするのは
  構わない (ファイルの中で何番目の `LIVE(` かで対応づけている)。1 行に `LIVE()` は 1 つまで (2 つあると見分けられず、
  その行は追わない)。
- **メッセージスレッドだけ**: UI のコード (`resized()`・`paint()` など) で使う。オーディオスレッドでは使わない。
  値は同期なしで書き換わる (Debug ビルドでは別のスレッドから読むと jassert)。
- **詰め終わったら**: `LIVE (16)` を `16` に戻してコミットする。値はもうソースに入っているので、外すだけでよい。
  残しても OFF のビルドでは害はないが、main の UI コードには残さない。
- **仕組み**: 呼び出し箇所ごとの static がファイル名と行で登録され、そのファイルの `LIVE(` を順に数える
  (コメント・文字列・`#` の行は飛ばす)。監視は `src/app/LiveTweaksWatcher.h` のタイマーが 300 ms ごとに
  ファイルの更新時刻を見て、変わっていれば読み直し、全ウィンドウに `resized()` と `repaint()` をかける。
  アプリと Playground のウィンドウで動く (Playground の `--snapshot` では動かない)。
  本体は `src/base/LiveTweaks.h`、テストは `tests/LiveTweaksTests.cpp`。

## ジェネレーターを単体で開発する (カーネル)

ジェネレーターとエフェクトの説明 (パラメーターの表、状態の形) は `src/kernels/<名前>/` にあり、音は carve-core が
鳴らす。Wavetable はエディタごと UI Playground で動かせる (`WavetableEditor`)。詳細は [kernels.md](kernels.md)。

## テスト

Catch2 + RapidCheck による property-based test。既定で有効なので、追加のフラグなしに走る。

```sh
./run.sh --test                       # ビルドして全プロパティを実行
./run.sh --test "[song]"              # タグで絞る (Catch2 の引数はそのまま渡る)
```

プロパティは既定で各 100 ケース。強く回したいときや反例を再現したいときは RapidCheck の環境変数を使う:

```sh
RC_PARAMS="max_success=20000 max_size=200 seed=1" ./run.sh --test
```

テストは 2 つに分かれている。`--test` はモデル層 (エンジンをリンクしないので速い)、
`--sync-test` は**モデルをエンジンに射影した結果**を見る。後者が見張っているのは
「ジェネレータ / リターン / マスターという 3 種類の持ち主を、ある場所では全部
列挙して別の場所では 2 つしか列挙していない」という種類のバグで、実際にそれで
出たバグが 3 件ある (マスターのエフェクトが保存されない・リターンのエフェクト
エディタが即閉じる・マスターの 4 個目のエフェクトが無言で消える)。

不変条件は `sync::findSyncProblems` 1 か所に書いてあり、**Debug ビルドでは同期の
たびに assert される**。つまり Debug で GUI を触っているだけでこの種のバグを
探していることになる。

対象は「モデル層の算術」「ドキュメントの編集操作（undo/redo・XML 往復を含む）」「ピアノロールのノート移動ジェスチャ」と、エンジンなしで回せる DSP・合成の単体テスト（Ducker、Wavetable、物理モデルの楽器と歌声、UTAU の合成、Flipbook など）。エンジン（carve-core）と GUI コンポーネントは対象外で、テストバイナリは engine をリンクしない。フェッチを避けたいときは `-DCARVE_BUILD_TESTS=OFF`。

エンジンを通す検査と計測は `carve-render` の次のコマンド (`carve-render` を引数なしで起動すると一覧が出る)。

- `carve-render --check-note-offs`（`tests/CorePlaybackCheck.cpp`）。carve-core の再生中にノート・クリップ・パターンを消して、鳴っていた音が止まるかを、検査用のオーディオデバイス (`tests/ManualAudioDevice.h`) でブロック単位に回して確かめる。次の配置の手前で無音になっていれば止まっている (伸ばしたノートが聞こえるシナリオで、この窓が鳴りっぱなしを聞き取れることも確かめる)。続けて、歌い手 (UTAU、Modelled Voice の日本語と英語) を歌っている途中で止めて、止まるかを確かめる。歌い手の音はノートではなくトリガー (SysEx) が始めるので、ノートオフでは止まらない。停止とシーク (ループの折り返しは除く) のあと、carve-core はリリースに続けて `Event::Halt` を送り、歌い手はそこで歌をやめる (ライブで押したままの鍵盤は鳴り続ける。0.34 では tracktion の all-notes-off が止めていた)。フレーズの頭、途中、ノートのつなぎ目、長いノートのリードインと途中で止め、シークも試し、0.5 秒後からの 0.5 秒が、止めなかったとき (対照) より 25 dB 以上小さければ止まっている。Modelled Voice の部屋の響き (2.3 秒で 60 dB) はその窓にも残る。終了コードは失敗したシナリオ数。
- `carve-render --audition-presets <フォルダ> [絞り込み] [--compare <前のフォルダ>] [--state <ファイル>...]`（`tests/PresetAudition.cpp`）。内蔵音源のファクトリープリセットを 1 つずつ、役割に合うフレーズ (キットはビート、ベースはライン、鍵盤は和音とメロディ、歌声は歌詞つきの旋律) で WAV に書き出し、ピーク・最大 400ms の RMS・200Hz 以下の割合・レンダー時間 (実時間比) を表にする。フォルダには `presets.md`、`presets.json`、全行にプレーヤーの付いた `index.html` が入る。読み込んだプリセットが自分自身と認識されるかも見る。終了コードは無音・クリップ・認識漏れの数。プリセットを足したり音源の音量を変えたりしたら回す。
  - `--compare <前のフォルダ>`: 前の実行と比べ、プリセットごとに「バイト単位で同じ / 変わった (差の最大値と、ピーク・RMS・低域の差) / 新しい / なくなった」を出す。`index.html` は前後のプレーヤーを並べ、「変わったものだけ」に絞れる。DSP やプリセットを直す前に一度書き出しておき、直したあとに `--compare` で回すと、音が変わったものだけが分かる。
  - ファクトリープリセットは `src/plugins/presets/<楽器>Presets.cpp` に楽器ごとに分かれている (1 つを直すと再ビルドはそのファイルだけ、約 2 秒)。適用と認識の仕組みは `src/plugins/FactoryPresets.cpp`。
  - `--state <ファイル>`: ファクトリープリセットの代わりに、曲から抜いた `<PLUGIN type="...">` 要素や `.carvepreset` を同じフレーズ・同じ測り方で鳴らす (何度でも指定できる)。古い曲の `type="4osc"` は、曲を読むときと同じく Slate に移し替えて鳴らす。
- `carve-render --check-slate-level`（`tests/PresetAudition.cpp`）。Slate の既定の音・ファクトリープリセット全部・古い曲の 4OSC の音を `--audition-presets` と同じフレーズで 32 回ずつ鳴らし、平均の音量が v0.34 の 4OSC と 0.5 dB 以内かを見る。4OSC はノートごとに発振器の位相を乱数で決めていたので、ユニゾンや和音のプリセットは 1 回ごとに最大 4 dB ほど揺れる。参照値は v0.34.1 で 32 回鳴らした平均 (取り方はソースのコメント)。マスターフェーダーの既定値が 0.34 のあとで -3 dB から 0 dB に変わったので、その 3 dB を足して比べる。終了コードは外れた数。Slate の DSP を触ったら回す。
- `carve-render --check-utau-resynthesis <音源フォルダ>`（`tests/UtauResynthesis.cpp`）。2 句 12 ノートの歌を実際の UTAU 音源で、アプリと同じく編集のたびに carve-core に渡す曲を作り直して (`tests/SongPreparer.h`) 歌わせ、ノートごとの値・歌詞・声のつまみ・描いたピッチ・Undo を 1 つずつ変えて、合成し直したノート数が「その編集で変わりうるノート」と一致するかを見る。続けてレーンのドラッグとピッチのペンを 60 Hz で再生し、送った数・合成した数・未着手で捨てた数・ワーカーの CPU 時間を出す。480 ノートのパートで、1 回の同期で全ノートをなめる処理 (どのノートを合成し直すか決める) のメッセージスレッドでの時間も出す。終了コードは想定外の件数。合成のキー (`UtauPlugin::prepare`) や間引き (`flushQueued`) を触ったら回す。
- `carve-render --sing-english <out.wav> "<歌詞>"`（`tests/EnglishSinging.cpp`）。英語の歌詞を歌詞欄と同じ規則で 1 音節 1 ノートに切り、簡単な旋律に載せて Modelled Voice (EN) で書き出す。各ノートの音素がノート頭から何 ms に置かれるか (`voice::vocal::describePart`、音素帯が描くもの) を表にし、同じ曲を WAV の隣に `.carve` で残す (開くと音素帯が見られる)。終了コードは無音か読めないノートがあれば 1。英語の音素処理 (`src/voice/EnglishLyric.*`・`VocalScore.cpp` の英語部分) を触ったら聴いて確かめる。
- `carve-render --sing-utau <音源フォルダ> <out.wav> "<歌詞>"`（同じファイル）。上と同じことを UTAU 音源で行う。歌詞の切り方は音源で決まる (日本語、ARPAsing の英語、ハングルの韓国語 CVVC)。ノートごとに使う録音と、その開始・アンカー・終わりを表にする。韓国語 (`src/voice/Korean.*`) を触ったら回す。
- `carve-render --check-signal-path`（`tests/SignalPathChecks.cpp`）。テスト信号 (インパルス・サイン・ピンクノイズ・ノイズバースト) をオーディオクリップで流し、書き出しと同じレンダーを通して元の信号と比べる。見ているのはフェーダー / マスター / グループ / センドのゲイン (±0.02dB)、2 系統の加算、両パン則、サンプルレート変換 (歪み -100dB 以下・15kHz で ±0.1dB・遅延 0)、ピッチシフターの遅延補償、挿入直後の Saturation / Distortion の音量、Compressor と EQ が効くこと、新規 Slate の音色と立ち上がり。どれもかつて壊れていた箇所で、各ケースのコメントに経緯がある。終了コードは失敗した項目数。音声経路を触ったら回す。
- `carve-render --check-reinitialise`（`tests/ReinitialiseCheck.cpp`）。Carve の楽器と内蔵エフェクトを 1 種類ずつ、carve-core が書き出しや Mix Check の解析で作るのと同じ形 (`makeCorePlugin`、Shared は自分のもの) で作り、同じ入力で 3 通りに鳴らしてサンプル単位で比べる: 新しいインスタンス、それを prepare し直したもの、2 つ目の新しいインスタンス。解析は同じ曲を何度も書き出すので、カーネルに残る状態 (鳴り残ったボイス、ノイズの乱数の位置) やインスタンス同士で共有する状態があると、同じ曲を測るたびに結果が変わる。終了コードは違った種類の数。歌い手 2 種と Ducker は sync が渡す Shared からしか鳴らないので、外部プラグインと一緒に「確かめていない」と出す。tracktion の殻でやっていた 4 通り目 (initialise したまま `reset()` だけ) は、殻がなくなったのでやめた (carve-core は prepare のたびにカーネルを作り直す)。
- `carve-render --check-core-export [song.carve]`（`tests/CoreExportCheck.cpp`）。書き出しウインドウとバウンスと同じ経路 (`app::RenderJob`) で、曲全体・途中からの範囲・ジェネレーターごとのステムを書き出す。曲を渡さなければサンプル曲と検査用の曲 (ミュートしたトラックのリミッター、SoundFont) を回し、tracktion が最後に書き出した音と比べる (`tests/references/core-references.json`。0.1 秒ごとの音量が 0.1 dB 以内で、長さが同じ)。この参照は tracktion がまだ書き出せたビルド (4ed7386) で `CARVE_WRITE_CORE_REFERENCES=1` を付けて作ったもので、もう作り直せない。意図して音を変えたシナリオは `CARVE_WRITE_CORE_REFERENCES=core` で carve-core の音から書き直す (以後は tracktion とではなく、変わっていないことの検査になる)。同じファイルに `--check-core-playback` の再生の参照 (`playback / <曲>`) もあるので、サンプル曲の音を変えたら両方の検査をこの変数付きで回す。参照は Mac で作ったもので、Linux と Windows も同じ参照と 0.1 dB 以内で比べる。OS で音が違ったら、別の参照を作らずに原因を探す (以前の Back Room と Upstream の違いは、同じ拍の音の順番を `std::sort` に任せていたためだった)。終了コードは失敗した検査の数。
- `carve-render --check-core-playback [song.carve]`（`tests/CorePlaybackCheck.cpp`）。carve-core の再生を検査用のオーディオデバイスでブロック単位に回し、tracktion が最後に鳴らした音 (同じ参照ファイル) と、その曲の書き出し (レイテンシ分ずらしてサンプル単位、プラグインが先に走って LFO がずれる曲は 0.1 秒ごとの音量で 0.5 dB 以内) と比べる。再生中に同じ曲を渡し直しても、解析を走らせても 1 サンプルも変わらないこと、書き出しのための一時停止、フェーダー、ループ、停止中の無音、鍵盤もここで確かめる。終了コードは失敗した検査の数。
- `carve-lab <song.carve>`（`src/app/lab/`、`cmake --build build --target carve-lab --parallel 8`）。ミックスのつまみで何が変わるかを、聞かずに目で確かめるための試作アプリ。本体には入らない。曲を一度全部書き出してエフェクトの手前の音をとっておき、つまみを回すたびにそこから書き出し直す (数十 ms)。書き出し直すのはつまみを回したトラックと、そのトラックをサイドチェーンで聞くトラックだけで、ほかは前回のフェーダー後の音を写す。低域の時系列 (LOW を付けた 2〜3 トラックを重ね、どの瞬間にどれが帯域を取っているか、3 dB 以内で取り合っているかと、帯域ごとの割合)、トラックのダイナミクス (エフェクトの前と後、その差)、切り替えで出すピアノロール (音高に揃えたスペクトルとノートごとの音量の帯) を、つまみを回す前 (ドラッグの始まりか Pin で固定) と重ねて描く。サイドバーからトラックにエフェクトを足せる。`--snapshot out.png [--track N] [--low A,B] [--roll] [--add <type>] [--knob K,P] [--view 開始秒,終了秒]` でウインドウを出さずに画像を書いて終わる。
- `carve-render --analyse-wavetables <フォルダ>`（`tests/WavetableAnalysis.cpp`）。ファクトリーのウェーブテーブルごとに Position に沿った変化を測り、スイープとベロシティ違いを WAV に書いて `report.html` にまとめる。テーブルやプリセットを足したら見る。

#### te::Engine なしにしたときにやめた検査 (M3 段階 3 の 13d-1)

テストは te::Engine も Edit も作らない。Edit と比べていた検査は、model と carve-core で書き直すか、次の理由でやめた。

- `carve-sync-tests` の EditSync だけを見ていたもの: 「ジェネレーターが生きている楽器を保つ」「テンポマーカーの軽い経路」「テンポマップが Edit と同じ」「オートメーションが tracktion と同じ」「軽い経路のあとの再同期」。どれも EditSync の内部の振る舞いで、carve-core は曲を毎回まるごと作り直す (`coreSongOf`)。曲がどう鳴るかは、`SyncProperties.cpp` の `coreSongProblems` (トラック・チェーン・グループ・センド・リターン・マスター) と、`--check-core-playback` / `--check-core-export` の参照との比較で見る。
- `LoopInfoTests` の tracktion との比較: tracktion が返していた値を、最後に回したときの結果として表に書き込んだ (`tracktionSaid`)。`CARVE_LOOPINFO_DIR` で手元の素材を tracktion と比べる口は消した。
- `--check-reinitialise` の「`reset()` だけ」: 上の項目のとおり。

### Sanitizer

`carve-tests` / `carve-sync-tests` / `carve-render` を Sanitizer 付きでビルドして走らせる。
`--sanitize <種類>` を `--test` / `--sync-test` / `--render` の前に置く。

```sh
./run.sh --sanitize address --test                      # ASan + UBSan (build-sanitize)
./run.sh --sanitize address --sync-test
./run.sh --sanitize thread --sync-test                  # TSan (build-tsan)
./run.sh --sanitize thread --render --check-signal-path
./run.sh --sanitize realtime --render --demo out.wav    # RTSan (build-rtsan、Homebrew の LLVM)
```

- 種類ごとに専用のビルドディレクトリを作り、JUCE まで含めて全部を計装する (一部だけだと ASan のコンテナ検査や TSan の happens-before が誤る)。Debug なので JUCE の推奨フラグで `-O0` になり、遅い。エンジン込みのフルビルドは 1 種類あたり数 GB・数分〜20 分。使い終わったら `rm -rf build-sanitize build-tsan build-rtsan`。
- フラグと実行時オプションは `scripts/sanitizers/sanitize-env.sh` 1 か所にある (CI もこれを `source` する)。`*SAN_OPTIONS` を自分で設定すると、スクリプトの既定のあとに足される (後ろが勝つ)。
- **address**: `-fsanitize=address,undefined -fno-sanitize-recover=all`。UBSan も 1 件で止まる。致命的な UBSan の検査は実行時に抑制できないので、JUCE 側の指摘はコンパイル時の ignorelist (`scripts/sanitizers/ubsan-ignorelist.txt`) に理由つきで書く。ファイルのハッシュがコンパイル行に載るので、書き換えると次の `./run.sh` で全部が再コンパイルされる (ccache にも `CCACHE_EXTRAFILES` で渡している。`-D` だけだと ccache のプリプロセッサモードはキーに含めず、古い ignorelist のオブジェクトが返ってきた)。LeakSanitizer は macOS では動かないので、Linux でも切ってそろえている (リークは fuzz が Linux で見る)。Apple のフレームワークの中だけで起きる ASan の指摘は `scripts/sanitizers/asan.supp` で抑制する (`src/` のフレームを含むものは直す)。ASan の init-order 検査 (`check_initialization_order`) は既定どおり切ってある: ヘッダで定義した `juce::Identifier` (モデルの ID など) が起動時に `juce_Time.cpp` の動的初期化される `juce::Atomic` (中身は 0) を読むためで、JUCE 側の順序の問題で無害。
- **thread**: `halt_on_error=1`。抑制は `scripts/sanitizers/tsan.supp` (JUCE 内部のレースだけ、理由つき。`src/` のフレームを含むものは直す)。Mac では `-Wl,-no_compact_unwind` でリンクする。TSan は例外が通り抜けるときに `__tsan_func_exit` を呼ぶ着地点を関数ごとに足し、自分の personality routine を持たない関数には `___gcc_personality_v0` を使う。C++・Objective-C・carve-core (Rust) の `rust_eh_personality` と合わせて 4 つになり、Apple の compact unwind は 3 つまでしか持てないので、ld がリンクを断っていた (carve-core が必須になってから)。compact unwind の情報がなくても、例外の巻き戻しは `__eh_frame` (DWARF) を読んで動く。遅くなるのは throw だけ。ASan と RTSan は 4 つ目を足さないので、そのままリンクできる。
- **Linux** でも同じコマンドで動く (コンパイラは clang。RTSan は `CARVE_LLVM_PREFIX=/usr/lib/llvm-20`)。Nightly は `carve-sync-tests` 以外をこれで回す。
- **realtime**: RealtimeSanitizer は LLVM 20 以降にしかなく、Apple の clang にはないので Homebrew の LLVM (`brew install llvm`、`CARVE_LLVM_PREFIX` で別の場所も可) でビルドする。SDK を明示し、ar / ranlib は Apple のもの、libc++ のヘッダは SDK のもの (Homebrew のは実行時の system libc++ より新しい。ヘッダはライブラリに合わせる)。既定は最初の違反で失敗終了。全部を一覧したいときは `RTSAN_OPTIONS=halt_on_error=0` (違反のスタックをそれぞれ 1 回ずつ出し、終了時に件数を出す)。

#### オーディオスレッドのリアルタイム安全性 (RTSan)

オーディオデバイスのコールバック (`CorePlayback::audioDeviceIOCallbackWithContext`) の先頭に `CARVE_REALTIME_SCOPE;` (`src/base/RealtimeScope.h`) を置いている。RTSan ビルドではそこからブロックの終わりまで (carve-core とそこから呼ぶカーネル・ボイス・JUCE も含めて) がリアルタイム文脈になり、malloc・ロック・ブロッキングなシステムコールがスタックつきで報告される。それ以外のビルドではマクロは何もしない。

- `[[clang::nonblocking]]` でなくスコープにしたのは、属性が関数の型の一部で、JUCE のコールバックは属性なしで宣言されているため。スコープは属性の計装と同じ `__rtsan_realtime_enter/exit` を呼ぶ。
- オーディオスレッドで呼ばれる C++ のコールバックを足したら、先頭に `CARVE_REALTIME_SCOPE;` を置く。意図してブロックする呼び出しを残すときは `CARVE_NON_REALTIME_SCOPE;` で囲み、理由を書く。
- オーディオスレッドから別スレッドを起こすのに `juce::WaitableEvent::signal()` は使わない (mutex を取って condition variable を broadcast する)。これ用にあった `carve::RealtimeWake` は、使っていた Modelled Drums と一緒に消した。要るようになったら git の履歴から戻す。
- 確かめたもの (2026-12): `--demo`、`--sample 1`〜`4`、`--audition-presets` (全 126 プリセット)、`--check-signal-path`、`--check-note-offs` (ホスト型デバイスでのライブ再生経路)、`--check-utau-resynthesis`、自前エフェクト全部を挿した曲。出たのは 2 件で、どちらも直した: Acoustic Drums の `getPadForNote` の関数内 static (初回の guard が mutex を取る) と、Modelled Drums (いまはない) の `Kit::Renderer::wake()` の `WaitableEvent::signal()`。tracktion / JUCE 内部の違反は、自前のスコープの中では出ていない (`scripts/sanitizers/rtsan.supp` は空)。Reference Player は素材が要るので回していない。SoundFont と Break は、`--check-reinitialise` が素材を渡すようになったので、それで回す (2026-12-12 に 0 件にした)。
- 直したら音が変わっていないことを確かめる: main のビルドと `--audition-presets` / `--sample` / `--demo` の WAV を `cmp` で比べる。

## 検査

CI (`.github/workflows/test.yml` ほか) と同じ検査を手元で 1 コマンドで回せる。途中で失敗しても
最後まで回し、失敗したものを最後に並べる (終了コードは失敗があれば 1)。

```sh
./run.sh --check        # 速い
./run.sh --check-full   # --check + エンジンを使うもの
```

### main へのマージ

PR は作らず、main に直接マージする。Mac でビルドが通り、`./run.sh --check` が通ったら
`git fetch && git merge origin/main` (rebase はしない) をして、もう一度確かめてから
`git push origin HEAD:main`。CI の結果は待たない。CI は push のあとに走る確認で、
落ちたら気づいた人がすぐ main で直す。

CI の Linux / Windows のビルドでしか落ちなかったものは、`--check` が手元で落とすようにしてある
(`check-no-pch.py` と `check-shadow.py`)。新しい種類の「CI でだけ落ちる」に出会ったら、
直したうえで同じように手元の検査を足す (AGENTS.md の「規則と、それを守らせるもの」)。

`--check` の中身:

- `scripts/check-layers.py`: 下の層が上の層を `#include` していないか (「レイヤ構成」)
- `scripts/check-translations.py`: 訳の抜けとマーカーの食い違い
- `scripts/check-orphans.py`: どのターゲットもコンパイルしない `.cpp` / `.mm` と、どこからも
  `#include` されないヘッダ。移動や削除の取り残しを見つける。意図して残すものはスクリプトの
  `EXCEPTIONS` に理由つきで足す
- `scripts/check-build-jobs.py`: `cmake --build` の `--parallel` (または `-j`) にジョブ数がないもの。
  スクリプト・ワークフロー・ドキュメント・コメントのどれでも落とす。数がないと make は `-j` 無制限になり、
  次の人がそのコマンドを写す ([build-time-profile.md](build-time-profile.md))
- `scripts/check-type-branches.py`: Generator / Effect の型の名前で分岐するコード
  (`generator.isUtau()`、`getType() == Generator::...Type`) が、ファイルごとに増えていないか。
  違いは型の表 (`GeneratorTypes.cpp`、`EffectTypes.cpp`) に書く (「ジェネレーターの型を足す」)。
  数が減ったときは知らせるだけで、落とさない (気づいたらスクリプトの `BASELINE` を下げる)。例外はその行に理由・期限・承認者を書く
- `scripts/check-no-pch.py`: origin/main から変えたソース (変えたヘッダは隣の `.cpp` で) を、
  ビルドと同じコマンドから PCH だけ抜いて `-fsyntax-only` でコンパイルする。Mac の PCH が隠す
  `#include` 漏れを、CI の Linux / Windows のビルドより先に見つける。
  `build/compile_commands.json` とビルドが生成するヘッダ (`CarveInstrumentData.h` など) を読むので、
  `build` を一度ビルドしておく。1 ファイル 1〜3 秒、8 並列。`--all` で全部 (40 秒ほど)
- `scripts/check-shadow.py`: 同じソースを libclang (Homebrew の llvm、Linux なら `python3-clang`)
  で読み、メソッドの中のローカル変数・引数が、そのクラス・基底クラス (JUCE のも、private も)・
  囲むクラスのデータメンバーと同じ名前でないかを見る。GCC の `-Wshadow` と MSVC の C4458 は
  これをエラーにするが、Mac の clang は自分のクラスのメンバーしか見ない。規則は CI で実際に
  落ちたものと、今の main が両方で通ることに合わせた: static メソッドは見ない、ラムダは中の
  メソッドとして見る、囲むクラスのメンバーは MSVC に合わせて見るがコンストラクタの引数は
  見ない、`#pragma GCC diagnostic ignored "-Wshadow"` で囲った include (`CtdDecoder.h`) は
  見ない。libclang が無ければ飛ばす。`--all` で全部 (40 秒ほど)
- `carve-tests` (`--test` と同じ `build-tests`。CI と同じ RelWithDebInfo + `-O1` + `JUCE_FORCE_DEBUG` で、
  jassert は生きている。Debug の `-O0` では DSP のテストが 3 倍遅い)
- `scripts/check-specs.sh`: `spec/*.qnt` の Quint モデル。`spec/` が origin/main から変わったときだけ。
  仕様だけを見る検査で、C++ や Rust の変更では落ちないため。quint が無ければ飛ばす

`scripts/check-format.sh` (origin/main から変えた行が `.clang-format` に沿っているか) は、`--check` には入れていない。
手で揃えた列や、続き行の演算子を括弧の 1 つ右に置く書き方など、clang-format で表せない書き方も指摘するので
(`.clang-format` の冒頭)、見たいときに直接呼び、良くなるものだけ `git clang-format` で当てる。
clang-format が要る (Homebrew の llvm、または `pip install clang-format`)。18 は設定を読めない。確かめたのは 23。

`--check-full` はさらに、`scripts/check-tidy.sh` で origin/main から変えた `.cpp` に clang-tidy (`.clang-tidy`) を
かける。`build/compile_commands.json` を使うので、先に `build` を configure しておく。ツリー全体で指摘ゼロの
状態にしてあるので、出たら直すか、理由を書いて `NOLINT` にする。

続けて、`build` (Release、`--sync-test` と同じディレクトリ) で
`carve-sync-tests`・`carve-render`・`carve-playground` を 1 回でビルドし、
`carve-sync-tests`、`carve-render --check-signal-path`、`carve-render --check-note-offs`、
`carve-render --check-core-export`、`carve-render --check-core-playback`、`carve-render --check-reinitialise` を回す
(`--check-slate-level` は Slate の音を変えたときだけ、手で)。
エンジンをビルドするので、初回は時間がかかる。最後に `scripts/fuzz.sh --replay` (「ファジング」) で
fuzz のコーパスを ASan / UBSan 付きで 1 回ずつ流す。

push ごとには重すぎるものは `nightly.yml` が毎晩 main で回す: 各 fuzz ターゲットを並列に
(曲・MIDI・UST・USTX は 10 分、ほかは 3 分。見つけた入力は夜をまたいでキャッシュ。落ちた入力は
artifact `fuzz-artifacts-<名前>` に残る)、ASan + UBSan の `carve-tests`、RTSan の demo・全プリセット・
note-off の検査、Windows のビルド。`carve-sync-tests` (ASan + UBSan と、TSan) だけは macOS のランナーが
要るので、週 1 回、日曜の未明 (日本時間) の回だけに入れる。ほかは Ubuntu (と Windows)。Sanitizer のジョブは
`RC_PARAMS` で回数を減らしている。手で回すときは Actions の画面から `workflow_dispatch` (曜日に関係なく全部回る)。

### Quint の仕様 (`spec/`)

`scripts/check-specs.sh` は `spec/*.qnt` を全部見る。それぞれ `quint typecheck` のあと、
仕様ファイルに書いた次の行を回す:

```
// quint-ci: run      --main=current --invariant=holds     --max-steps=20 --max-samples=50000
// quint-ci: violates --main=legacy  --invariant=knobsKept --max-steps=5  --max-samples=50000
// quint-ci: test     --main=fixed
```

`run` は成り立つこと、`violates` は反例が見つかること (昔のバグを再現するモジュールが、
いまもそのバグを見つけられること) を確かめる。`test` はその `--main` で `quint test` を回す
(定数を取るモジュールは、インスタンスのモジュールを名指ししないとテストできない)。`test` の行が
無く、名前が `Test` で終わる定義があれば、素の `quint test` を回す。仕様を足すときはこの行も書く。書かなければ
型検査だけになり、警告が出る。サンプル数は CI (4 コア) で全体が数分に収まる程度に。

### ツールのバージョン (`mise.toml`)

node と quint は `mise.toml` で固定している。チェックアウトで `mise trust` (設定ファイルを信頼する。
チェックアウトとワークツリーごとに 1 回) のあと `mise install` すれば揃う。
CI の quint も同じ行からバージョンを読む。clang-format / clang-tidy は Homebrew の llvm
(`/opt/homebrew/opt/llvm/bin`) を使い、期待するメジャーバージョンを `mise.toml` の
`CARVE_LLVM_MAJOR` に書いてある (版が違うと整形結果が変わるため)。Python は固定しない
(検査は標準ライブラリだけで動くが、ほかのスクリプトが Pillow や numpy を使うので、
素の Python を PATH の先頭に置きたくない)。

### CI のジョブ

| ワークフロー / ジョブ | いつ | 中身 | 目安 |
|---|---|---|---|
| `test.yml` / `carve-tests` (Ubuntu) | docs・website・`*.md` 以外を変える PR と main への push | 訳・レイヤ・孤立ファイルなどの検査、`carve-tests`、`carve-playground` のビルド | 数分。ccache が冷えていると 10 分前後 |
| `fuzz-replay.yml` (Ubuntu) | `fuzz/`・`patches/` と、読み込みのコードのある所 (`src/model`・`src/voice`・`src/visual`・`src/kernels/sfz`・`carve-core/src/psd`) を変える PR と main への push、手動 | fuzz のコーパスを ASan / UBSan 付きで 1 回ずつ | 同上 |
| `specs.yml` (Ubuntu) | `spec/`・`scripts/check-specs.sh`・`mise.toml` を変える PR と main への push、手動 | `scripts/check-specs.sh` | 2〜5 分 |
| `build-linux.yml` | `src/`・`tests/`・`CMakeLists.txt`・`patches/` などを変える PR と main への push、`v*` タグ、手動 | PCH なしの Release ビルド (Mac の PCH が隠す `#include` 漏れと、GCC の shadow の、全ソースでの確認)、`--check-core-export`、動画と AAC / MP3 の書き出し、配布物 | 5〜10 分 |
| `carve-core-bridge.yml` | カーネル・プラグイン・`Core*` を変える PR、手動 | Windows で `carve-render` をビルドし、`--check-core-export` | 5 分前後 |
| `carve-core.yml` | `carve-core/` を変える PR と main への push、手動 | `cargo test`。Linux と Windows。手動のときだけ macOS も | 3 分前後 |
| `nightly.yml` | 毎晩 (main)、手動。macOS の `carve-sync-tests` は日曜の未明と手動だけ | fuzz、Sanitizer、`windows.yml` (上の「検査」) | 並列で 20〜40 分。macOS のランナー待ちは別 |
| `windows.yml` | Nightly から、`v*` タグ、手動 | MSVC の Release ビルドと検査、配布物 | 15 分前後 |
| `macos.yml` | `v*` タグ、手動 (PR では dmg の部分だけ) | `carve-sync-tests`、`--check-signal-path`、`--check-note-offs`、`--check-core-export`、`--check-core-playback`、`--check-reinitialise`。通ったら署名・公証して dmg を作る | |

push ごとの CI には macOS を使わない (2026-12-25)。GitHub の macOS ランナーが割り当てられず、15 分待って
落ちる回が多かった (12/22〜24 の `test.yml` 49 回のうち 20 回がこれだけで失敗)。main に入れる前に手元の
Mac でビルドと `--check` を通すので、CI は Mac で見えないものを見る役にした。

その代わり、**`carve-sync-tests` と音の検査は、dmg を作るまで CI では回らない**。該当するものを変えたら
手元で回す (AGENTS.md の表、または `./run.sh --check-full`)。CI で確かめたいときは `macos.yml` を手動で
動かす (dmg の公証まで進む)。Linux に移せていないのは、`carve-sync-tests` が X の無い所でもある所でも
途中で落ち、`--check-core-playback` のネイティブ楽器の比較 1 件が Linux では合わないため。

ccache のキー (`ccache-action` の `key`) は前方一致で復元される。あるジョブのキーを、別のジョブのキーの
先頭と同じにしない (`macOS` と `macOS-no-pch` で取り違え、ほぼ全部を作り直していた)。

`carve-tests` ジョブと `macos.yml` の検査のビルドは RelWithDebInfo + `-O1` + `JUCE_FORCE_DEBUG` (jassert が生きていて、
同期のたびに `sync::findSyncProblems` も assert される)。手元の `--check-full` は Release なので、
assert に引っかかるものは CI で初めて出ることがある。そのときは
`cmake -B build-ci -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_CXX_FLAGS_RELWITHDEBINFO=-O1 -DCMAKE_CXX_FLAGS=-DJUCE_FORCE_DEBUG=1`
で同じ構成を作る (ワークフローの Configure をそのまま写す)。

プロパティが落ちたときは、ログの終わり近くの `Some of your RapidCheck properties had failures`
の次の行 (`RC_PARAMS="reproduce=..."`) をそのまま付けて同じバイナリを走らせると再現する。
この行が出るのは名前を付けた `rc::check ("名前", ...)` だけなので、プロパティには必ず名前を付ける。
`rc::check` の戻り値は `REQUIRE` / `CHECK` で受けること (受けないと反例を出しても
テストは通ってしまう)。ログの先頭の `Using configuration: seed=...` もその回の乱数の種。

## ファジング

ユーザーが外から持ち込むファイルを読むコード (パーサとデコーダ) を libFuzzer + ASan + UBSan で叩く。対象は `fuzz/targets/` に 1 ファイル 1 ターゲットで、どれもエンジンをリンクしない (`carve-tests` と同じく JUCE のモジュールとモデル層のソースだけ)。

| ターゲット | 入口 | 読んだあとにやること |
|---|---|---|
| `song` | `Song::fromXml` (`.carve`) | アプリと同じようにモデルを全部読み、`clampValues` の範囲・保存して読み直すと同じ文書になること・ジェネレータの複製と削除を Undo すると元に戻ることを確かめる |
| `ust` | `voice::ust::parse` (`.ust`、Shift_JIS/UTF-8) | UTAU のパターンに `applyToPattern` で書き込み、ノートと描いたピッチがモデルの範囲内で有限か見る |
| `ustx` | `voice::ust::parseProject` (`.ustx`) | 「UST を開く」と同じく新しい曲に全トラックを入れ、曲に問題がないこと・Undo 1 回で空に戻ることを見る |
| `midi` | `midiio::read` (`.mid`) | パターンに `applyToPattern` で書き込み、ノートがモデルの範囲内か見る |
| `gif` | `decodeGif` / `Flipbook::fromGif` / `importGif` | `decodeMedia` と同じ分岐。フリップブックは描画して、保存し直して読めるかも見る。ほかの GIF は小さければ取り込みも通す |
| `voicebank` | `Voicebank::load` (oto.ini・prefix.map・character.txt/.yaml) | 歌詞の解決 (`resolve`・VC・ARPAsing のダイフォン・韓国語 CVVC) と `utau::layoutNote` |
| `sfz` | `kernels::sfz::parse` (`.sfz`。`\0\0` の後ろは `#include` されるファイル) | 全リージョンに短いサンプルを与えて、鍵盤の端から端まで・ペダル・ベンドで鳴らし、出力が有限か見る |
| `psd` | `carve_psd_open` (`.psd`・`.psb`。レイヤーで描いた立ち絵、`carve-core/src/psd`) | レイヤーの名前と親子をたどり、最初の表示と選んだ表示で両端を描いて、色がアルファを超えないか見る。種は `CARVE_WRITE_PSD=<フォルダ> cargo test --release writes_seeds` で作る |
| `portrait` | `visual::findPortraits`・`PortraitDrawing::open` (立ち絵の zip。中の PSD と、YMM4 のフォルダの `preset.ini`・`.ini`・PNG) | 見つけた立ち絵を開き、自動の割り当てと適当な割り当てで描いて縮め、動く範囲が絵の中に収まるか見る |
| `zip` | `archive::readEntries` (ボイスバンクの zip、名前は Shift_JIS/UTF-8) | 名前から作るパスがフォルダの外に出ないこと、各エントリーを展開できるか、宣言サイズが小さければ `archive::install` まで通して読み込む |

`voicebank` は入力を `\0\0` で区切って `oto.ini` / `sub/oto.ini` / `prefix.map` / `character.txt` / `character.yaml` の順にプロセスごとの一時フォルダへ書き、そのフォルダを読ませる。区切りが足りない分のファイルは存在しない扱い。

```sh
scripts/fuzz.sh                           # 全ターゲットを 1 分ずつ
scripts/fuzz.sh --seconds 3600 song       # 曲ファイルだけ 1 時間
scripts/fuzz.sh --jobs 4 song             # 4 プロセスで (-fork)
scripts/fuzz.sh --replay                  # コミット済みコーパスを 1 回ずつ流す (回帰テスト)
scripts/fuzz.sh --replay --generated      # ファジングで育ったコーパスも流す
scripts/fuzz.sh --minimize song fuzz/artifacts/song/crash-...   # 落ちる入力を最小化
```

Apple の clang には libFuzzer がないので、ファジングは Homebrew の LLVM (`brew install llvm`、別の場所なら `FUZZ_CXX`) で `build-fuzz` にビルドする。`--replay` は既定のコンパイラで `build-fuzz-replay` にビルドする (同じターゲットを `fuzz/ReplayMain.cpp` の `main` でリンクしたもの。ASan/UBSan は付く)。CMake からは `-DCARVE_BUILD_FUZZERS=ON` で `carve-fuzz-<名前>` (libFuzzer があるときだけ) と `carve-fuzz-<名前>-replay` ができる。まとめてビルドするターゲットは `carve-fuzzers` と `carve-fuzz-replays`。

コーパスの置き場所:

- `fuzz/corpus/<名前>/` シードと、見つかった不具合の再現入力。コミットする。小さく、手で作ったものだけ (サードパーティの音源や曲は置かない)。`--replay` が毎回流す
- `fuzz/generated/<名前>/` ファジングが見つけた入力。git に入れない
- `fuzz/artifacts/<名前>/` 落ちた入力 (`crash-*`・`leak-*`・`timeout-*`)。git に入れない
- `fuzz/dict/<名前>.dict` libFuzzer の辞書 (あれば自動で使う)。曲のスキーマにノードやプロパティを足したら `song.dict` にも足す

落ちたときの流れ: `--minimize` で小さくする → 直す → 最小化した入力を分かりやすい名前で `fuzz/corpus/<名前>/` に置く → 自然に書けるなら `carve-tests` にも回帰テストを足す (例: `SongStateProperties.cpp` の「属性を 2 回書いた曲」、`UstImportTests.cpp` の「壊れた数値」)。修正の前にその入力で replay が落ち、後で通ることを確かめてからコミットする。

ターゲットの性質チェックは `CARVE_FUZZ_CHECK` (`fuzz/FuzzSupport.h`) で書く。ビルドは NDEBUG で `jassert` は黙っているので、ファザーに不具合として拾わせたい条件は必ずこれで書く。

リーク検出 (LeakSanitizer) は Linux でだけ有効にしている。Mac では Apple の ASan にそもそもなく、Homebrew の方はシステムのデマングラのバッファをリークとして報告するうえ、libFuzzer が「確保が解放より多かった入力」のたびにヒープ全体を走査するので (JUCE の文字列プールが育つだけで該当する) voicebank が毎秒 1 入力まで落ちた。抑制は `fuzz/lsan.supp` にあり、1 行ごとに理由を書く (今あるのは libFuzzer 自身のスレッドだけ)。

JUCE 自体のバグで止まったものは `patches/juce-*.patch` (`CARVE_JUCE_PATCHES`) で直す。XML パーサの無限ループ (`juce-xml-processing-instruction-in-text.patch`) がその例。バグではないものが 1 つあり、`juce-popup-menu-for-touch.patch` はメニューを指で使えるようにする (`PopupMenu::setOptimisedForTouch`。iOS でだけ入れる。`tests/TouchMenuTests.cpp`)。パッチを足すと共有の JUCE チェックアウトが新しく作られ、JUCE も全部コンパイルし直しになる。

ターゲットを足すとき:

1. `fuzz/targets/<Name>Fuzz.cpp` に `LLVMFuzzerTestOneInput` を書く。パースで終わらせず、アプリが読んだあとにやること (モデルへの書き込み・正規化・Undo など) まで通し、守るべき性質を `CARVE_FUZZ_CHECK` で書く。ファイルしか受け付けない入口は、ストリームやメモリを受ける版を切り出す (`midiio::read` がその例)
2. `fuzz/CMakeLists.txt` の `CARVE_FUZZ_TARGETS` に名前を足し、新しいソースが要るなら `carve-fuzz-sources` に足す
3. `fuzz/corpus/<名前>/` にシードを 1〜2 個、`scripts/fuzz.sh` の `all_targets` に名前を足す
4. `scripts/fuzz.sh --replay <名前>` が通り、`scripts/fuzz.sh --seconds 60 <名前>` で何も出なくなるまで回す (長く回すのは Nightly)

## CLI

```sh
BIN=./build/carve-render_artefacts/Release/carve-render
$BIN --demo demo.wav              # デモ曲をレンダリング
$BIN --sample                     # 付属サンプル曲の一覧
$BIN --sample "Neon Streets" a.wav  # サンプル曲をレンダリング (番号でも可)
$BIN --write-demo demo.carve      # デモ曲を .carve として書き出し
$BIN song.carve out.wav           # .carve を carve-core でレンダリング (32 bit float WAV。--core は付けても何もしない)
$BIN song.carve out.json          # carve-core のミックス解析 (Mix Check と同じもの) を JSON で
$BIN --scan                       # VST3/AU をスキャン (GUI と設定を共有)
$BIN --plugin-demo <名前> out.wav  # 名前でマッチした VSTi でデモ曲をレンダ
$BIN --audition-presets out/      # 内蔵音源のファクトリープリセットを全部書き出して測る
$BIN --audition-presets new/ Wavetable --compare out/   # 前回から音が変わったプリセットだけを出す
$BIN --rate 48000 song.carve out.wav  # レートを指定 (既定 44100)
$BIN song.carve out.ogg           # 拡張子 .ogg なら Ogg Vorbis (192 kbps)
$BIN song.carve out.m4a           # .m4a / .mp3 はこのマシンのエンコーダで (なければ終了コード 2)
$BIN --game-loop song.carve bgm.ogg  # 曲頭〜LOOP の終わり、LOOPSTART/LOOPLENGTH 付き
$BIN --no-mastering song.carve out.wav  # マスタリングチェーンを通さない (既定は通す。アプリの書き出しと同じ)
$BIN --check-video check.mp4      # このビルドの動画エンコーダで 2 秒のテストカードを書く
$BIN --list-device-types          # このビルドのオーディオデバイスの種類 (Windows なら ASIO も) と出力
```

`--check-video` はエンジンを使わず、赤 (上) / 青 (下) の画面に白い棒が流れる
2 秒の映像と左右で違うトーンを、アプリの書き出しと同じエンコーダで書く
(`tests/VideoExportCheck.cpp`)。拡張子はエンコーダの形式に置き換わる (WebM に
落ちたなら `.webm`)。縦長のもの (`-portrait`) と、曲から描いたもの (ピアノロール・スペクトラム・
文字。`-overlays`) も並べて書く。エンコーダがない環境では理由を出して終了コード 2。
書いたファイルは `scripts/check-video-file.sh <file> [映像コーデック] [音声コーデック]`
で ffprobe / ffmpeg に通し、コーデック・長さ・サイズ・左上が赤で左下が青
(= 上下逆や BGR/RGB の取り違えがない) を確かめる。Windows / Linux の CI でも回る。

動画のバックエンドは CMake の `CARVE_VIDEO_ENCODER` で決まる (既定は macOS / iPad
が `APPLE`、Windows が `MEDIA_FOUNDATION`、それ以外が `FFMPEG`)。Mac で
`-DCARVE_VIDEO_ENCODER=FFMPEG` にすると Linux と同じ ffmpeg 経由の経路を試せる
(Homebrew の ffmpeg を `/opt/homebrew/bin` から拾う)。どれを選ぶ理由かは
[video-export-xplat.md](video-export-xplat.md)。

`--rate` / `--game-loop` / `--no-mastering` はどのレンダリングにも付けられる。拡張子が .ogg / .m4a / .mp3 以外なら 24 bit WAV。既定は 44100 Hz 固定で、オーディオ
デバイスの設定には左右されない — GUI がデバイスを掴んでいるかどうかで
同じ曲が 44.1k/48k に振れると、md5 比較の回帰チェックが成立しないため。
ブロックサイズも同じ理由で固定 (512)。

## 配布 (署名と公証)

```sh
scripts/release.sh                 # ビルド → 署名 → 公証 → staple → dist/CarveDAW-<version>.dmg
scripts/release.sh --no-notarize   # 署名だけ試す
```

必要なものは Developer ID Application 証明書 (Apple Developer Program) と、
`xcrun notarytool store-credentials carve-notary ...` で保存した公証用の資格情報。
手順はスクリプト冒頭のコメントにある。

CI でも同じスクリプトが動く (`.github/workflows/macos.yml`)。`v*` タグを push
すると公証済み dmg を作り、Windows / Linux のビルドと一緒にそのタグの
GitHub Release (draft) に添付する。証明書 (.p12 を base64) と公証用の資格情報
(App Store Connect API キー、または Apple ID + App 用パスワード) を
リポジトリの Secrets に置く。名前はワークフロー冒頭のコメントにある。

アプリのアップデート確認 (`src/app/UpdateFeed.h`) が読む `update.json` は、
Pages のワークフロー (`.github/workflows/pages.yml`) が最新の**公開済み**リリースから
`scripts/update-feed.py` で書き、サイトと一緒にデプロイする。リリースを公開すると
それだけでワークフローが走るので、手で書くものはない (github-pages 環境は main からしか
デプロイを受けないので、リリースで起動した実行は main での実行を起こすだけ)。ドラフトのあいだは載らないので、
配布物が揃う前のバージョンをアプリが知らせることはない。形式を古いアプリが読み違える
ように変えるときは `schema` を上げる (古いアプリは何も言わなくなる)。

### バージョン

バージョンは `CMakeLists.txt` の冒頭の `set(CARVE_VERSION "1.0.0-alpha.1")` の 1 か所に書く。
semver で、`-` のあとにプレリリース (`alpha.1`、`beta.2`、`rc.1` など) を付けてよい。

- 人が見るところはすべて、この文字列のまま: About ウィンドウ、アップデート確認、
  タグ (`v1.0.0-alpha.1`)、配布物の名前 (`CarveDAW-1.0.0-alpha.1.dmg`、
  `carve-daw-1.0.0-alpha.1-windows-x64.zip`、`carve-daw-1.0.0-alpha.1-linux-x86_64.tar.gz`)、
  リリースの題、`update.json` の `version`。
- 数字しか受け付けないところは、`-` の前の数字 (`1.0.0`): CMake の `project(VERSION)`、
  `CFBundleShortVersionString`、`CFBundleVersion` (`CARVE_BUILD_NUMBER` の既定)、
  Windows のバージョン情報。Mac の Info.plist には全体を `CarveVersion` として入れ、
  `release.sh` は DMG の名前をそこから取る。`package-linux.sh` は `set(CARVE_VERSION ...)` の行を読む。
- 新旧の比べ方は semver の順 (`1.0.0-alpha.1` < `1.0.0-alpha.2` < `1.0.0`)。0.34.0 までのアプリは
  ドットごとに区切って先頭の数字を読む (`1.0.0-alpha.1` は 1.0.0.1) ので、数字が上がっていれば
  プレリリースでも新しいと判断する。`1.0.0-alpha.1` から `1.0.0` へのように、数字が同じで
  プレリリースだけ外れる更新は、0.34.0 までのアプリには新しく見えない (その前に 1.0 系の
  アプリへ上がっている前提)。
- GitHub のリリースには「Pre-release」の印を付けない。付けると `releases/latest` から外れ、
  サイトのダウンロードボタンも `update.json` もそのリリースを指さない
  (`update-feed.py` は印の付いたリリースを拒む)。
- `CARVE_BUILD_NUMBER` はキャッシュ変数なので、前のバージョンで構成した `build/` では古い値が
  残る。バージョンを上げたら `build/` を作り直すか、`-DCARVE_BUILD_NUMBER=<新しい数字>` を渡す。

Hardened Runtime で動かすので、他社の
AU / VST3 を読み込むための `disable-library-validation` だけを
`scripts/Carve.entitlements` で許可している。

### スクリーンショット

- `python3 scripts/compose-screenshots.py`: `website/img` のウィンドウのキャプチャ
  (`shot-*.png`) を重ねて、紹介ページのヒーロー画像と Mac App Store 用 (1440x900) を
  `dist/appstore` に作る。キャプチャを撮り直したら回す。`shot-4osc.png` /
  `shot-808.png` は今の Slate Synth / Drum Synth の画面で、名前は昔のまま
- `python3 scripts/prepare-ipad-screenshots.py <フォルダ>`: iPad で撮ったスクリーン
  ショットのサイズを確かめ、アルファを外して `dist/appstore/ipad` に番号順で書く
  (App Store Connect の 13 インチ iPad 枠用)

### スクリプトが使う開発用ツール

アプリのビルドには要らないが、`scripts/` の一部が使う:

- Pillow: `compose-screenshots.py`、`prepare-ipad-screenshots.py`、`flipbook-tone-previews.py`
- numpy: `generate-drums.py`、`flipbook-tone-previews.py`
- rsvg-convert (librsvg): `generate-icons.py`
- ffmpeg / ffprobe: `check-video-file.sh`
- wrangler (Cloudflare): `package-library.py` のアップロード

## レイヤ構成

`src/` のディレクトリは下から次の順に積んである。下の層は上の層を `#include` しない。

| 層 | 中身 | 使ってよい層 |
|---|---|---|
| `base` | `PerfProbe.h`・`FileWrite.h` など、juce_core だけの道具 | — |
| `kernels` | ジェネレーターの音・状態の形・MIDI 処理 (`kernels/<名前>/`)。エンジンも GUI も使わない ([kernels.md](kernels.md)) | `base` |
| `voice` / `visual` | 歌声の DSP と歌詞、画像・GIF・パラパラ漫画 (葉。juce_core / juce_graphics 程度) | `base` |
| `model` | 曲のドキュメント (`SongModel` ほか) | `base`, `voice`, `visual` |
| `plugins` | プラグインの型 (カーネルを carve-core に見せる `CorePlugin`、外部プラグインの `HostedInstance`) | `base`, `voice`, `visual`, `kernels` (モデルは見ない) |
| `sync` | モデルを carve-core へ写す (`CoreSong`、`LiveSync`、`CoreRender`) | 上記すべて |
| `export` | 動画エンコーダ (`VideoEncoder*`, `FfmpegVideoPlan`) | `base`, `visual` |
| `src/` 直下 | `AppSetup.h`、`RenderMain.cpp` | 上記すべて |
| `app` | GUI | 下のすべて |
| `devhost` | carve-core に VST3 / AU を鳴らさせる実験用のホスト (`CoreHostProbe.cpp`) | `base`, `kernels`, `app` |
| `playground` | UI Playground | 下のすべて |

`base`・`kernels`・`voice`・`visual`・`model`・`export` は juce_gui と juce_audio_processors を `#include` しない (`--test` がエンジンなしでリンクできるのはこのため)。
`kernels` はさらに CMake でも閉じている: `carve-kernels` のインクルードパスには JUCE の一部のモジュールと
`src/kernels` しかなく、GUI や上の層のヘッダを読もうとするとコンパイルが通らない。
`scripts/check-layers.py` がこれを検査し、CI (`test.yml`) で走る。いま認めている例外はスクリプトの
`EXCEPTIONS` に理由つきで並べてある (`visual/VisualRenderer.h` が `model/VisualSampler.h` と `model/VisualNotes.h` を読む件、
`RenderMain.cpp` が `tests/` の検査を読む件)。下の層が上の型を 1 つだけ必要とするときは、その型を
下の層へ移して上の層では `using` で同じ名前を残す (`plugins/EffectId.h`、`voice/VoiceStyle.h`)。

## 実装メモ

- **プラグインスキャンは子プロセス**で走る。読み込みで落ちるプラグインが
  あってもアプリは巻き添えにならず、ブラックリスト入りして続行する
- **CLI レンダラーは決定的**: 同一曲のレンダリングはビット一致する
  (単一スレッド実行 + サンプルレートとブロックサイズをデバイスから切り離して固定)。
  GUI の再生と書き出しはマルチスレッドのまま
- **書き出しは曲の頭からそのまま始める**: 楽器は曲の最初のサンプルから鳴らし始め、
  その前に何も走らせない。曲の頭からの書き出しは `renderWithCore` とサンプル単位で
  同じになる (`--check-core-export` が確かめる)。曲の途中から始まる範囲 (ループ範囲) だけは、
  直前の 1 秒 (`CoreExport::leadInSeconds`) を先に鳴らして捨てる。範囲に入り込む短い音や
  エコーを入れるため。書き出しはいったん一時ファイル (32 bit float の WAV) に書き、
  そこから書き出し先を作る (`src/sync/RenderFile.h`。正規化と形式の変換はここ)。
  外部プラグインは書き出しの最初のブロックでリセットし、無音を流して静かになるまで待つ
  (`HostedInstance::startOver`)。再生と同じインスタンスなので、再生で残った音を書き出しに
  入れないため
- オーディオクリップは `start` が拍 (音楽的)、`length`/`offset` が秒 (物理的)。
  テンポ変更で位置は動くが、音は伸び縮みしない

### iPhone と iPad のウィンドウ (`WindowTabs`)

iPhone ではウィンドウを浮かせず、いつもタブに入れる。iPad は既定では浮かせ (閉じるボタンのある
タイトルバーを自分で描く)、設定の「ウィンドウをタブで開く」(`windowsInTabs`) を入れるとタブになる。
切り替えはすぐ効き、開いているウィンドウもタブに入る・浮く (`WindowTabs::setActive`)。

タブのときは、いちばん上にタブの列を出し、左端の「Song」と開いているウィンドウを並べる。タブで行き来して
「×」で閉じる。ひとつも開いていなければ列ごと消える。

- 出す場所は、iPhone ではタブの列とトランスポートの間いっぱい (`PhoneLayout::window`)、
  iPad では Playlist のところ (`SongPanes::window`)。iPad では上のバー、トランスポート、Browser、Details、
  画面の鍵盤がそのまま使える
- ウィンドウの側は `useSystemTitleBar` を呼ぶだけでよい。タブのときは、大きさを自分で変えてもタブの場所に戻される
- 開いているウィンドウをもう一度前に出すときは `toFront` ではなく `bringForward` を使う (タブの裏に隠れていることがある)

### Pattern / Song のスイッチの場所

Mac ではトランスポートの左端。タッチの画面では Playlist のツールバーの左端
(`PlaylistComponent::setToolbarLead`)。切り替わるのは Playlist の場所に出るもの (タイムラインとパターンラック) で、
タッチの画面のトランスポートは、Playlist を隠すウィンドウや Piano Roll の間も出ているため。
再生の範囲はアプリ全体の設定のままで、スイッチが隠れても変わらない。

### iPhone の画面 (`PhoneLayout`)

iPhone 用の別のアプリやターゲットは作らず、メインウィンドウの並べ方だけを変える。
iPad と同じビルドなので、`isTouchUi` (コンパイル時) では区別できない。いまの幅を見て決める
(`PhoneLayout::appliesTo`: タッチ版で 600 未満)。Mac のウィンドウは狭くしても変わらない。

- 縦向きだけ (`CMakeLists.txt` の `IPHONE_SCREEN_ORIENTATIONS`)。横にすると幅が 600 を超えて iPad の並べ方になり、高さが足りない
- 画面は Playlist。Clip を開くと同じ場所が Piano Roll になり、左上のボタンで戻る (`PhoneView`)。
  タブにはしない: Piano Roll はいつも何かの Clip のもので、何も選んでいないときに出すものがない。
  Piano Roll は Generator ウィンドウと同じもの (`GeneratorPianoRoll`) をメインウィンドウの中に置く
- `PlaylistComponent::setCompact` でトラック名の列を細くし、音量のノブとオートメーションのレーンを出さない。
  ズームのボタンも出さない (2 本指でできる)
- ウィンドウは上のタブの列と下のトランスポートの間いっぱいに出す (前の節)
- メニューは画面の下に全幅で出す (`menuOptions`)。新しく `showMenuAsync` を呼ぶときは
  `showMenuForThisPlatform` を使うか、オプションを `menuOptions` に通す
- 詳細 (`DetailsPane`) は下から出るシートになる。再生の帯は隠さない
- モードを保存したことのない曲は、いつも Song モードで開く (メインの画面が Playlist なので)。保存してある曲はそのモードで開く
- `PianoRollContent::setCompact` で音素の帯、Sing バー、Quantise を隠す。Velocity のレーンはボタンで開く。
  ピッチの線を描くツールは歌う Generator ならいつも出す (UTAU から来る人に要る)
- アプリは iPhone と iPad の両方に入る (`TARGETED_DEVICE_FAMILY "1,2"`)。`scripts/appstore-ios.sh` が、
  できたアプリの対象端末・向き・アイコンを確かめる

見た目は `cmake -B build-touch -DCARVE_FORCE_TOUCH_UI=ON` の Playground の Song/Phone で確かめる。

### オーディオ入力の開きかた

オーディオ入力は、録音するときと、詳細の **Level** を点けている間だけ開く (`src/app/AudioInput.cpp`)。
`src/app/AudioDevices.cpp` の出力の機器は、入力チャンネル 0 のまま。設定画面のオーディオ選択も同じ。
Windows と Linux では、まだ録音できない (`AudioInput::available`)。

- **Mac**: 入力は、出力とは別の `juce::AudioDeviceManager` で開く。1 つのマネージャーで別々の機器を
  入出力にすると、JUCE は `AudioIODeviceCombiner` を作る。これは使わない。要求したブロックサイズで
  確保したバッファに、機器の実際のサイズで書き込む (8.0.17 で確認)。2 つの機器の時計のずれも直さないので、
  再生まで途切れる。
- **iPhone / iPad**: セッションは 1 つなので、出力の機器を入力つきで開き直す。切り替えの間は音が
  途切れるため、曲が止まっているときだけ行う。Bluetooth のマイク (HFP) は、JUCE のパッチで使わせない
  (`patches/juce-ios-no-bluetooth-microphone.patch`。使うと再生も通話の音質になる)。

録った音の位置は `src/sync/AudioRecorder` が決める。Mac では、入力と出力のコールバックの時刻
(`hostTimeNs`) を突き合わせ、機器の device latency と stream latency だけを引く
(JUCE の `getInputLatencyInSamples` はバッファと safety offset も足すので、時刻と一緒には使えない)。
iPhone / iPad では、同じブロックで出入りするので、往復の遅れをまとめて引く。
どちらも、エフェクトの遅れは `carve_engine_audio_heard` が計算に入れている。
録音の進み方は `src/app/AudioRecording`、そのモデルは `spec/recording.qnt`。

## ジェネレーターの型を足す

型ごとの違いは、なるべく型の表に書く。型の名前で分岐するコードを増やさず、表の答え
(`Generator::hasPads()`、`readsController()`、`readsPlayModes()` など) を読む。
新しい型を 1 つ足すときに触るのは次のとおり。

必ず触る:

1. `src/model/SongModel.h`: `Generator::xxxType` の定数。曲ファイルに保存される文字列なので、
   一度出したら変えない。
2. `src/model/GeneratorTypes.cpp`: 型の表 (`GeneratorTypeInfo`) に行を足す。family (instrument /
   audio / visual)、パッド、タイピングキーボードの基準音、プラグインの状態を持つか、
   歌詞を歌うか、どのコントローラー曲線を読むか、音符の再生モード / 奏法を読むか、
   visual なら何を描くか (`VisualContent`。描くのは `src/visual/SongOverlays.cpp`)。
   書かなかった項目は「できない」側になる。
3. `src/app/GeneratorController.cpp` の `generatorChoices`: 追加メニューの項目
   (ID は他と重ねない)。`NEEDS_TRANS` の文字列は `src/app/Translations_ja.h` に訳を足し、
   `scripts/check-translations.py` で未翻訳 0 を確かめる。
4. テストの型の一覧 2 か所に足す: `tests/GeneratorEditTests.cpp`
   (「Every generator type is in the type table」) と `tests/SyncProperties.cpp`
   (「Every instrument type has its instrument plugin」)。後者は、モデルの表と
   エンジンの表が食い違っていないか (楽器のある型にだけプラグインがあるか、
   ロールが出す再生モード / 奏法 / 歌詞の欄をエンジンが送っているか) を確かめる。

楽器のある型 (family が instrument) なら、さらに:

5. `src/sync/InstrumentTypes.h` の `getInstrumentPlugins()`: どのプラグインで鳴らすかの行。
   自前の楽器はカーネル (`src/kernels/<名前>/`) と、`src/plugins/<名前>Plugin.h` の
   `PluginType<カーネル>` を書き、`src/plugins/CorePlugin.cpp` の `coreTypes()` に足す
   (carve-core はそこから作る)。カーネルが曲から読むもの (サンプル、音色ファイル) があれば
   同じファイルの `CoreTraits` に書く。
   音符のほかに sysex のトリガーを送る楽器なら、行に `NoteContent` を書く。
   新しい `NoteContent` を足すと、それを扱う switch
   (`ClipContent.cpp` の `compileClips` と `clipsScopeName`、`ModelInstances.cpp`)
   がすべてコンパイル警告になるので、そこを埋める。
6. プラグインの作り方: carve-core が曲から作る (`coreSongOf`、再生中は `LiveSync`)。
   表の `keepsPluginState` が立っていれば、保存した状態から作り直す。ファイルを読み込む
   楽器のように作り方が違うものだけ、`CoreTraits` に `fromState` を書く。
7. 編集画面: エディタは `src/app/InstrumentEditorBase.h` の `InstrumentEditorBase<プラグイン>`
   から派生する (プラグインの保持・タイマーでの更新・プラグインが消えたときの停止・
   プリセットバー・背景はそこにある)。`src/app/InstrumentEditors.cpp` の表に、プラグインの
   型からエディタを作る行を足す。ボタンやドロップの操作は、その行で `EditorHost`
   (`src/app/EditorHost.h`、実体は GeneratorController) に繋ぐ。モデルの値を表示する
   エディタは `InstrumentEditor::refreshFromModel`、ウィンドウいっぱいに広がるエディタは
   `getPreferredSize` / `fitTo` を上書きする。Inst タブ (`InstrumentView`) は変えなくてよい。
   ドラムのように鍵盤に名前を付けるなら `GeneratorPianoRoll::buildDrumMap`。
8. ピアノロールのレーン: 音符ごとの値を楽器が読むなら `src/app/NoteLanes.h` の `kindsFor`。
9. `reset()`: 新しいインスタンスと同じ状態に戻す (ボイス、ノイズや乱数の位置、平滑化中の値)。
   initialise は再生中のグラフの作り直しでも呼ばれ、音をつなぐために状態を残すので、
   戻すのは `reset()` の役目。Mix Check が書き出しの前に呼ぶ。
   `carve-render --check-reinitialise` が、表の楽器を全部鳴らして確かめる。

### インサートエフェクトを足すとき

`src/plugins/EffectTypes.cpp` の表に 1 行足す。行に書くもの: モデルに保存する型名
(自前のプラグインはクラスの `xmlTypeName`)、追加メニューの名前とスロットの短い名前、
エンジンが別の型で作るならその型 (`engineType`)、古い曲の型名 (`legacyType`)、
サイドチェーン入力の種類、新しく挿したときだけの初期値。
追加メニュー・スロット名・carve-core での作り方・ミキサーの
サイドチェーン選択はこの表から決まる。

プラグインの `reset()` は、楽器と同じく新しいインスタンスと同じ状態に戻す
(「ジェネレーターの型を足す」の 9、`carve-render --check-reinitialise` が表のエフェクトを全部確かめる)。

新しく書く自前のエフェクトは、Carve 自前のプラグインの型で書く。音は
`src/kernels/<名前>/` のカーネル (`src/kernels/plugin/PluginKernel.h` の `PluginKernel`) に置き、
`src/plugins/<名前>Plugin.h` では `using XxxPlugin = PluginType<kernels::xx::Xx>;` とするだけにし、
`CorePlugin.cpp` の `coreTypes()` に足す (例: Bitcrusher)。カーネルは `reset()` を持たず、`CorePlugin` が新しく作り直すので、上の決まりは型が守る。
型の中身と、ほかのプラグインを移す手順は [carve-core/docs/README.md](../carve-core/docs/README.md) の
「Carve 自前のプラグインの型」。

表にないままのもの: エフェクト画面のグラフ (`src/app/EffectGraphs.cpp` の
`createEffectGraph`。型ごとに別の画面を作るので、表にしても名前が変わるだけ) と、
コンプレッサーのサイドチェーンのトリガーのフラグ (`CoreRender.cpp` が呼ぶ `plugins::setSidechainTrigger`。
コンプレッサーのカーネル固有)。

## ライセンス

ソースと GitHub Releases は **AGPL-3.0-or-later** ([LICENSE](../LICENSE))。依存関係と
経緯は [NOTICE.md](../NOTICE.md)、Mac App Store 向けの別ビルド (JUCE Starter、
`-DCARVE_APP_STORE=ON`) は [LICENSING.md](../LICENSING.md)、
アプリが表示する第三者表記は [THIRD_PARTY_NOTICES.txt](../THIRD_PARTY_NOTICES.txt)。
