# AGENTS.md

コーディングエージェント向けの入口。ツールで強制できない判断と、変更ごとに回す検査だけを書く。
手順の詳細は [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) にある。ここと食い違ったら DEVELOPMENT.md が正しい。

## 変更したら回すもの

迷ったら `./run.sh --check-full`。PR の前には必ず回す。

| 変えたもの | 回すもの |
|---|---|
| どれでも | `./run.sh --check` (層・翻訳・孤立ファイル・clang-tidy・`carve-tests`・Quint)。format は参考表示 |
| `src/model` | 上に加えて、該当するプロパティテストを多めに: `RC_PARAMS="max_success=2000" ./run.sh --test "<名前>"` |
| `src/sync`、undo / 保存まわり | `./run.sh --sync-test`。挙動を変えたら `spec/` の該当モデルも直して `scripts/check-specs.sh`。`spec/document.qnt` を変えたら `python3 scripts/quint-traces.py` でトレースを作り直す |
| 音声経路 (`src/plugins`、`src/voice`、`src/kernels`、ミキサー) | `./run.sh --render --check-signal-path`、`--check-note-offs`。音を変えないはずの変更は、main のビルドと WAV を `cmp` で比べる (DEVELOPMENT.md の「Sanitizer」の末尾) |
| `applyToBuffer` を足す・触る | 先頭に `CARVE_REALTIME_SCOPE;`。`./run.sh --sanitize realtime --render --demo out.wav` |
| ファイルの読み込み (`.carve`、`.ust`、MIDI、GIF、UTAU) | `scripts/fuzz.sh --replay`。直したら再現入力を `fuzz/corpus/` に置き、`scripts/fuzz.sh --seconds 600 <対象>` も回す (DEVELOPMENT.md「ファジング」) |
| UI | `./run.sh --playground --story <名前> --snapshot` で前後を見比べる ([docs/ui-playground.md](docs/ui-playground.md)) |
| 文言 (`TRANS`) | `Translations_ja.h` に訳を足す。DAW / Carve の概念名 (Generator、Pattern、Mixer など) は訳さず英語のまま (ファイル冒頭の方針) |

RapidCheck が落ちたら、ログの `RC_PARAMS="reproduce=..."` をそのまま付けて再現する。シードに依存する失敗も、たまたまでは済ませない。

## 守ること

- **層**: `base ← kernels ← voice/visual ← model ← plugins ← sync ← export ← app`。下の層から上の層を `#include` しない (`scripts/check-layers.py`)。
- **型ごとの違いは表に書く**: ジェネレーターは `src/model/GeneratorTypes.cpp`、エフェクトは `src/plugins/EffectTypes.cpp`。型の名前で分岐するコードを増やさない (DEVELOPMENT.md「ジェネレーターの型を足す」)。
- **曲のツリーの子を undo なしで足したり消したりしない**: JUCE の undo 履歴は子を index で覚える。プロパティの書き換えや末尾への追加ならよい (`Generator::setInternalState` のコメント)。
- **未保存の判定は比べて決める**: フラグを立てない。`MainComponent::capturedDocument` と `model::isSameDocument`。
- **ビルドのジョブ数は必ず書く**: `cmake --build build --parallel 8`。素の `--parallel` は make で `-j` 無制限になる。
- **PCH**: Mac では `tracktion_engine.h` を PCH にしている。そのため `#include` の書き忘れが Mac では見えない。CI の `no-pch` ジョブで見つかる。手元では `-DCARVE_USE_PCH=OFF` で確かめる ([docs/build-time-profile.md](docs/build-time-profile.md))。
- **警告はエラー**: 自前のターゲットでは switch・return-type・uninitialized・shadow がエラーになる。JUCE の基底クラスのメンバーと同じ名前のローカル変数 (`text`、`cursor` など) も、GCC と MSVC では shadow になる。
- **コードのコメントは英語**: 既存のコメントと同じく、なぜそうしたかを書く。ドキュメント (`docs/`) は日本語。

## よくある変更の手順

必要なときだけ読む。

- ジェネレーターの型を足す / エフェクトを足す: DEVELOPMENT.md の同名の節
- ジェネレーターをカーネルに切り出す: [docs/kernels.md](docs/kernels.md)
- 状態遷移のバグを疑うとき: `spec/` の Quint モデル ([spec/README.md](spec/README.md))
