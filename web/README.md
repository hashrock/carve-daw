# Carve の Web 版

`.carve` をブラウザーで開いて鳴らす。音は carve-core (Rust) を WebAssembly にしたもので、アプリと同じエンジン。画面は依存なしの素の JS で書く。

**ベータとして公開している**: https://hashrock.github.io/carve-daw/app/ 。main に入れると `pages.yml` が作り直して載せる。並べるのは `scripts/stage-web-app.py` で、`play/`・`songs/`・英語の辞書とそのライセンスも一緒に置く。GitHub Pages はファイルを 10 分キャッシュさせるので、新旧が混ざらないよう、参照に `?v=<中身のハッシュ>` を付ける。ファイルを名前で読む所を足したら、このスクリプトの正規表現に掛かる書き方 (`fetch("名前")` など) にする。

```
./run.sh --web-app            # wasm をビルドして http://127.0.0.1:8770/ で配る
./run.sh --web-app --once     # ビルドだけ
```

## できること

- 左上のファイルメニュー。項目・並び・ショートカットはアプリのロゴのメニュー (`src/app/FileMenu.h`) と同じ。ないものは外してある: 最近使った項目、作った曲を読むだけのサンプル (`assets/songs/` にある 2 曲だけ出す)、MIDI の読み込み、簡易動画作成 (Quick Video。下の UST動画作成くんが近い)、ツール、Sound Library、設定、アップデートの確認。「閉じる」の ⌘W はブラウザーのものなので付けない。アプリのメニューを変えたら `www/app.js` の `fileMenu` も変える
- `.carve` を開く (メニュー、ドロップ、サンプル曲)、保存する (ダウンロード)。知らない要素や、鳴らせないトラックの設定も、そのまま残す
- 再生・停止・位置の移動 (ルーラー)・ループ (範囲がなければ曲全体。はじめから入)。再生位置を追って画面を送るかどうか (アプリと同じ規則)。再生したまま編集できる
- 「+ Generator」で足した行には、空の Pattern が 1 つ、Playlist の 1 小節目に置かれる (アプリと同じ。Audio の行は空)
- Playlist: クリップを置く・動かす・複製・消す・Pattern の長さを変える、オーディオクリップの頭と終わりを削る、トラックを名前のドラッグで並べ替える (指では選んだトラックだけ)、ミュートとソロ、拡大 (ピンチ、Ctrl / Cmd + ホイール)
- Piano Roll: ノートを足す・動かす・伸ばす・複製・消す、ベロシティ、歌詞。いちばん上の列に Pattern が並び、切り替え・追加・複製・名前の変更 (ダブルクリック)・削除・並び替え (ドラッグ。指では選択中のものだけ) ができる。順序は `PATTERNS` の子の並びで、アプリの一覧も同じ順になる (アプリに並び替えはない)。入りきらない分は横に送り、右端の数から一覧を開く
- Generator: 音源とエフェクトのつまみ、プリセット、エフェクトの追加・並べ替え・オンオフ、サイドチェイン。絵はアプリと同じ配置
- 音のファイル: Sampler・Drum Sampler・SF2・Break Slicer・オーディオクリップ。ファイルは見る人が選ぶ (ボタン、フォルダー、ドロップ)。名前で探すので、`.carve` に書かれた場所と違ってよい
- Break Slicer の切り分け: 線をドラッグで動かす、ダブルクリックで切る、右クリックか長押しで消す。音の頭での自動と等分もある。音符は鳴らしていた区間についていく
- UTAU の音源で歌う: 見る人がフォルダーか zip を選ぶ。連続音・単独音・CVVC・多音階、韓国語と英語も。声のつまみ 12 個。アプリで選んだ声色 (パートとノートごと) でも歌う (ここで選ぶ画面はまだない)。歌は曲を鳴らしながら裏で作り、できた音符から聞こえる (残りの数は右上に出る)。書き出しは全部できてから
- SFZ の音源: フォルダーか zip を選ぶ・落とす。同じフォルダーのほかの `.sfz` には一覧で替えられる。作者が付けたつまみ (オートメーションもできる)、奏法の切り替え、読まなかった命令の表示もある。録音は展開して 512 MB まで
- 最初の画面: 新しい曲、曲を開く、サンプル曲。`.carve`・zip・UST・音・画像・音源は、曲がないときに落としても開ける (音や画像には新しい曲を作る)
- 歌い手の音源がまだない UTAU の行は、仮に Modelled Voice が歌い、上の帯が音源を頼む。曲は書き換えないので、音源を選べばそのまま入れ替わる (アプリでは無音)
- 動画の書き出し (MP4。H.264 と AAC、720p、30 fps): 曲の Visual の行をそのまま書く。選ぶのは縦か横と、終わりのロゴだけ。Quick Video の画面はない。アプリの Quick Video が作った行は、ほかの行と同じように出て、直せる。ブラウザーの WebCodecs を使い、書き出せないブラウザーでは理由を出す
- UST動画作成くん (`?mode=ust-video` を付けて開く): 最初のダイアログに UST・音源・伴奏・キャラクター・背景を落とすと、曲と動画の行を組む。必須は UST だけ。フォルダーでも zip でも、まとめてでもよく、どの欄に落としても中身で振り分ける。組んだら動画の書き出しの画面を開く (普通の画面と同じもの)。文字・見せるパート・歌詞・立ち絵・背景は、閉じて Playlist のクリップを選び、詳細で変える。File メニューの「動画の素材...」で、UST のほかは今の曲のまま入れ替わる (UST を替えると曲を作り直す)。作る行はアプリの Quick Video と同じ (題名の行だけ Web 版のもの)
- UST歌わせくん (`?mode=ust-sing` を付けて開く): UST と UTAU の音源 (いくつでも) と伴奏を落とし、「歌わせる」で曲を作って再生する。普通の画面の上に「歌い手」の帯が付き、音源の入れ替え、半音ずつの高さ (クリップの Transpose)、伴奏の入り切りができる。音源を替えるたびに、UST の先行発声とオーバーラップをその音源に合わせて計算し直す (手で直した値も置き換わる。取り消しは 1 回で戻る)
- Visual の行の表示: Video track (静止画・GIF・Flipbook)・Character (立ち絵)・Piano Roll・Spectrum・Text・Solid Colour を、エフェクト・不透明度・行の重なり・ミュートとソロも含めてアプリと同じ絵で出す。Visual の行がある曲を開くと「ビデオのプレビュー」が出て、再生について動く。縦横の切り替えができ、動画の書き出しの画面を開ける
- Visual の行の編集: 「+ Generator」の Visual から行を足す (Video track 以外は、最初のクリップも置く)。行の空いた所を押すと 1 小節、ドラッグするとその長さのクリップができる。画像は Playlist に落としても置ける。端のドラッグで長さ、⌘D で続けて複製。格子は音のクリップより細かい (拡大に応じて 1/4 拍まで)。クリップを選ぶと、右に見た目の設定が出る。項目・並び・既定値はアプリの `VisualClipPanel` と同じ。文字と立ち絵は、絵の上でドラッグしても動かせる
- 立ち絵: PSD か zip から選ぶ。zip に複数あればどれかを尋ねる。選んだものは一覧に残り、次の行にも同じ大きさと位置で出る。「表情・クレジット」の画面で、口と目に使うレイヤーを替え、クレジットを書き、zip に入った説明書を読める。クレジットは動画を書き出したあとにコピーできる
- UTAU の `.ust` を開く・落とす (伴奏の音や、2 つの入った zip でも)。音符・歌詞・テンポ・Mode2 のピッチ・ビブラート・エンベロープ・先行発声とオーバーラップを読む。空の曲か伴奏だけの曲には、UST のテンポで入る。ほかのトラックがある曲に落とすと、曲のテンポは変えず、秒で同じ位置に入る。音源は UST に書かれた名前で頼む
- OpenUtau の `.ustx` も同じように開く・落とす。トラックごとに 1 行になり、拍子とその変化、描いたピッチ (PITD) とダイナミクス (DYN) も読む
- ノートとクリップのコピー・切り取り・貼り付け (⌘C・⌘X・⌘V か上のボタン)。クリップボードの形はアプリと同じなので、アプリとの間でも使える。マウスの下か、再生位置に入る
- ルーラーのドラッグでループ範囲を作る・端を動かす。右クリックか長押しで消す。クリックは再生位置の移動
- Piano Roll のルーラーを押す・なぞると、再生位置がその Pattern を置いた所へ動く (選んでいるクリップ、再生位置のあるクリップ、いちばん早いクリップの順に探す)
- ボタンは役割ごとに 1 枚の下地にまとめ、間を空ける (`index.html` の `.cluster`)。上のバーは、ファイル (メニュー・曲の名前・保存・書き出し)、編集、再生、右端に表示の切り替え。Piano Roll は、Pattern の長さ、ノート、右端に表示 (グリッドと縦幅)
- 画面の分け方: Playlist と下の欄の境目をドラッグ (下の欄は Piano Roll か Mixer。いちばん下まで下げると閉じる。ダブルクリックで元の高さ)。鍵盤の縦幅はボタンか ⌥ + ホイール、縦のピンチ。どちらもブラウザーに残る
- 音源とエフェクトのつまみ: トラックの名前 (か Mixer の名前) を選ぶと、画面の下から出る。その間 Piano Roll は閉じ、クリップなど、ほかを選ぶか Esc で引っ込めると元に戻る。Visual の行は音符がないので、選んでいる間は Piano Roll を閉じる (設定は右の詳細)。音符の行を選ぶと戻る
- クリップの詳細: クリップを選んでいる間、Playlist の右に出る (狭い画面では下)。長さ・移調・オフセット・Pattern の長さ、オーディオクリップの開始・長さ・ファイル。Visual のクリップは見た目の設定も
- クリップ右上の ⌄ で、鳴らす Pattern の切り替え・新規・複製・長さ合わせ。アプリにある Split と Bounce はまだない
- Master のマスタリングチェーン: 聴くのは MASTERING を押している間だけで、書き出しには必ず通る (アプリと同じ)
- オートメーション: 行の名前の下の ▸ で帯を開き、つまみを選んで点を打つ・動かす・消す (右クリックか長押し)。音量・パンと、音源・エフェクトのつまみ
- ルーラーの上の帯で、途中のテンポと拍子を変える。押すとその場に入力欄が出る。ドラッグで動かし (テンポは拍、拍子は小節ごと)、右クリックか長押しで消す
- テンポの入力。再生位置で効いているテンポ (曲頭のものか、途中の変化) を変える
- 歌う行 (UTAU と Modelled Voice) のピッチを描く (Piano Roll の線のボタンか P)。右ドラッグか消しゴムで歌い手本来の線に戻す。楽器を UTAU と Modelled Voice の間で替えても、描いた線は同じ高さに残る。指では 1 本で描き、2 本で動かす
- Piano Roll の下の帯に、ベロシティのほか、歌のダイナミクス (UTAU)・Bend・Mod の線を描く。帯の左の一覧で選ぶ (音源が読むものだけ出る)。右ドラッグで消す
- 英語の歌 (Modelled Voice (EN) と英語の UTAU 音源)
- トラックの追加と削除、新しい曲
- 行の名前の右クリック (指では長押し) のメニュー: 名前の変更 (その場で入力)、複製、UTAU の音源を選ぶ、楽器の差し替え、削除。差し替えの規則 (残すもの、名前、歌詞の書き直し) はアプリと同じ。アプリのメニューのうち、秒でのオフセット・Bounce・プラグイン・Flipbook はまだない
- 行の音量のつまみ: 縦のドラッグ (Shift で細かく)、ダブルクリックで -6 dB
- Mixer (上のバーのボタン): 音量・パン・ミュート・ソロ・センド・グループ・リターン・マスター、レベルメーター
- WAV の書き出し (24 bit)
- 取り消しとやり直し (200 回)。1 回のドラッグは 1 回で戻る
- 編集中の曲をこのブラウザーに残す (IndexedDB)。閉じても、次に開くと続きから

ファイルはブラウザーの外へ出ない。UTAU と SFZ の音源は、保存する zip にも入れない (作者のもので、大きい)。ブラウザーに残すのも、UTAU は文字の設定と、実際に歌った録音だけ。まだ歌っていない録音が要るときは、フォルダーの選び直しを頼む。SFZ は、選んだ 1 つが使う録音を残す (256 MB を超えるものは残さず、次に開くとき選び直しを頼む)。

| 操作 | マウス | 指 |
|---|---|---|
| 置く | 空いた所をクリック | 空いた所をタップ |
| 選ぶ / 動かす | クリック / ドラッグ | タップ / 選んだものをなぞる (ほかの所をなぞると送る) |
| 消す | 右クリック、右ドラッグ、Delete | 長押し |
| 複製 | Cmd / Ctrl + ドラッグ、⌘D | — |
| クリップを Piano Roll で開く (Visual は詳細を出す)、歌詞を打つ | ダブルクリック | 選んだものをもう一度タップ |
| グリッドを無視 | Alt | — |
| 範囲を選ぶ | 空いた所から Shift + ドラッグ | 空いた所を長押しし、そのままなぞる |

ないもの: Flipbook を描くこと (アプリで描いたものは動く)。この端末にないフォントは、既定のフォントで描く。LFO (アプリでも、今は LFO を割り当てたトラックは鳴らない)。

鳴らせないトラックは、黙って違う音にせず無音にして、理由を画面に出す: 外部プラグイン、LFO を割り当てたトラック。

## 作り

| ファイル | 役目 | アプリでの元 |
|---|---|---|
| `src/tree.rs` | XML と、属性の読み方 | `juce::parseXML`、`juce::var` |
| `src/load.rs` | 読み込みの直し、旧形式の置き換え | `SongLoad.cpp`、`LegacyInstruments.cpp` |
| `src/tempo.rs` | 拍・秒・小節 | `TempoSequence.cpp`、`SongTempo.cpp` |
| `src/clips.rs` | 配置を MIDI にする | `ClipContent.cpp`、`TriggerContent.cpp`、`CoreSong.cpp` |
| `src/convert.rs` | carve-core に渡す曲 | `CoreSong.cpp` |
| `src/files.rs` | 渡されたファイルを carve-core に貸す、オーディオクリップの再生、WAV と AIFF の読み込み | `CoreRender.cpp` の `lendAudio` など |
| `src/singer.rs` | UTAU の音源と声のつまみ、歌う音符の頼みと、できた歌 | `TriggerContent.cpp`、`UtauSinger.cpp`、`SnippetTable` |
| `src/sfz.rs`、`www/sfz.js` | SFZ の文字を読み、録音と一緒に carve-core に貸す形へ並べる | `SfzFile.cpp`、`SfzKernel.cpp` の `Source::index`、`SfzEditor.cpp` |
| `src/breaks.rs`、`www/cuts.js` | Break Slicer の切り分けと、それについていく音符、音の頭の検出 | `BreakModel.cpp`、`BreakAnalysis.cpp`、`GeneratorController.cpp` の `editBreak`・`assignBreak` |
| `src/clipboard.rs` | コピーと貼り付け | `NoteClipboard.h`、`PlaylistClipboard.cpp` |
| `src/line.rs` | 歌い手が歌うピッチの線、ペンで描いた線、歌い手を替えたときの引き直し | `Singing.h`、`PianoRollSinging.cpp`、`SingerSwap.cpp` |
| `src/ust.rs`、`www/ust.js` | UST から曲を始める | `UstImport.cpp`、`UstSongImport.cpp` |
| `src/ustx.rs` | OpenUtau のプロジェクトを読む (使う分だけの YAML も) | `UstxImport.cpp` |
| `src/video.rs`、`www/film.js` | Quick Video の行を曲に作る、動画に出す音符と歌う線と口の動きを並べる。書き出しの画面 | `QuickVideo.cpp`、`VisualNotes.cpp`、`QuickVideoComponent.cpp` |
| `www/materials.js` | 曲を作る素材のダイアログと、落としたファイルの振り分け | — |
| `www/ustvideo.js` | UST動画作成くんの動画の行と、立ち絵の行 | `QuickVideo.cpp` |
| `www/voices.js` | UST歌わせくんの歌い手の帯 | — |
| `www/visuals.js` | Visual の行を、奥からの並び・設定の既定値・エフェクトの動きにする | `VisualSampler.cpp`、`VisualRenderer.cpp` |
| `www/portrait.js` | 立ち絵を探し、口と目を見つけ、口の形ごとに組む (Worker でも動く)。PSD を読むのは carve-core の `psd` | `Portrait.cpp`、`PortraitGuess.cpp`、`PortraitLayers.cpp`、`PortraitPictures.cpp` |
| `www/portraits.js` | このブラウザーに残した立ち絵と、曲の立ち絵との照合 | `Portraits.cpp` |
| `www/gif.js`、`www/spectrum.js` | GIF と Flipbook の全コマ、動画のスペクトラムの高さ | `GifDecoder.cpp`、`Spectrum.cpp` |
| `www/cliplook.js`、`www/place.js` | Visual のクリップの見た目の設定と、絵の上での位置のドラッグ | `VisualClipPanel.h`、`VisualPlaceHandle.h` |
| `www/faces.js` | 立ち絵を選ぶメニューと、表情・クレジットの画面 | `PortraitChooser.cpp`、`PortraitSettings.cpp` |
| `www/preview.js` | ビデオのプレビュー、クリップの呼び名 | `VideoWindow.h`、`VisualClipNames.h` |
| `www/scene.js`、`www/logo.js` | 動画の絵 (canvas) | `VisualRenderer.cpp`、`SongOverlays.cpp`、`LogoEnding.cpp` |
| `www/video.js`、`www/mp4.js` | 絵と音を圧縮し、MP4 に並べる | `VideoEncoderCommon.cpp`、`VideoEncoderApple.mm` |
| `src/live.rs` | 再生中に読むつまみの値、歌の計画 | `CoreRender.cpp` の `bind` |
| `src/document.rs` | 編集・取り消し・未保存の判定 | — |
| `src/rows.rs` | 楽器の差し替え、行の複製 | `GeneratorModel.cpp` の `replaceInstrument`、`SingerSwap.cpp`、`SongModel.cpp` の `duplicateGenerator` |
| `src/view.rs` | 画面が描く JSON | — |
| `src/tables.json` | 型とつまみの表。手で直さない | `carve-render --dump-web-tables` |
| `www/patterns.js` | Pattern の列 | `PatternPicker.cpp`、`GeneratorController.cpp` の `deletePattern` |
| `www/follow.js` | 再生位置を追う | `PlayheadFollower.h` |
| `www/details.js`、`www/panes.js` | クリップの詳細、画面の分け方 | `ClipPropertiesPanel.cpp` |
| `www/` | 画面、Worker (`player.js`)、AudioWorklet (`worklet.js`) | — |

wasm は 2 つ動く。ページの側は曲を編集して描くため、Worker の側は鳴らすため。Worker は約 85 ms 先まで音を作って AudioWorklet に渡す。編集のたびに曲を組み直しても、その間に音が途切れない。SharedArrayBuffer は使わない (要るヘッダーを GitHub Pages が付けられない)。

UTAU の歌だけは、別の Worker (`www/sing.js`、最大 4 つ) が作る。1 音符に数十 ms かかり、音を作る側で待つと途切れるため。`player.js` が足りない音符を頼み、`www/choir.js` が配って、できたものを返す。音源のフォルダーを読むのは `www/voicebank.js`。英語の辞書 (`assets/voice/en-dict.txt`、3.3 MB) は、英語の歌がある曲を開いたときだけ読む。`serve.py` が `/en-dict.txt` として配る。

ファイルは `www/media.js` が読み、ページと Worker の両方が持つ。WAV と AIFF はアプリと同じ値になるように自分で読み、ほかの形式 (MP3、FLAC など) はブラウザーに任せる。形式とブラウザーによっては、アプリとわずかに違う音になる。

動画は、WAV と同じ Worker (`www/export.js`) が書き出す。画面の見本もプレビューも書き出しも `www/scene.js` の同じ絵。AAC の圧縮は頭に無音を足すが、その長さはブラウザーによって違い、教えてもくれない。`www/video.js` が短い音を圧縮して戻し、ずれを測って、MP4 の編集リストで飛ばす。MP4 を並べる `www/mp4.js` は自前で、映像 1 本と音 1 本の形だけを書く。

立ち絵は配ってはいけないものが多いので、アプリと同じく曲には入れない。曲にあるのは、どのファイルか (SHA-256・大きさ・名前) だけ。ファイルは一度選ぶと、このブラウザー (IndexedDB) に残り、同じ立ち絵の曲ならどれでも出る。選んだ表情・クレジット・最後に置いた位置も、曲でなくブラウザーに残す。保存する曲にも素材ごとの zip にも入らず、外にも送らない。File メニューの「残してある立ち絵を消す」で消える。読むのは立ち絵ごとに別の Worker で、終わったら捨てる (大きい絵を読むと wasm のメモリーが増えたまま戻らないため)。

保存は、足したファイルがある曲だけ zip になる。中身はアプリの「曲とファイルをまとめる」と同じ並びで、展開した `.carve` をアプリで開ける。アプリで作った曲は、元のファイルの場所を書いたままの `.carve` で保存する。

つまみの絵は、ヘルプのページと同じもの (`carve-core/web/www` の `layout.js` と `generators.json`) を使う。`serve.py` が `/play/` として配るので、写しは作らない。サイトでも同じ場所に置く。

編集は画面が JSON で頼み、`document.rs` が曲の木に対して行う。ドラッグの間は、毎回「始まりからの変化の全部」を同じ `step` で送る。

## 変えたら回すもの

```
cd web && CARGO_TARGET_DIR=../carve-core/target cargo test --release
scripts/web-app.sh --once && node web/check.mjs
scripts/check-web-song.sh     # アプリと比べる。build/carve-render が要る
```

動画の絵 (`scene.js`、`logo.js`) を数字で比べる検査はない (重なりの順、設定の既定値、エフェクトの動きは `check.mjs` が見る)。元を変えたら、同じ曲の 1 コマをアプリと並べて見る。

同じ規則が C++ と Rust に 2 つある。**左の列の元を変えたら Rust も直し、`scripts/check-web-song.sh` で確かめる。** エンジンに渡す曲が数値まで同じで、書き出しの差が -80 dBFS 以下であることを見る。UST と `.ustx` は、アプリ (`carve-render --ust-song`) と同じ音符・ピッチ・ダイナミクスになるかを見る。ファイルを使う曲は `examples/files_song.rs` がその場で作る (UTAU の音源も。音はリポジトリに入れない)。wasm の歌だけは波形が変わりうるので (声のモデルが最下位ビットの差に敏感)、そのときは音量で比べる。新しい規則は `tests/everything.carve` に足し、`CARVE_DUMP_SONG=web/tests/everything.json` で正解を作り直す。声に描いたピッチは `tests/drawn-pitch.carve` に分けてある (`everything.carve` の Fold では、線があると最下位ビットの差が Mac で別の波形に育つ)。型やつまみを足したら `scripts/web-app.sh --once --refresh`。
