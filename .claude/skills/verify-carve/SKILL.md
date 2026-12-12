---
name: verify-carve
description: Carve DAW のデスクトップアプリ (macOS) を自分でビルドして起動し、Cua Driver でユーザーと同じように操作して、変更が動くことを証拠つきで確かめる。ヘッドレスの検査 (テスト、playground のスナップショット、carve-render) では見えないこと、つまり本物のウィンドウでの見た目や反応、ウィンドウをまたぐ操作の流れを確かめるときに使う。
---

# verify-carve: 動いているアプリで確かめる

Carve DAW (JUCE + tracktion のデスクトップアプリ) を、このチェックアウトのビルドで 1 つ起動して、Cua Driver (`cua-driver` CLI) で操作する。証拠はスクリーンショットと accessibility tree の値で、`build/verify-runs/<run-id>/` に残す。

## まず、GUI が要るかを決める

ユーザーの方針で、GUI は**必要なときだけ**使う。先にヘッドレスで確かめられないかを見る。

| 確かめたいこと | 使うもの |
|---|---|
| モデル・undo・保存・同期の挙動 | `./run.sh --check`、`./run.sh --sync-test` (AGENTS.md の表) |
| コンポーネント 1 つの見た目 | `./run.sh --playground --story <名前> --snapshot out.png` ([docs/ui-playground.md](../../../docs/ui-playground.md)) |
| 音、書き出し、`.carve` の読み込み | `build/carve-render_artefacts/Release/carve-render song.carve out.wav` ほか (docs/DEVELOPMENT.md「CLI」) |
| 本物のウィンドウでの反応、ウィンドウをまたぐ流れ、メニュー、再生中の UI | **このスキル** |

## 起動 (Launch)

```sh
SK=.claude/skills/verify-carve
RUN=$($SK/scripts/launch.sh)            # build してから起動。--no-build でビルドを飛ばす
RUN=$($SK/scripts/launch.sh my-check)   # run-id を自分で付ける
```

- `cmake --build build --target carve --parallel 8` を回し、`build/carve_artefacts/Release/Carve DAW.app` の実行ファイルを直接起動する。`build/` が configure されていなければ先に `cmake -B build -DCMAKE_BUILD_TYPE=Release`。
- 起動の完了は、メインウィンドウ (`<曲名> - Carve DAW`) が `cua-driver list_windows` に出たこと。出るまで最大 30 秒待つ。起動直後は空の曲 `Untitled` が開いている。
- 実行ディレクトリ `$RUN` に `pid`、`window` (メインウィンドウの id)、`commit`、`app.log`、`build.log` が書かれる。
- pid は `$!` から取る。`pgrep` は使わない。ほかのセッションが同じパスのアプリを動かしていることがあり、取り違えると他人のウィンドウを操作してしまう。

## 診断 (Doctor)

何かおかしいときは、まずこれを実行する。読むだけで、何も変えない。

```sh
$SK/scripts/doctor.sh "$RUN"
```

確かめること: pid が生きていて、このチェックアウトの実行ファイルであること。実行ファイルが HEAD のコミットより新しいこと。メインウィンドウが出ていること。Cua Driver に Accessibility と Screen Recording の権限があること。UI の言語の設定も表示する。権限がなければユーザーに頼む。自分で許可しない。

## 操作 (Drive)

ジャーニー (Cua Driver の `run_script` の本体、JavaScript) を 1 つずつ実行する。

```sh
$SK/scripts/drive.sh "$RUN" $SK/journeys/open-sample-song.js
$SK/scripts/drive.sh "$RUN" $SK/journeys/transport-playback.js
```

- `drive.sh` は、ジャーニーの先頭に定数 `PID`、`MAIN` (メインウィンドウの id)、`OUT` (実行ディレクトリ) を足して実行する。返り値を表示し、ドライバーの応答全体を `$RUN/<名前>.json` に保存する。スクリプトが例外を投げたとき、または `{pass:false}` を返したときは終了コード 1。
- 機能ごとの手順と、何が証拠になるかは [features/README.md](features/README.md) にある。新しいジャーニーは `journeys/` に置き、同じ形 (`{pass, ...観察した値}` を返す) にする。
- 操作の手がかりは、安定したものを選ぶ:
  - ボタンの名前 (`{role:"AXButton", name:"Generator"}`)、または help (ツールチップ) の文字列を `getState({query})` で探して得たトークン。transport のボタンには名前がなく、help だけがある。
  - JUCE のポップアップメニューは `menu` という名前の別ウィンドウになる。`list_windows` で見つけて、`AXMenuItem` を押す。
  - Playlist の行とクリップは accessibility tree に出ない。画面の座標を使うのは最後の手段で、その場合は同じ `run_script` の中で `getState({include_screenshot:true})` を読んでから押す。
- トークンは読むたびに入れ替わる。スクリーンショットを撮るために `get_window_state` を呼んだら、その後の操作には新しく読んだトークンを使う。
- ラベルは日本語。UI の言語は `~/Library/Carve DAW/Settings.xml` の `language` で決まり、未設定ならシステムの言語に従う。この Mac では日本語。

## 証拠 (Evidence)

- 証拠はすべて `$RUN` (= `build/verify-runs/<run-id>/`) に置く。`build/` は git の管理外で、片付けでも消さない。
- 何をしたか (ジャーニーと、返り値に入れた操作前の値) と、その結果の状態 (操作後の値とスクリーンショット) の両方を残す。最後の画面だけでは足りない。
- 実際のユーザーの経路を通る。内部の setter やテスト専用の入口は使わない。
- 画面に見えることに加えて、副作用も確かめる。未保存の印はウィンドウタイトルの `*`、undo の可否は「取り消す」ボタンの `enabled` で読める。ファイルを書く機能なら、書かれたファイルを開いて確かめる (`.carve` なら `carve-render` でレンダリングできることも見る)。
- スクリーンショットは必ず `Read` で開いて見る。ファイルができただけでは、写っている中身の証明にならない。
- 報告には、ジャーニーの JSON とスクリーンショットのパスを書く。

## 片付け (Cleanup)

```sh
$SK/scripts/cleanup.sh "$RUN"
```

この実行で起動した pid だけを止める。その pid がもうこのチェックアウトのアプリでなければ何もしない。`$RUN` の証拠は残す。プロセス名で kill しない (`pkill -f "Carve DAW"` は他のセッションのアプリも止めてしまう)。失敗した試行の後にも必ず実行する。

## 共有しているもの (分離の限界)

- 設定 `~/Library/Carve DAW/Settings.xml` は、ユーザーが普段使うアプリと共有している。`HOME` を変えても分けられない (JUCE は本当のホームを見る)。設定画面を変える操作、最近使った曲の一覧に足す操作 (保存、ファイルを開く) をするときは、何が書き換わるかを先に確かめる。
- 再生すると、既定の出力デバイスから実際に音が鳴る。再生は短くする。
- 同時に複数のインスタンスを起動できる。ただし、他のセッションのインスタンスは操作しない。対象は必ず `$RUN/pid` で指定する。
- ネイティブのファイルダイアログ (保存、開く) に文字を入力しない。ユーザーは日本語 IME を使っていて、入力が届かない。曲の読み込みは「サンプル曲を開く...」から行う。任意の `.carve` を確かめたいときは `carve-render` を使う。アプリはコマンドライン引数でファイルを開かない。
