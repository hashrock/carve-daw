# carve-core 移行後の設計レビューと回帰テストの追跡

対象は移行後の 9c06f1f。静的レビューで見つかったリスクをまとめる。各項目の本文とリンクは 9c06f1f の時点のもので、「状況」は 2026-12-25 にコードと照らした結果。

## 優先して検証する項目

- [x] **ループ境界で MIDI・音声クリップ・Automation の時間を揃える**
  [player.rs](https://github.com/hashrock/carve-daw/blob/9c06f1f/carve-core/src/player.rs#L1491-L1583) は MIDI の収集時にループで区間を分けるが、[クリップ再生](https://github.com/hashrock/carve-daw/blob/9c06f1f/carve-core/src/player.rs#L1690) とミックスはブロック先頭から連続した時刻を使う。512 サンプルの途中で折り返す曲にクリック音、MIDI、音量変化を置き、境界で分割してレンダーした結果と比較する。各処理で同じ時間区間を共有する。
  状況: 対応済み。折り返しでブロックを区間に分け、区間ごとに楽器からマスターまで描く。`carve-core/tests/loop_boundary.rs` が、折り返しでブロックを切った描画とビット単位で比べる。エフェクトの遅延ぶん遅れて出る音のフェーダーの Automation は、折り返しの直後だけループの頭より前の値を読む (以前から同じ。未対応)。
- [ ] **レイテンシー補正の計算を一元化する**
  [Rust](https://github.com/hashrock/carve-daw/blob/9c06f1f/carve-core/src/player.rs#L568-L575) は Effect の遅延を合算し、[C++](https://github.com/hashrock/carve-daw/blob/9c06f1f/src/sync/CoreRender.cpp#L431-L472) は Instrument を含めて入力時刻を計算する。既知の遅延を持つ外部音源と基準トラックで、出音と Automation の位置を比較する。Group、Return、Sidechain も検証し、Rust で確定した入力遅延をホストへ渡す。
  状況: 一部。計算は 4616453f で Rust (`player.rs`) に一本化した。残りは Instrument の遅延で、エフェクトが Automation を読む位置には入るが、ミックスの位置合わせと出力全体の遅延には入らない。Carve の音源は遅延 0 なので、影響するのは遅延のある外部音源だけ。
- [x] **キュー満杯時にも Stop と NoteOff を失わない**
  [64 件のキュー](https://github.com/hashrock/carve-daw/blob/9c06f1f/carve-core/src/player.rs#L1233) に対し、[再生制御](https://github.com/hashrock/carve-daw/blob/9c06f1f/src/sync/CoreRender.cpp#L1601-L1622) は送信結果を無視し、ガイドノートは解放失敗時も記録を消す。消費を止めてキューを満杯にし、再開後に停止と消音が完了し UI と Player が一致することを確認する。Seek と Loop は最新値への集約を検討する。
  状況: 対応済み (fdf5d78b、2a360753)。入らないコマンドは Controller が順に持って待つ。続いた Seek と Loop は最新だけを残す。`spec/transport.qnt` にもモデルがある。
- [x] **ロード失敗時に再生中の曲と編集内容を区別する**
  [CorePlayback::load](https://github.com/hashrock/carve-daw/blob/9c06f1f/src/sync/CoreRender.cpp#L1576-L1599) は成功前に song と listening を更新する。通常の再ロード失敗はログのみで、デバイスのレート変更時はロード結果を確認せず再生を再開する。失敗を注入し、適用済みの状態を識別でき、ユーザーに通知され、再試行で復旧することを確認する。
  状況: 対応済み。失敗の理由は `CorePlayback::getLoadError`、鳴らせる曲があるかは `hasSong` でわかる。編集の反映に失敗したら前の版が鳴り続け、別の曲を開いて失敗したら前の曲は残さず無音にする。レート変更後の失敗では再生を止める。どの場合もアプリが理由と「再試行」を出し、次の編集・Play・Reset Sound でも読み直す。`tests/LoadFailureTests.cpp` が、ロードを失敗させて確かめる。読めない `.wav` は、ほかの形式と同じくそのトラックだけを外す (前は曲全体のロードが失敗した)。8-bit など carve-core が読まない WAV は、JUCE で読んで変換して鳴らす。

## 続けて整理する項目

- [x] **除外した音の影響を再生時にも表示する**
  [CoreSong.cpp](https://github.com/hashrock/carve-daw/blob/9c06f1f/src/sync/CoreSong.cpp#L743-L795) では非対応クリップで Generator 全体がミュートされ、Sidechain の参照先が除外されると Master の全 Effect が外れる場合がある。書き出し完了時の通知に加え、通常再生時と書き出し前にも対象と理由を提示する。
  状況: 対応済み。再生用にロードするたび、外したものが変われば理由つきで知らせ、書き出しのダイアログは書き出す前に示す (Mix Check と書き出し完了時の表示は前からある)。外し方そのもの (クリップ 1 つで Generator 全体、Sidechain の参照先で Master の全 Effect) は変えていない。
- [x] **ホストの状態を Engine ごとに所有する**
  [theHost](https://github.com/hashrock/carve-daw/blob/9c06f1f/src/sync/CoreRender.cpp#L919-L963) の可変状態を共有する範囲を見直す。再生・書き出し・解析を切り替えたとき、曲や動作モードが混ざらないことを検証する。
  状況: 対応済み (f9ec47ec)。
- [x] **編集時の再構築コストを計測する**
  [core.reload](https://github.com/hashrock/carve-daw/blob/9c06f1f/src/app/MainComponent.cpp#L570-L586) を曲の変換、JSON 処理、Arrangement 構築に分けて計測する。大規模な曲でノート一つの移動と Volume 変更を測り、結果に応じてパラメータ更新・トラック更新・グラフ再構築を分ける。
  状況: 対応済み。`CorePlayback::getLoadTimes` と `carve-render --bench-reload` で分けて測れる。変換と受け渡しを型付きにし (705b25b7)、変わらないトラックを使い回す (9ecd0c24) ことで、ベンチの曲で約 245 ms から 18.5 ms になった。
- [ ] **責務ごとにファイルを分割する**
  時間管理と遅延補正の担当を決めてから、player.rs の Transport、スケジュール、グラフ構築と、CoreRender.cpp のホスト、再生、書き出し、解析を切り分ける。既存のオーディオスレッド外での構築・破棄とインスタンス再利用は維持する。
  状況: 未対応。
