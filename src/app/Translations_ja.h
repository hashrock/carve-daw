#pragma once

// The Japanese table (see Localisation.h): JUCE's LocalisedStrings format, one
// "English" = "日本語" per line. The English side has to match the TRANS()
// argument exactly, punctuation and all, or the line does nothing.
//
// Written for students meeting a DAW for the first time: plain words, and
// the polite form for the questions a dialog asks.
//
// 用語と表記（新しい行もこれに合わせる）:
//   - 外来語の語末の長音は付ける: フォルダー、エディター、エンコーダー、
//     ポインター、サーバー。
//   - Voicebank / voicebank は「ボイスバンク」（「音源」とは訳さない）、
//     Installed は「インストール済み」、書き出す形式としての video は「動画」、
//     picture は「画像」、paste は「貼り付け」、New X（作る操作）は「新規 X」、
//     Refresh は「再読み込み」（Update の「更新あり」と分ける）。
//   - 単位: 秒は「秒」（"s" と混ぜない）、ミリ秒は「ms」、拍・小節は漢字。
//     数字と日本語の間には半角スペース（「<n> 個」「1.00 秒」）。
//   - 記号: 文中の補足は全角（）、ショートカットキーや略語の補足は半角
//     ( )（「再生 (スペース)」「(TPDF)」）。見出しと説明の区切りは全角「：」、
//     ラベルと値の区切りは半角「: 」（「作者: <name>」）。「）。」のように
//     全角の閉じ括弧と句点を続けない（間が空いて見える）。
//   - キー操作は「対象を キー+操作」の順（「ノートを Cmd+ドラッグ」）。
//   - 訳さないもの: キーの名前（Cmd, Shift, Ctrl）、BPM、プラグインの
//     パラメーター名、Oct -/+。
//   - ピアノロールも同じ考え方で、画面に名前として出るもの（ツールの設定、
//     パラメーター、モード、レーン、奏法、再生モードの名前と略号）は英語:
//     Grid, Quantise, Strength, Swing, Snap, Velocity / Vel, Retrigger,
//     Roll Step / Step, Buzz Pitch / Buzz, Slide Out / Slide, Pitch Bend /
//     Bend, Mod Wheel / Mod, Vibrato / Vib, Portamento / Port, Dynamics /
//     Dyn, Phon, Play / Roll / Tune / Ramp / Off, Forward / Reverse /
//     Tape Stop / Fade In / Fade Out / Buzz, Crescendo / Decrescendo,
//     Into the note / Auto / Pluck / Hammer / Slide, Out / Stay。
//     ツールチップの説明部分（「名前：…する」の「…」）は日本語で、文中で
//     名前を指すときは英語名を使う。描画・選択などのツール、ノート、歌詞、
//     値の表示（「<n> ms 早く」）は日本語。
//   - UTAU の歌唱パラメーターだけは UTAU の日本語の用語にそろえる:
//     Preutterance / Timing は「先行発声」、Overlap は「オーバーラップ」。
//     Consonant は「子音」（Consonant Length は「子音の長さ」）: Carve の値は
//     子音の長さの倍率で、UTAU の「子音速度」とは向きが逆なので、その名前は
//     使わない。レーンの略号 Pre / Ovl / Cons は英語。値が 0（ボイスバンクや
//     録音のまま）の表示は「元のまま」。
//   - DAW / Carve の概念名も訳さない。ボタンや見出しだけでなく、メニュー・
//     説明・ダイアログの文中でも英語のまま書く（「新規 Generator で使う」
//     「Pattern の名前を変更」）:
//       Mixer, Browser (Sample Browser), Generator, Pattern (Pattern Editor),
//       Song（Pattern / Song のモード）, Playlist, Piano Roll, Clip
//       (Audio clip), TEMPO / SIG, Sound Library, Flipbook, Video（画面と
//       書き出し形式の名前）, Video track / Audio track / Reference track
//       （Generator の種類）, Master, Group（Mixer のバス）, Mastering
//       モード, 楽器・エフェクトの名前（Kick Designer, Ducker ...）。
//     目安: 画面やボタンに名前として出てきて、ユーザーがその名前で機能を
//     探す・覚えるもの（固有名詞的なもの）は英語。一般的な操作や動作（保存、
//     開く、削除、再生、ループ、小節、長さ ...）と説明的な言葉は日本語。
//     次は一般の言葉として日本語のまま: トラック、エフェクト、プリセット、
//     プラグイン、サンプラー / ドラムキット / スライサー（楽器の種類として
//     説明するとき）、オートメーション、レーン、レイヤー、ステム、パッド、
//     ボイスバンク、マスタリングチェーン、ファイルとしての「曲」。
//     ボタンが概念名だけの行も "Mixer" = "Mixer" と書いて残す（消すと
//     check-translations.py が未翻訳と数える）。
//   - 訳が英語より長くて決まった幅に入らないときは、詰めて押し込まない:
//     幅を測って広げる（TextFit.h の widthFor）か、短い言い方にする。
//
// 概念名の機械用の写し。check-translations.py がここを読み、英語に concepts
// の名前（大文字始まりの語として）がある行は日本語にも同じ綴りで出ているか、
// 日本語に katakana の書き方が出ていないかを確かめる。上の方針を変えたら
// ここも変える。Song は「Song モード」と「Song」1 語のボタンだけが概念名で、
// ファイルとしての Song は「曲」なので Song mode と書いている（括弧の中は
// 日本語に出ていればよい綴り:「Song モード」）。Video も書き出す
// 形式としては「動画」なので一覧には Video track だけを置く。tempo は一般の
// 言葉（テンポ）で、概念名はラベルの TEMPO だけ。
//   concepts: Mixer, Sample Browser, Browser, Generator, Pattern Editor, Pattern, Song mode (Song), Playlist,
//   concepts: Piano Roll, Clip, TEMPO, SIG, Sound Library, Flipbook, Video track, Audio track,
//   concepts: Reference track, Master, Group, Mastering
//   katakana: ジェネレーター, ジェネレータ, パターン, プレイリスト, ピアノロール, ピアノ・ロール, クリップ,
//   katakana: ミキサー, ブラウザー, ブラウザ, フリップブック, マスタリングモード, マスタリング モード,
//   katakana: リファレンストラック, ビデオトラック, オーディオトラック, サウンドライブラリ, マスター,
//   katakana: グループ, ソングモード, ソング モード
namespace carve::app::translations
{

// The table, in pieces japaneseTable() (Localisation.h) joins. MSVC refuses
// a single string literal over 16KB, so each piece is several adjacent
// literals -- which C++ joins into one string, and MSVC refuses one of those
// past 64KB too, so past that a piece of its own starts. scripts/
// check-translations.py reads every literal, in order.
inline constexpr const char* japaneseParts[] = {
R"ja(language: Japanese
countries: jp

// JUCE's own: the alerts' buttons, the Apple menu.
"OK" = "OK"
"Back" = "戻る"
"Cancel" = "キャンセル"
"Yes" = "はい"
"No" = "いいえ"
"Hide" = "隠す"
"Hide Others" = "ほかを隠す"
"Show All" = "すべてを表示"
"Quit" = "終了"

// Main.cpp
"About <name>" = "<name> について"
"Third-Party Notices..." = "サードパーティの表記..."
"Settings..." = "設定..."
"File" = "ファイル"
"Edit" = "編集"
"View" = "表示"
"Help" = "ヘルプ"
"New" = "新規"
"Open..." = "開く..."
"Clear Menu" = "メニューを消去"
"Open Recent" = "最近使った項目を開く"
"Open Sample Song" = "サンプル曲を開く"
"Save" = "保存"
"Save As..." = "別名で保存..."
"Undo" = "取り消す"
"Redo" = "やり直す"
"Sample Browser" = "Sample Browser"
"Mixer" = "Mixer"
"Piano Roll" = "Piano Roll"
"Play from the Computer Keyboard" = "PC キーボードで演奏"
"Quick Start Guide" = "クイックスタート"
"Sound Library..." = "Sound Library..."
"Plugins..." = "プラグイン..."

// MainComponent.cpp
"Send to Drum Kit" = "ドラムキットに送る"
"The kit has no empty pads." = "キットに空いているパッドがありません。"
"<sent> of <total> slices sent - the kit ran out of empty pads." = "<total> 個のスライスのうち <sent> 個を送りました。キットの空きパッドが足りません。"
"Bar <n>" = "<n> 小節目"
"Bars <first>-<last>" = "<first>〜<last> 小節目"
"<n> bar" = "<n> 小節"
"<n> bars" = "<n> 小節"
"<n> beats" = "<n> 拍"
"Pattern \"<name>\" (<length>)" = "Pattern「<name>」（<length>）"
"No pattern to bounce" = "バウンスする Pattern がありません"
"<bars> (Loop)" = "<bars>（ループ）"
"Whole Song (<bars>)" = "曲全体（<bars>）"
"The song is empty" = "曲が空です"
"Bounce" = "バウンス"
"<reason>." = "<reason>。"
"A render is already running." = "すでに書き出し中です。"
"Nothing to bounce." = "バウンスするものがありません。"
"The bounce failed: <error>" = "バウンスに失敗しました: <error>"
"Choose a folder for songs" = "曲を保存するフォルダーを選択"
"Save song" = "曲を保存"
"In <folder>" = "保存先: <folder>"
"Choose Folder..." = "フォルダーを選択..."
"Save failed" = "保存できませんでした"
"Could not write <file>" = "<file> に書き込めませんでした。"
"Unsaved changes" = "保存されていない変更"
"<name> has changes that have not been saved." = "<name> には保存されていない変更があります。"
"Don't Save" = "保存しない"
"Open song" = "曲を開く"
"Open failed" = "開けませんでした"
"Could not read <file>" = "<file> を読み込めませんでした。"
"Nothing to capture: play something on a MIDI keyboard or the computer keyboard (Cmd+K) first" = "Capture するものがありません。先に MIDI キーボードか PC キーボード (Cmd+K) で弾いてください"
"The computer keyboard plays notes (Cmd+K to stop)" = "PC キーボードでノートを弾けます (Cmd+K でやめる)"
"The computer keyboard is back to shortcuts" = "PC キーボードをショートカットに戻しました"
"No reference track: add one with + Generator > Reference track" = "Reference track がありません。+ Generator > Reference track で追加できます"
"No audio output device, so nothing can be heard" = "オーディオの出力デバイスがないため、音が出ません"
"Gestures" = "操作のヒント"
"Nothing to paste: copy clips first (Cmd+C)" = "貼り付けるものがありません。先に Clip をコピーしてください (Cmd+C)"

// SampleSongMenu.h
"four-on-the-floor house, 124 BPM" = "四つ打ちのハウス、124 BPM"
"hip-hop beat, 88 BPM" = "ヒップホップのビート、88 BPM"
"ambient, no drums, 72 BPM" = "ドラムなしのアンビエント、72 BPM"
"recorded drums and electric bass, 96 BPM" = "生ドラムとエレキベース、96 BPM"
"the smallest song: bass, chords and a melody" = "いちばん小さな曲：ベース・コード・メロディー"

// PlaylistEmptyHint.h
"Drag along a Generator's row to place its Pattern on the Playlist" = "Generator の行をドラッグすると、Pattern を Playlist に並べられます"
"Drag along a Generator's row to place its Pattern on the Playlist (Paint, B)" = "Generator の行をドラッグすると、Pattern を Playlist に並べられます (ペイント、B)"
"Start a song" = "曲を作りはじめる"
"+ Generator: add an instrument" = "+ Generator で楽器を追加"
"Double tap its pattern, then tap or drag to draw notes in the Piano Roll" = "Pattern をダブルタップして、Piano Roll でノートを描く"
"Double-click its pattern, then click or drag to draw notes in the Piano Roll" = "Pattern をダブルクリックして、Piano Roll でノートを描く"
"Play to hear it" = "再生ボタンで聴く"
"Space to play" = "Space で再生"
"Open a Sample Song..." = "サンプル曲を開く..."
"No gestures to show here" = "ここで使える操作はありません"

// TransportBar.cpp
"Pattern: loop the patterns you are working on. Song: play the Playlist as arranged." = "Pattern：編集中の Pattern をくり返し再生します。Song：Playlist に並べたとおりに曲を再生します"
"Play notes from the computer keyboard (Cmd+K)" = "PC キーボードでノートを弾く (Cmd+K)"
"Computer keyboard" = "PC キーボード"
"MASTERING" = "MASTERING"
"Mastering mode is on: you are hearing the mastering chain. Click to turn it off (Shift+Cmd+M)" = "Mastering モードがオンです。マスタリングチェーンを通した音を聴いています。クリックでオフ (Shift+Cmd+M)"
"Connect a MIDI keyboard, or play the computer keyboard (Cmd+K), to record" = "MIDI キーボードをつなぐか、Cmd+K で PC キーボードを使うと録音できます"
"Analyzer..." = "アナライザー..."

// MissingMediaWindow.cpp
"Locate each file, or search a folder for all of them by name. The song plays without them until they are found." = "ファイルを 1 つずつ探すか、フォルダーを選んで名前でまとめて探してください。見つかるまでは、それらのファイルなしで曲が再生されます。"
"<n> file could not be found" = "<n> 個のファイルが見つかりません"
"<n> files could not be found" = "<n> 個のファイルが見つかりません"
"Locate <name>" = "<name> を探す"
"Search for missing files in..." = "見つからないファイルを探すフォルダー..."

// MissingMediaWindow.h
"Locate..." = "探す..."
"Search in folder..." = "フォルダー内を探す..."
"Ignore" = "無視"
"Missing files" = "見つからないファイル"

// BounceProgressWindow.h
"Bouncing <name>..." = "<name> をバウンス中..."

// ClipPropertiesPanel.cpp
"Relocate <name>" = "<name> の場所を指定"
"Relocate audio clip" = "Audio clip の場所を指定"

// ExportComponent.cpp
"Export stems..." = "ステムを書き出す..."
"Export..." = "書き出す..."
"Export" = "書き出し"
"Loudness" = "ラウドネス"
"As mixed" = "ミックスのまま"
"Streaming (-14 LUFS, -1 dBTP)" = "配信向け (-14 LUFS, -1 dBTP)"
"Apple Music, podcasts (-16 LUFS, -1 dBTP)" = "Apple Music・ポッドキャスト向け (-16 LUFS, -1 dBTP)"
"Loud master (-9 LUFS, -0.3 dBTP)" = "音圧高め (-9 LUFS, -0.3 dBTP)"
"Broadcast, EBU R128 (-23 LUFS, -1 dBTP)" = "放送向け、EBU R128 (-23 LUFS, -1 dBTP)"
"Bring the mixdown to this integrated loudness with one gain over the whole file -- no limiting. If that would put the true peak over the ceiling, it stops at the ceiling." = "ファイル全体に同じゲインをかけて、このラウドネスにそろえます（リミッターはかけません）。トゥルーピークが上限を超えるときは、上限で止めます。"
"Add a little noise as the floats are rounded to 16 bits, so quiet passages fade into hiss rather than into distortion" = "16 bit に丸めるときに小さなノイズを足し、静かな部分がひずまずにノイズの中へ消えるようにします"
"Content" = "内容"
"Format" = "形式"
"Range" = "範囲"
"Sample rate" = "サンプルレート"
"Bit depth" = "ビット深度"
"Quality" = "音質"
"Mixdown" = "ミックスダウン"
"Stems (one file per generator)" = "ステム（Generator ごとに 1 ファイル）"
"Whole song" = "曲全体"
"Loop range" = "ループ範囲"
"Game loop (intro + loop)" = "ゲーム用ループ（イントロ + ループ）"
"Render the mixdown through the master's mastering chain, whether or not mastering mode is on" = "Mastering モードがオフでも、Master のマスタリングチェーンを通して書き出します"
"Mastering mode is off, so this will sound different from what you are hearing: the export goes through the mastering chain." = "Mastering モードがオフなので、今聴いている音とは違って聞こえます（書き出しはマスタリングチェーンを通ります）。"
"The Playlist is empty. Place your patterns on it (Song mode) to export them." = "Playlist が空です。Pattern を Playlist に並べると (Song モード) 書き出せます。"
"Cancelled" = "キャンセルしました"
"Close" = "閉じる"
"Nothing to render - the song is empty" = "書き出すものがありません。曲が空です"
"Loop from <n> s" = "ループ開始 <n> 秒"
"not written into a WAV" = "WAV には書き込まれません"
"not written into this file" = "このファイルには書き込まれません"
"Frame" = "画面サイズ"
"Landscape 16:9 (1280x720)" = "横長 16:9（1280x720）"
"Portrait 9:16, short video (720x1280)" = "縦長 9:16・ショート動画（720x1280）"
"Which way up the video is. Portrait is the frame of YouTube Shorts, TikTok and Reels; the Video window shows the same frame" = "動画の向きです。縦長は YouTube ショート、TikTok、リールの画面です。Video ウィンドウも同じ画面で表示します"
"Video frame" = "動画の向き"
"<n> of <total> stem" = "<total> 個中 <n> 個のステム"
"<n> of <total> stems" = "<total> 個中 <n> 個のステム"
"<n> stem" = "<n> 個のステム"
"<n> stems" = "<n> 個のステム"
"Export stems" = "ステムを書き出す"
"Export audio" = "オーディオを書き出す"
"There are no tracks to export" = "書き出すトラックがありません"
"Everything is silenced - nothing to export" = "すべてミュートされているため、書き出すものがありません"
"Could not create <folder>" = "<folder> を作成できませんでした"
"No audio format available to write with" = "書き出しに使えるオーディオ形式がありません"
"Nothing to render" = "書き出すものがありません"
"Some sung notes were still being synthesised" = "歌のノートの一部がまだ合成中でした"
"Could not build a render graph for <name>" = "<name> の書き出し準備ができませんでした"
"Left out: <tracks>" = "書き出さなかったもの: <tracks>"
"Rendering <name>  (<n> of <total>)..." = "<name> を書き出し中（<n> / <total>）..."
"Rendering <name>..." = "<name> を書き出し中..."
"Render failed: <error>" = "書き出しに失敗しました: <error>"
"Render produced no file for <name>" = "<name> のファイルが作られませんでした"
"Exported <n> stem to <folder>" = "<n> 個のステムを <folder> に書き出しました"
"Exported <n> stems to <folder>" = "<n> 個のステムを <folder> に書き出しました"
"held at the peak ceiling" = "ピークの上限で止めました"
"Exported <file>" = "<file> を書き出しました"
"Encoding <name>..." = "<name> をエンコード中..."
"Video" = "Video"

// VideoEncoderFfmpeg.cpp, VideoEncoderWindows.cpp
"Install ffmpeg to export video" = "動画の書き出しには ffmpeg のインストールが必要です"
"This ffmpeg has no H.264 or VP9 encoder" = "この ffmpeg には H.264 と VP9 のエンコーダーがありません"
"Video export needs the Windows Media Feature Pack" = "動画の書き出しには Windows の Media Feature Pack が必要です"
"This Windows has no H.264 or AAC encoder" = "この Windows には H.264 と AAC のエンコーダーがありません"

// ExportComponent.h
"Add a 1 second tail" = "最後に 1 秒の余韻を足す"
"Through the mastering chain" = "マスタリングチェーンを通す"
"Dither (TPDF) at 16 bit" = "16 bit でディザーをかける (TPDF)"

// SoundLibraryWindow.cpp
"Show in Finder" = "Finder で表示"
"Show in Explorer" = "エクスプローラーで表示"
"Show Folder" = "フォルダーを表示"
"Downloading means accepting the author's terms, shown below. Each pack is credited here and in its README-Carve.txt." = "ダウンロードすると、下に表示されている作者の利用規約に同意したことになります。各パックのクレジットは、ここと README-Carve.txt に記載されています。"
"Checking the library..." = "ライブラリを確認中..."
"Offline: <error>" = "オフライン: <error>"
"Not installed. Download <size>, <installed> installed." = "未インストール。ダウンロード <size>、インストール後 <installed>。"
"Downloading... <done> of <size>" = "ダウンロード中... <done> / <size>"
"Checking the download..." = "ダウンロードを確認中..."
"Installing... <n>%" = "インストール中... <n>%"
"Installed, version <version>." = "バージョン <version> をインストール済みです。"
"Version <installed> is installed. Version <version> is available." = "バージョン <installed> がインストールされています。バージョン <version> が利用できます。"
"Failed: <error>" = "失敗しました: <error>"
"Accept Terms & Download" = "規約に同意してダウンロード"
"Update to <version>" = "<version> にアップデート"
"Retry" = "再試行"
"Loading the author's full terms..." = "作者の利用規約の全文を読み込み中..."
"The full terms could not be loaded. They are at the author's site, and in README-Carve.txt once installed." = "利用規約の全文を読み込めませんでした。全文は作者のサイトと、インストール後の README-Carve.txt にあります。"
"Delete <name>?" = "<name> を削除しますか？"
"Songs that use it will be missing it until it is downloaded again." = "これを使っている曲では、もう一度ダウンロードするまでこのパックが見つからない状態になります。"
"Delete" = "削除"
"Could not delete" = "削除できませんでした"
"Part of the pack could not be deleted. Is a file in it open?" = "パックの一部を削除できませんでした。中のファイルが開いていませんか？"
"Sound Library" = "Sound Library"
)ja"
// MSVC refuses a single string literal over 16KB, so the table is split here;
// adjacent literals join into one string. scripts/check-translations.py reads
// every piece.
R"ja(
// SoundLibraryWindow.h
"Refresh" = "再読み込み"
"Use in New Generator" = "新規 Generator で使う"
"Re-download" = "再ダウンロード"

// ClipPropertiesPanel.cpp, ClipPropertiesPanel.h
"This clip" = "この Clip"
"Pattern" = "Pattern"
"Audio clip" = "Audio clip"
"Length" = "長さ"
"Transpose" = "移調"
"Start" = "開始位置"
"bars" = "小節"
"beats" = "拍"
"Match pattern" = "Pattern に合わせる"
"Reload" = "読み込み直す"
"Relocate..." = "場所を指定..."
"Read the file from disk again" = "ファイルをディスクから読み込み直します"
"Point this clip at another file" = "この Clip で使うファイルを指定し直します"
"No clip selected" = "Clip 未選択"
"<n> pictures selected" = "<n> 枚の画像を選択中"
"<n> clips selected" = "<n> 個の Clip を選択中"
"<n> audio clips selected" = "<n> 個の Audio clip を選択中"
"bars of <sig> here, <n> beats" = "小節（ここでは <sig>）、<n> 拍"
"bars of <sig>, <n> beats" = "小節（<sig>）、<n> 拍"
"plays <n>x through" = "<n> 回くり返す"
"cut short" = "途中で切れる"
"Pattern - affects all <n> placements" = "Pattern - <n> か所すべてに反映"
"Pattern length - affects <n> placements" = "Pattern の長さ - <n> か所に反映"
"Pattern length" = "Pattern の長さ"
"(no file)" = "（ファイルなし）"
"File not found" = "ファイルが見つかりません"
"of <n> s in file" = "ファイル全体は <n> 秒"
"seconds (unit)" = "秒"

// VisualClipPanel.h (the effect and play mode names are VisualLook's)
"Effect" = "効果"
"Loop" = "ループ"
"Speed" = "速さ"
"Amount" = "強さ"
"Opacity" = "不透明度"
"No picture" = "画像がありません"
"None" = "なし"
"Shake" = "揺れ"
"Zoom" = "ズーム"
"Flash" = "フラッシュ"
"Spin" = "回転"
"Strobe" = "ストロボ"
"Wobble" = "ゆらゆら"
"Once" = "1 回"
"Ping-pong" = "往復"

// OnScreenKeyboard.h
"Oct -" = "Oct -"
"Oct +" = "Oct +"
"Fold" = "しまう"
"An octave lower" = "1 オクターブ下げる"
"An octave higher" = "1 オクターブ上げる"
"Put the keyboard away" = "鍵盤をしまう"

// SingBar.h, NoteLanes.h
"The recording this note sings" = "このノートが歌う録音"
"squeezed" = "詰めて発音"
"The note before is short, so UTAU brings this sound in later and with less overlap than Timing and Overlap ask for (at most half the note before)" = "前のノートが短いため、UTAU はこの音を、先行発声とオーバーラップの指定より遅く、重なりも少なくして入れます（前のノートの半分まで）"
"Put the selected notes' timing back as the voicebank has it" = "選択したノートの先行発声・子音・オーバーラップを、ボイスバンクの設定に戻します"
"mixed" = "複数の値"
"select a note" = "ノートを選択"
"1 note" = "1 ノート"
"<n> notes" = "<n> ノート"
"Timing" = "先行発声"
"Consonant" = "子音"
"Overlap" = "オーバーラップ"
"as recorded" = "元のまま"
"<n> ms earlier" = "<n> ms 早く"
"<n> ms later" = "<n> ms 遅く"
"<n> ms more" = "<n> ms 多く"
"<n> ms less" = "<n> ms 少なく"
"Timing (Preutterance): how early the note's sound comes in ahead of its start. Double-click for the voicebank's own" = "先行発声：ノートの頭よりどれだけ早く音が入るか。ダブルクリックでボイスバンクの設定に戻ります"
"Consonant: how long the consonant lasts before the vowel, 0.5x to 2x. Double-click for as recorded" = "子音：母音の前の子音の長さ（0.5 倍〜2 倍）。ダブルクリックで元の長さに戻ります"
"Overlap: how far the sound fades in over the one before. Double-click for the voicebank's own" = "オーバーラップ：前の音にどれだけ重ねてフェードインするか。ダブルクリックでボイスバンクの設定に戻ります"
"Reset" = "戻す"

// TransportBar.cpp, TransportBar.h
"Open, save, export" = "開く、保存、書き出し"
"Song" = "Song"
"Song mode" = "Song モード"
"On: play the playlist. Off: loop the current patterns" = "オン：Playlist を再生します。オフ：今の Pattern をくり返します"
"Type a value" = "値を入力"
"BAR" = "小節"
"LOOP" = "ループ"
"for" = "長さ"
"Browser" = "Browser"
"Clip" = "Clip"
"Sample browser (cmd-B)" = "Sample Browser (Cmd+B)"
"Clip properties" = "Clip のプロパティ"
"On-screen keyboard" = "画面の鍵盤"
"Back a bar" = "1 小節戻る"
"Forward a bar" = "1 小節進む"
"Play / pause (Space)" = "再生 / 一時停止 (スペース)"
"Record MIDI into the playing pattern (Cmd+R)" = "再生中の Pattern に MIDI を録音 (Cmd+R)"
"Capture: make a pattern of what you just played, recording or not (Shift+Cmd+R)" = "キャプチャ：録音していなくても、今弾いたものから Pattern を作ります (Shift+Cmd+R)"
"Stop and return to the start" = "停止して先頭に戻る"
"Loop the range below, or the whole song" = "下の範囲、または曲全体をループ"
"Undo (cmd-Z)" = "取り消す (Cmd+Z)"
"Redo (shift-cmd-Z)" = "やり直す (Shift+Cmd+Z)"
"Master level" = "Master の音量"
"<name> (unsaved changes)" = "<name>（保存されていない変更あり）"

// SoundLibrary.cpp
"Not enough free space: it needs <size>." = "空き容量が足りません。<size> 必要です。"
"The library list gives no address for this pack." = "ライブラリの一覧に、このパックのダウンロード先がありません。"
"Could not reach the server. Check the internet connection." = "サーバーに接続できませんでした。インターネット接続を確認してください。"
"The server answered <status>." = "サーバーがエラー <status> を返しました。"
"Could not write to <folder>." = "<folder> に書き込めませんでした。"
"Could not write the download. Is the disk full?" = "ダウンロードしたファイルを書き込めませんでした。ディスクがいっぱいではありませんか？"
"The download stopped at <done> of <size>." = "ダウンロードが <size> 中 <done> で止まりました。"
"The download is the wrong size." = "ダウンロードしたファイルのサイズが違います。"
"The download did not match its checksum." = "ダウンロードしたファイルのチェックサムが一致しません。"
"Could not create <folder>." = "<folder> を作成できませんでした。"
"The download is not a readable archive." = "ダウンロードしたファイルは読み込めるアーカイブではありません。"
"Could not unpack: <error>" = "展開できませんでした: <error>"
"The archive does not contain <name>." = "アーカイブに <name> が入っていません。"
"Could not write pack.json." = "pack.json を書き込めませんでした。"
"Could not replace the installed copy. Is something using it?" = "インストール済みのものを置き換えられませんでした。何かが使用中ではありませんか？"
"Could not move the pack into place." = "パックを所定の場所に移せませんでした。"
"The library list could not be read." = "ライブラリの一覧を読み込めませんでした。"
"The library server answered <status>." = "ライブラリのサーバーがエラー <status> を返しました。"
"Could not reach the library server." = "ライブラリのサーバーに接続できませんでした。"
"Downloading needs libcurl, which is not installed. Install it and try again." = "ダウンロードには libcurl が必要ですが、インストールされていません。インストールしてからもう一度お試しください。"

// SoundLibraryWindow.cpp (more)
"<n> packs" = "<n> 個のパック"
"Voicebank" = "ボイスバンク"
"Installed" = "インストール済み"
"Update" = "更新あり"
"Failed" = "失敗"
"by <name>" = "作者: <name>"
"Credit" = "クレジット"
"Terms in short" = "利用規約の要約"
)ja",
R"ja(
// LegalNotices.h
"Sound Library Credits..." = "Sound Library のクレジット..."

// GeneratorController.cpp
"Synth & Keys" = "シンセ & キーボード"
"Drums" = "ドラム"
"Voice" = "ボーカル"
"Sampler (instrument group)" = "サンプラー"
"Audio track" = "Audio track"
"Reference track" = "Reference track"
"subtractive synth" = "減算式シンセ"
"acoustic piano" = "アコースティックピアノ"
"wavetable synth" = "ウェーブテーブルシンセ"
"resynthesized Jazz Bass" = "ジャズベースを再合成"
"electric bass, strings computed" = "エレキベース（弦を計算で再現）"
"analog-style kit" = "アナログ風キット"
"resynthesized kit" = "再合成したキット"
"64 pads" = "64 パッド"
"Visual" = "ビジュアル"
"pictures and flipbooks" = "画像と Flipbook"
"Video track" = "Video track"
"Video track: drag pictures from the browser or Finder onto its row. Select a picture clip to set how it looks." = "Video track：Browser や Finder から画像をこのトラックの行にドラッグして置きます。画像の Clip を選ぶと、見え方を設定できます。"
"gabber / hard kicks" = "ガバ / ハードキック"
"Japanese singer" = "日本語の歌い手"
"English singer" = "英語の歌い手"
"voicebank" = "ボイスバンク"
"one sample" = "サンプル 1 つ"
"chops a drum loop" = "ドラムループを切り刻む"
"Other" = "その他"
"Plugins" = "プラグイン"
"Nothing downloaded yet" = "まだ何もダウンロードしていません"
"Browse Sound Library..." = "Sound Library を見る..."
"Scan / manage plugins..." = "プラグインのスキャン / 管理..."
"Choose a sample" = "サンプルを選択"
"Choose an SF2 file" = "SF2 ファイルを選択"
"Choose a voicebank folder" = "ボイスバンクのフォルダーを選択"
"Choose Zip (Recommended)..." = "zip を選択 (おすすめ)..."
"Pick a singer below, or drop a voicebank's zip here" = "下から歌い手を選ぶか、ボイスバンクの zip をここにドロップ"
"Choose a voicebank zip" = "ボイスバンクの zip を選択"
"Unpacking <file>..." = "<file> を展開しています..."
"<file> is still being unpacked. Try again once it is done." = "<file> を展開しているところです。終わってからもう一度試してください。"
"<file> is not a zip this can read." = "<file> は読み込めない zip です。"
"<file> has no oto.ini in it, so it is not a UTAU voicebank." = "<file> には oto.ini がないため、UTAU のボイスバンクではありません。"
"Could not unpack <name>. Is there room on the disk?" = "<name> を展開できませんでした。空き容量は足りていますか？"
"Could not move the voicebank into place." = "ボイスバンクを所定の場所に移せませんでした。"
"Could not add the voicebank" = "ボイスバンクを追加できませんでした"
"Choose a drum loop" = "ドラムループを選択"
"Replace sample..." = "サンプルを差し替える..."
"Clear pad" = "パッドを空にする"
"New Flipbook..." = "新規 Flipbook..."
"Edit Flipbook..." = "Flipbook を編集..."
"New Flipbook" = "新規 Flipbook"
"Edit Flipbook" = "Flipbook を編集"
"Flipbook" = "Flipbook"
"Full screen" = "全画面"
"Export Song with Media..." = "素材ごと書き出す (zip)..."
"Export Song with Media" = "素材ごと書き出す"
"Exporting song with media..." = "素材ごと書き出しています..."
"Exported to <file>" = "<file> に書き出しました"
"Exported to <file>, without these files, which could not be found:" = "<file> に書き出しました。次のファイルは見つからなかったため含まれていません："
"Could not write" = "書き込めませんでした:"
"Could not read" = "読み込めませんでした:"
"Pen" = "ペン"
"Eraser" = "消しゴム"
"Fill" = "塗りつぶし"
"Rectangle Select" = "矩形選択"
"Lasso Select" = "投げ縄選択"
"Done" = "完了"
"Play (space)" = "再生 (スペース)"
"Onion skin: the frame before, faintly" = "オニオンスキン：前のフレームを薄く表示"
"Brush size ([ and ])" = "ブラシの太さ ([ と ])"
"Solid" = "ベタ"
"Tone 10%" = "網 10%"
"Tone 25%" = "網 25%"
"Tone 50%" = "網 50%"
"Tone 75%" = "網 75%"
"Layers" = "レイヤー"
"Layer" = "レイヤー"
"Paper" = "紙"
"Duplicate Layer" = "レイヤーを複製"
"Delete Layer" = "レイヤーを削除"
"Original Colour" = "最初の色に戻す"
"Where There Is No Paper" = "紙のないところの表示"
"Checkerboard" = "市松模様"
"Black" = "黒"
"White" = "白"
"Grey 10%" = "グレー 10%"
"Grey 50%" = "グレー 50%"
"Panel on the Left" = "パネルを左に"
"Panel on the Right" = "パネルを右に"
"Copy Frame" = "フレームをコピー"
"Paste Frame" = "フレームを貼り付け"
"Duplicate Frame" = "フレームを複製"
"Insert Empty Frame Before" = "前に空のフレームを挿入"
"Delete Frame" = "フレームを削除"
"Not saved" = "未保存"
"The flipbook could not be saved" = "Flipbook を保存できませんでした"
"Close it anyway and lose what was drawn since the last save?" = "このまま閉じると、最後に保存してから描いた分が失われます。閉じますか？"
"Close Without Saving" = "保存せずに閉じる"
"Keep Open" = "開いたままにする"
"Part of it is damaged, so it was not opened and nothing in it was changed." = "ファイルの一部が壊れているため開きませんでした。ファイルは変更していません。"
"Rename..." = "名前を変更..."
"Copy to generator" = "Generator にコピー"
"Export as MIDI..." = "MIDI として書き出す..."
"Import MIDI..." = "MIDI を読み込む..."
"Import MIDI (replaces <name>)..." = "MIDI を読み込む（<name> を置き換え）..."
"Duplicate" = "複製"
"Move" = "移動"
"Copy" = "コピー"
"Cut" = "カット"
"Paste" = "貼り付け"
"Deselect" = "選択を解除"
"Copied. The paste button pastes at the playhead" = "コピーしました。貼り付けボタンで再生位置に貼り付けます"
"Paste at the playhead" = "再生位置に貼り付け"
"No copied notes" = "コピーしたノートがありません"
"Replace Instrument" = "楽器を差し替える"
"To New Slicer" = "新規スライサーへ"
"To File" = "ファイルへ"
"Nothing to bounce" = "バウンスするものがありません"
"Rename generator" = "Generator の名前を変更"
"Rename pattern" = "Pattern の名前を変更"
"Name" = "名前"
"Rename" = "名前を変更"
"Export failed" = "書き出せませんでした"
"Exported" = "書き出しました"
"Saved to <file>" = "<file> に保存しました。"
"Export pattern as MIDI" = "Pattern を MIDI として書き出す"
"Import MIDI into pattern" = "Pattern に MIDI を読み込む"
"Import failed" = "読み込めませんでした"
"Could not read <file> as a MIDI file." = "<file> を MIDI ファイルとして読み込めませんでした。"
"Import UST..." = "UST を読み込む..."
"Import UST (replaces <name>)..." = "UST を読み込む（<name> を置き換え）..."
"Import UST into pattern" = "Pattern に UST を読み込む"
"Could not read <file> as a UTAU sequence." = "<file> を UTAU のシーケンス（UST）として読み込めませんでした。"
"The UST is at <ust> BPM and the song at <song> BPM: the notes keep their beats." = "UST のテンポは <ust> BPM、曲は <song> BPM です。ノートは拍の位置のまま読み込みました。"
"Flags on <n> notes were not read." = "<n> 個のノートのフラグは読み込んでいません。"
"The old-style (Mode1) pitch on <n> notes was not read." = "<n> 個のノートの旧形式（Mode1）のピッチは読み込んでいません。"
"No voicebank is loaded, so the UST's preutterance and overlap were not read." = "ボイスバンクが読み込まれていないため、UST の先行発声とオーバーラップは読み込んでいません。"
"Imported" = "読み込みました"

// PresetManager.cpp
"Presets" = "プリセット"
"No presets saved yet" = "保存したプリセットはまだありません"
"Factory Presets" = "付属のプリセット"
"Plugin Presets" = "プラグインのプリセット"
"Save Preset As..." = "プリセットを別名で保存..."
"Overwrite \"<name>\"" = "「<name>」を上書き"
"Delete \"<name>\"" = "「<name>」を削除"
"Show Presets Folder" = "プリセットのフォルダーを表示"
"Save Preset" = "プリセットを保存"
"Preset name:" = "プリセット名:"
"Delete Preset" = "プリセットを削除"
"Delete the preset \"<name>\"?" = "プリセット「<name>」を削除しますか？"

// EffectSlotList.cpp
"Insert Effect" = "エフェクトを挿入"
"Open Editor" = "エディターを開く"
"Bypass" = "バイパス"
"Move Up" = "上へ移動"
"Move Down" = "下へ移動"
"Remove" = "削除"

// MixerComponent.cpp
"Click to type a level in dB" = "クリックして音量を dB で入力"
"No group (straight to the master)" = "Group なし（Master に直接）"
"New Group..." = "新規 Group..."

// SampleBrowser.cpp
"Add a folder of samples" = "サンプルのフォルダーを追加"
"Remove from favorites" = "お気に入りから外す"
"Reveal in Finder" = "Finder で表示"
"Add to favorites" = "お気に入りに追加"
"Load into selected generator" = "選択中の Generator に読み込む"
"Factory Content" = "付属の素材"
"On My iPad" = "この iPad 内"

// PlaylistComponent.cpp
"Clone" = "複製"
"Set Pattern Length to This Clip" = "Pattern の長さをこの Clip に合わせる"
"Fit Clip to Pattern Length" = "Clip を Pattern の長さに合わせる"
"Bounce Clip" = "Clip をバウンス"
"Split" = "分割"
"Import MIDI as Song..." = "MIDI を曲として読み込む..."
"Import MIDI as Song" = "MIDI を曲として読み込む"
"<file> has no notes in it." = "<file> にはノートがありません。"
"Still importing the last MIDI file" = "前の MIDI ファイルをまだ読み込んでいます"
"Check for Updates..." = "アップデートを確認..."
"Check for Updates" = "アップデートの確認"
"Check for updates automatically?" = "アップデートを自動で確認しますか？"
"Carve DAW can check once a day whether a newer version is out. It reads a small file from hashrock.github.io; nothing about you or this computer is sent. You can change this in Settings." = "Carve DAW は、新しいバージョンが出ていないかを 1 日 1 回確認できます。hashrock.github.io から小さなファイルを読み込むだけで、あなたやこのコンピューターについての情報は送りません。あとから設定で変えられます。"
"Check Automatically" = "自動で確認する"
"Don't Check" = "確認しない"
"Carve DAW <version> is available" = "Carve DAW <version> が出ています"
"Details..." = "詳しく..."
"This version cannot read the update information. See the website for the latest version." = "このバージョンではアップデートの情報を読み取れません。最新版は Web サイトで確認してください。"
"Carve DAW <version> is the latest version." = "Carve DAW <version> は最新のバージョンです。"
"You have <running>. The download page says what is new; replace this copy of the app with the new one, and your songs and settings stay as they are." = "今のバージョンは <running> です。新しくなった点はダウンロードページにあります。このアプリを新しいものに置き換えても、曲と設定はそのまま残ります。"
"Download" = "ダウンロード"
"Skip This Version" = "このバージョンをスキップ"
"Later" = "あとで"
"Updates" = "アップデート"
"Check for updates automatically" = "アップデートを自動で確認する"
"Once a day, from hashrock.github.io. Nothing about you is sent." = "1 日 1 回 hashrock.github.io を確認します。あなたの情報は送りません。"
"Importing <file>..." = "<file> を読み込んでいます..."
"Imported <file>" = "<file> を読み込みました"
"Opening <file>..." = "<file> を開いています..."
"Opening the demo song..." = "デモ曲を開いています..."
"Opening the sample song..." = "サンプル曲を開いています..."
"Loading the voicebank <name>..." = "ボイスバンク <name> を読み込んでいます..."
"Synthesising notes <done> of <total>" = "歌声を合成中 <done> / <total> ノート"
"At Playhead" = "再生位置で"
"Every Bar" = "1 小節ごと"
"Every <n> Bars" = "<n> 小節ごと"
"Tempo change" = "テンポ変更"
"Tempo in BPM from bar <n>" = "<n> 小節目からのテンポ (BPM)"
"Edit tempo..." = "テンポを編集..."
"Change signature..." = "拍子を変更..."
"Add tempo change at bar <n>..." = "<n> 小節目にテンポ変更を追加..."
"Add time signature at bar <n>" = "<n> 小節目に拍子を追加"
"TEMPO / SIG" = "TEMPO / SIG"
"Generator" = "Generator"
"Paint (B): drag to lay the selected pattern into empty bars" = "ペイント (B)：ドラッグで、選択中の Pattern を空いている小節に並べる"
"Select (E): click and drag clips, or rubber-band empty space" = "選択 (E)：Clip をクリックしてドラッグ、または空いた所をドラッグで囲んで選ぶ"
"Add a Generator: a row for an instrument (or for audio, or video)" = "Generator を追加：楽器（またはオーディオ・映像）の行"
"click to add a point" = "クリックでポイントを追加"

// PianoRollVelocityLane.cpp
"Lane" = "レーン"

)ja"
R"ja(
// PianoRollWindow.h, PianoRollWindow.cpp: the toolbar and the quantise panel
"to the <grid> grid" = "<grid> の Grid に合わせる"
"Apply" = "適用"
"Grid" = "Grid"
"Quantise" = "Quantise"
"Strength" = "Strength"
"Swing" = "Swing"
"Snap to the grid (hold Alt to ignore it)" = "Snap：Grid に合わせる（Alt を押している間は無視）"
"Draw (D): click empty grid to add a note" = "描画 (D)：Grid の空いた所をクリックしてノートを追加"
"Select (E): rubber-band notes, then move or delete them" = "選択 (E)：ドラッグで囲んでノートを選び、移動や削除をする"
"Pitch (P): draw the line the singer sings over the notes; right-drag puts it back to the singer's own" = "ピッチ (P)：歌い手が歌う音の高さの線をノートの上に描く。右ドラッグで歌い手本来の線に戻す"
"Zoom out (- key, or cmd-scroll)" = "縮小 (- キー、または Cmd+スクロール)"
"Zoom in (= key, or cmd-scroll)" = "拡大 (= キー、または Cmd+スクロール)"
"Shorter rows" = "行を低く"
"Taller rows" = "行を高く"
"Quantise (Q): pull the selected notes' starts onto the grid, or the whole pattern's when nothing is selected, with swing" = "Quantise (Q)：選択したノートの頭を Grid に合わせる。選択がなければ Pattern 全体（Swing も反映）"
", bars vary" = "、小節数は置く場所で変わる"

// PianoRollWindow.cpp: the lyrics strip and panel
"LYRICS" = "歌詞"
"Click to type the lyrics..." = "クリックして歌詞を入力..."
"Lyrics (Cmd+L): type or paste a line of lyrics over the notes -- the selected ones, or from the selected one on, or all of them" = "歌詞 (Cmd+L)：1 行の歌詞を入力または貼り付けて、ノートに割り当てる。対象は選択したノート、選択したノートから後ろ、またはすべてのノート"
"No notes yet" = "ノートがありません"
"1 note without lyrics" = "歌詞なし 1 ノート"
"<n> notes without lyrics" = "歌詞なし <n> ノート"
"Lyrics for <notes>" = "<notes>の歌詞"
"the <notes> selected" = "選択した <notes>"
"<notes> from the selected one" = "選択したノートから <notes>"
"all <notes>" = "全 <notes>"
"A note a syllable, in Hangul as it is written: sound changes between syllables are sung. - holds the syllable before it; [ ] puts anything on one note." = "ハングル 1 文字で 1 ノート。つづりのまま書けば、前後の文字との音の変化もそのとおりに歌う。- は前の音を伸ばす。[ ] で囲むと 1 ノート。"
"A note a syllable: a word, then + for each syllable after its first. Hyphens count them by hand (twin-kle); [ ] puts anything on one note." = "1 音節で 1 ノート。単語のあと、2 音節目から 1 つごとに + を付ける。ハイフンでも区切れる (twin-kle)。[ ] で囲むと 1 ノート。"
"A note a mora; <tsu>, <nn> and <bar> stay on the note before unless a space parts them. [ ] puts anything on one note." = "1 モーラで 1 ノート。<tsu>・<nn>・<bar> はスペースで区切らない限り前のノートに付く。[ ] で囲むと 1 ノート。"
"A note a mora, <tsu>, <nn> and <bar> each their own. Spaces part but are not notes; [ ] puts anything on one note." = "1 モーラで 1 ノート。<tsu>・<nn>・<bar> もそれぞれ 1 ノート。スペースは区切るだけ。[ ] で囲むと 1 ノート。"
"Write the lyrics to the notes (Cmd+Return)" = "歌詞をノートに書き込む (Cmd+Return)"
"<lyrics> for <notes>" = "<notes>に<lyrics>"
"1 lyric" = "歌詞 1 個"
"<n> lyrics" = "歌詞 <n> 個"
": <n> left over" = "、<n> 個余り"
": 1 note keeps its own" = "、1 ノートは元のまま"
": <n> notes keep their own" = "、<n> ノートは元のまま"

// PianoRollWindow.cpp: the play mode strip (a sliced break's notes)
"Play" = "Play"
"Roll" = "Roll"
"Tune" = "Tune"
"Ramp" = "Ramp"
"Off" = "Off"
"next note" = "次のノート"
"Forward: the slice as recorded" = "Forward：スライスを録音されたとおりに鳴らす"
"Reverse: the slice backwards, from the next cut to its own" = "Reverse：スライスを逆向きに鳴らす（次のカットから自分のカットまで）"
"Tape Stop: slowing to a halt over the note, like a tape machine losing power" = "Tape Stop：電源が切れたテープのように、ノートの終わりにかけて遅くなって止まる"
"Fade In: rising from silence to full over the note" = "Fade In：ノートの始まりから終わりにかけて、無音からだんだん大きくなる"
"Fade Out: falling from full to silence over the note" = "Fade Out：ノートの始まりから終わりにかけて、だんだん小さくなって消える"
"Buzz: the slice's head restarted so fast it sounds as a note" = "Buzz：スライスの頭をとても速く繰り返して、音程のある音として鳴らす"
"The note the buzz sounds, the same at any tempo" = "Buzz の音の高さ（テンポによらず同じ）"
"Start as a sixteenth-note roll and speed up into the note over its length" = "16 分音符の連打で始まり、ノートの終わりにかけて速くなって音程のある音になる"
"Restart the slice at this rate for as long as the note lasts" = "ノートが続くあいだ、この間隔でスライスを頭から鳴らし直す"
"Every restart as loud" = "すべて同じ音量"
"Crescendo: rising out of near silence" = "Crescendo：ほぼ無音からだんだん大きくなる"
"Decrescendo: dying away" = "Decrescendo：だんだん小さくなって消える"
"Each restart this many semitones higher (or lower) than the one before, so the roll climbs as it goes. Double-click for none" = "鳴らし直すたびに、前の音よりこの半音数だけ上げる（マイナスなら下げる）。ダブルクリックで 0 に戻ります"
"This note's slice higher or lower, in semitones -- faster or slower, as a sampler would. Double-click for none" = "このノートのスライスの高さを半音単位で上げ下げする。サンプラーと同じく、速さも一緒に変わる。ダブルクリックで 0 に戻ります"
"Back to a plain note: forward, no roll, no tune" = "ふつうのノートに戻す（Forward、Roll なし、Tune なし）"

// PianoRollWindow.cpp: the technique strip (the electric bass's notes).
// The names are model::Note::getTechniqueName's.
"Into the note" = "Into the note"
"Auto" = "Auto"
"Pluck" = "Pluck"
"Hammer" = "Hammer"
"Slide" = "Slide"
"Auto: plucked, unless it starts over a held note -- then as the bass's Left Hand setting says" = "Auto：ふつうは弾き直す。前のノートが鳴っている間に始まるときは、ベースの Left Hand の設定に従う"
"Pluck: plucked afresh, even over a held note" = "Pluck：前のノートが鳴っていても弾き直す"
"Hammer: from the note before without plucking -- a hammer-on going up, a pull-off going down" = "Hammer：弾き直さずに前のノートからつなぐ。上がるときはハンマリング・オン、下がるときはプリング・オフ"
"Slide: slid to from the note before, through the frets in between, landing on this note's beat" = "Slide：前のノートから間のフレットを滑らせて、このノートの拍に着く"
"<length> slide" = "Slide <length>"
"How long before this note's beat the slide leaves the note before" = "Slide で前のノートを離れるのが、このノートの拍のどれだけ前か"
"Out" = "Out"
"Stay" = "Stay"
"Slide down <length>" = "下へ Slide <length>"
"Slide up <length>" = "上へ Slide <length>"
"Slide off the end of the note into nothing, over its last this-much. How far is the bass's Out Frets" = "ノートの最後のこの長さで弦を滑らせて、音を消す。どこまで滑るかはベースの Out Frets で決まる"

// NoteLanes.h: the lane under the roll -- its menu, the short name in its
// gutter (English, as wide as the English build shows it; two Japanese
// characters would be the most beside the menu mark), and the value it reads
// out while a drag sets one
"Velocity" = "Velocity"
"Retrigger" = "Retrigger"
"Roll Step" = "Roll Step"
"Buzz Pitch" = "Buzz Pitch"
"Slide Out" = "Slide Out"
"Pitch Bend" = "Pitch Bend"
"Mod Wheel" = "Mod Wheel"
"Vibrato" = "Vibrato"
"Portamento" = "Portamento"
"Consonant Length" = "子音の長さ"
"Preutterance" = "先行発声"
"Dynamics" = "Dynamics"
"Vel" = "Vel"
"Step" = "Step"
"Buzz" = "Buzz"
"Slide (lane gutter)" = "Slide"
"Bend" = "Bend"
"Mod" = "Mod"
"Vib" = "Vib"
"Port" = "Port"
"Cons" = "Cons"
"Pre" = "Pre"
"Ovl" = "Ovl"
"Dyn" = "Dyn"
"none" = "なし"
"off" = "Off"
"<n>/hit" = "<n>/回"
"down <length>" = "下へ <length>"
"up <length>" = "上へ <length>"
"voice" = "元のまま"
"as set" = "元のまま"

// PhonemeBand.cpp
"Phon" = "Phon"

)ja"
R"ja(
// WavetableEditor.h / WavetablePlugin.cpp
"Import from audio file..." = "オーディオファイルから読み込む..."
"Import a wavetable" = "ウェーブテーブルを読み込む"
"Could not read the file as audio." = "ファイルをオーディオとして読めませんでした。"
"The file is too short to be a wavetable." = "ウェーブテーブルにするには短すぎるファイルです。"
"No single cycles found in the file." = "ファイルから 1 周期の波形が見つかりませんでした。"

// UtauEditor.h
"Recent" = "最近使ったもの"
"Get More Singers..." = "歌い手をさらに入手..."

// GabberKickEditor.h
"Saved to <place>" = "<place> に保存しました。"
"Export kick" = "キックを書き出す"

// UtauEditor.cpp: the status line
"<n> note could not be sung: <error>" = "<n> 個のノートを歌えませんでした: <error>"
"<n> notes could not be sung: <error>" = "<n> 個のノートを歌えませんでした: <error>"
"<n> note has no recording for its lyric and stays silent (struck through in the Piano Roll)" = "<n> 個のノートは歌詞の録音がないため鳴りません（Piano Roll で取り消し線つき）"
"<n> notes have no recording for their lyrics and stay silent (struck through in the Piano Roll)" = "<n> 個のノートは歌詞の録音がないため鳴りません（Piano Roll で取り消し線つき）"

// DuckerGraph.h, and the Ducker's trigger picker (MixerComponent.cpp)
"Drag the bottom of the dip for depth and attack, the end for the release, the middle for the curve" = "くぼみの底をドラッグで深さとアタック、右端で戻るまでの長さ、中ほどで戻り方のカーブ"
"1 beat" = "1 拍"
"No Kick Designer chosen: the sound passes through" = "Kick Designer 未選択のため、音はそのまま通ります"
"Depth / attack" = "深さ / アタック"
"Release time" = "戻るまでの長さ"
"Release curve" = "戻り方のカーブ"
"Trigger: " = "トリガー: "
"Trigger: none (no ducking)" = "トリガー: なし（そのまま通す）"

// BreakEditor.h
"Remove cut <n>" = "カットポイント <n> を削除"
"New Drum Kit" = "新規ドラムキット"
"Send Slice <n> to" = "スライス <n> を送る先"
"Send All Slices to" = "すべてのスライスを送る先"
// ShortcutHelpBar: the bottom bar's gestures and what they do. Translated in
// ShortcutHelpBar::setEntries, after the touch rewording, so the tap and long
// press forms are here as well. Key caps (Cmd+D, Space, Shift) stay English.
"click" = "クリック"
"double click" = "ダブルクリック"
"drag" = "ドラッグ"
"right click" = "右クリック"
"right-click" = "右クリック"
"right-drag" = "右ドラッグ"
"Cmd+click" = "Cmd+クリック"
"Cmd+scroll" = "Cmd+スクロール"
"click clip" = "Clip をクリック"
"drag clip" = "Clip をドラッグ"
"Cmd+drag clip" = "Clip を Cmd+ドラッグ"
"drag clip edge" = "Clip の端をドラッグ"
"Cmd+drag clip edge" = "Clip の端を Cmd+ドラッグ"
"drop audio" = "オーディオをドロップ"
"right-click label" = "名前を右クリック"
"click note" = "ノートをクリック"
"drag note" = "ノートをドラッグ"
"Cmd+drag note" = "ノートを Cmd+ドラッグ"
"right-drag lane" = "レーンを右ドラッグ"
"dbl-click name" = "名前をダブルクリック"
"dot" = "ドット"
"tap" = "タップ"
"double tap" = "ダブルタップ"
"long press" = "長押し"
"tap clip" = "Clip をタップ"
"tap note" = "ノートをタップ"
"long press label" = "名前を長押し"
"double tap name" = "名前をダブルタップ"
"edit pattern" = "Pattern を編集"
"move tempo / time sig" = "テンポ / 拍子を動かす"
"edit, or add a tempo change" = "編集、またはテンポ変更を追加"
"add or remove" = "追加 / 削除"
"add automation point" = "オートメーションのポイントを追加"
"delete point" = "ポイントを削除"
"add point on the line" = "線の上にポイントを追加"
"add to selection" = "選択に追加"
"add / remove" = "選択に追加 / 解除"
"duplicate" = "複製"
"paint pattern" = "Pattern を塗る"
"extend selection" = "選択を広げる"
"select tool" = "選択ツール"
"paint tool" = "ペイントツール"
"draw tool" = "描画ツール"
"pattern length" = "Pattern の長さ"
"clip length" = "Clip の長さ"
"delete selected" = "選択したものを削除"
"paste at pointer" = "ポインターの位置に貼り付け"
"copy / cut" = "コピー / カット"
"copy / cut to any Pattern" = "コピー / カット（どの Pattern にも貼れる）"
"place on a track" = "トラックに置く"
"rename / delete" = "名前を変更 / 削除"
"erase" = "消す"
"zoom" = "ズーム"
"a playlist clip to edit its pattern" = "Playlist の Clip で Pattern を編集"
"add note" = "ノートを追加"
"ignore snap" = "Snap を無視"
"ignoring snap" = "Snap を無視中"
"quantise pattern" = "Pattern を Quantise"
"quantise selection" = "選択したノートを Quantise"
"arrow keys" = "矢印キー"
"transpose / nudge" = "移調 / 少しずらす"
"move a bar" = "1 小節ずらす"
"draw the sung pitch" = "歌うピッチを描く"
"back to the singer's own" = "歌い手本来に戻す"
"draw / select tool" = "描画 / 選択ツール"
"add effect" = "エフェクトを追加"
"open generator" = "Generator を開く"
"open FX editor" = "エフェクトのエディターを開く"
"reorder FX" = "エフェクトの順番を変える"
"reorder tracks" = "トラックの順番を変える"
"drag label" = "名前をドラッグ"
"bypass" = "バイパス"
"FX menu" = "エフェクトのメニュー"
"mastering mode (shift-cmd-M)" = "Mastering モード (Shift+Cmd+M)"
"preview" = "試聴"
"to pad / sampler / playlist" = "パッド / サンプラー / Playlist へ"
"open folder / load sample" = "フォルダーを開く / サンプルを読み込む"
"up a folder" = "1 つ上のフォルダーへ"
"favorite, reveal" = "お気に入り、Finder で表示"
"hide browser" = "Browser を隠す"
"play/stop" = "再生 / 停止"
"export" = "書き出す"
"browser" = "Browser"

// SettingsWindow.h / SettingsComponent.cpp / LanguageSettings.h
// "Language" keeps the English beside it: someone who cannot read the
// language on screen still finds where to change it.
"Settings" = "設定"
"Language" = "言語 / Language"
"Same as System" = "システムに合わせる"
"Restart Now" = "今すぐ再起動"
"Restart Carve DAW to switch the language." = "Carve DAW を再起動すると表示言語が切り替わります。"
"Close and reopen Carve DAW to switch the language." = "Carve DAW を終了して開き直すと表示言語が切り替わります。"
"Audio output" = "オーディオ出力"
"MIDI input" = "MIDI 入力"
"What a keyboard plays goes to the selected generator, and to the record button." = "鍵盤で弾いた音は、選択中の Generator と録音ボタンに送られます。"
"No MIDI inputs found" = "MIDI 入力が見つかりません"

// GeneratorWindowSettings.h / GeneratorSplit.h
"Generator window" = "Generator ウィンドウ"
"Show the instrument and the Piano Roll together" = "楽器と Piano Roll を並べて表示"
"The instrument above, the Piano Roll below. Drag the line between them to resize." = "上に楽器、下に Piano Roll。間の線をドラッグすると高さを変えられます。"
"One at a time, behind the Inst and Piano Roll tabs." = "Inst と Piano Roll のタブで片方ずつ表示します。"
"Drag to resize. Double-click to fit the instrument." = "ドラッグで高さを変更、ダブルクリックで楽器の大きさに戻す"
"Drag down to show the instrument." = "下にドラッグすると楽器を表示"
"Show the instrument" = "楽器を表示"
"Hide the instrument" = "楽器を隠す"
)ja"
R"ja(
// AcousticDrumsEditor.cpp
"Put this drum's knobs back as recorded" = "このドラムのつまみを録音のままに戻す"
"Play this drum" = "このドラムを鳴らす"
"Click a drum to hear it and edit it. The number is its MIDI note; the bar under it, its level. A dot marks a drum that has been changed." = "ドラムをクリックすると鳴らして編集できます。数字は MIDI ノート番号、その下のバーは音量です。点の付いたドラムは変更済みです。"
"Drag a layer's dot up or down for its level, the tail's sideways for the decay. Double-click a dot to put it back." = "レイヤーの点を上下にドラッグで音量、余韻の端を左右にドラッグで減衰の長さ。点をダブルクリックで元に戻します。"
"Note <notes>" = "ノート <notes>"
"Drag across to tune the drum, up to make it brighter. Double-click the dot to put it back." = "左右にドラッグでドラムのチューニング、上で明るい音に。点をダブルクリックで元に戻します。"
"brighter" = "明るく"
"darker" = "暗く"
"lower" = "低く"
"higher" = "高く"

// ActionBar.h
"Open in editor" = "エディターで開く"
"Eraser: drag over items to delete them" = "消しゴム：なぞった項目を削除"

// AnalyzerWindow.cpp, AnalyzerWindow.h. The meters' names (LUFS, LRA, PLR,
// True peak, Momentary, Short-term) stay English, as every meter shows them.
"What the readings are judged against" = "測定値を比べる目標"
"Start the integrated loudness, range and true peak over" = "Integrated ラウドネス、レンジ、トゥルーピークを測り直す"
"Start them over whenever playback starts" = "再生を始めるたびに測り直す"
"Reset on play" = "再生時にリセット"
"Hold" = "ホールド"
"Reference" = "Reference"
"How wide a band each point of the curve averages" = "カーブの各点が平均する帯域の幅"
"Flat" = "フラット"
"Tilt the curve up towards the top, so pink noise -- and a balanced mix, roughly -- draws flat" = "高域ほどカーブを持ち上げ、ピンクノイズ（とバランスのよいミックスもおおよそ）が平らに見えるようにする"
"Fast" = "速い"
"Slow" = "遅い"
"How quickly the curve follows: fast to see a hit, slow for the balance" = "カーブの追従の速さ：速いと一打ごとに、遅いと全体のバランスが見えます"
"Keep each band's highest level, falling slowly" = "帯域ごとの最大値を残し、ゆっくり下げる"

// MixCheckWindow.cpp, TransportBar.cpp (only in a build with carve-core)
"Mix Check..." = "ミックスチェック..."
"Mix Check" = "ミックスチェック"
"Analysing..." = "解析中..."
"Overlay" = "重ねる"
"Input" = "入力"
"Output" = "出力"
"Gain reduction" = "ゲインリダクション"
"Rendering the preview..." = "プレビューを描き出し中..."
"Waiting for the singers..." = "歌のノートの合成を待っています..."
"Hz" = "Hz"
"No preview: <error>" = "プレビューなし: <error>"
"Nothing plays into this effect" = "このエフェクトに入る音がありません"
"1/16 = <ms> ms" = "16分音符 = <ms> ms"
"Spectrogram" = "スペクトログラム"
"Graph" = "グラフ"
"Detail" = "詳細"
"Pin" = "固定"
"Pinned" = "固定した設定"
"Before the knob move" = "ツマミを動かす前"
"Hold these settings to compare the next moves with" = "いまの設定を固定して、次に動かしたあとと比べる"
"Output minus input (dB)" = "出力 − 入力 (dB)"
"wheel: zoom, drag: scroll, double-click: reset" = "ホイール: 拡大、ドラッグ: スクロール、ダブルクリック: 元に戻す"
"Could not analyse the song: <error>" = "曲を解析できませんでした: <error>"
"Analysed in <seconds> s (prepared in <prepare> s)" = "解析 <seconds> 秒（準備 <prepare> 秒）"
"Peaks" = "ピーク"
"silent" = "無音"
"Master" = "Master"
"clips: <n>" = "クリッピング: <n> 回"
"notes <notes>" = "ノート <notes>"
"<n> more" = "ほか <n> 件"
"Clipping" = "クリッピング"
"Nothing reaches full scale" = "フルスケールに達したところはありません"
"Low-band overlaps" = "低域の重なり"
"No two tracks share a low band" = "低域が重なっているトラックはありません"
"Sub (20-60 Hz)" = "超低域 (20-60 Hz)"
"Low (60-120 Hz)" = "低域 (60-120 Hz)"
"Low-mid (120-250 Hz)" = "中低域 (120-250 Hz)"
"Not in the analysis" = "解析に含まれないもの"
"Low end" = "低域"
"mono" = "モノラル"
"side <db> dB" = "サイド <db> dB"
"wide: side <db> dB" = "広すぎ: サイド <db> dB"
"Tonal balance" = "帯域バランス"
"Low end over time" = "低域の時系列"
"wheel: zoom, drag: scroll, click: playhead" = "ホイール: 拡大、ドラッグ: スクロール、クリック: 再生位置"
"Lay the reference's long-term spectrum over the mix's, at the level it is played at" = "Reference の長時間スペクトルを、再生している音量でミックスに重ねる"
"History" = "履歴"
"Spectrum" = "スペクトラム"
"Stereo" = "ステレオ"
"play to measure" = "再生すると測ります"
"on target" = "目標どおり"
"<n> LU louder than target" = "目標より <n> LU 大きい"
"<n> LU quieter than target" = "目標より <n> LU 小さい"
"last 60 s  -  short-term (orange), momentary (grey), target band (green)" = "直近 60 秒  -  Short-term（オレンジ）、Momentary（グレー）、目標の範囲（緑）"
"Correlation" = "相関"
"Balance" = "左右バランス"
"Peak" = "ピーク"

// BreakEditor.cpp, BreakEditor.h
"Load Loop..." = "ループを読み込む..."
"Detect" = "検出"
"Bars" = "小節"
"Slice" = "スライス"
"Play the whole loop faster or slower with the song's tempo, pitch and all. Off, each slice plays as recorded and only its start follows the beat." = "曲のテンポに合わせて、ループ全体を音程ごと速く・遅く再生します。オフにすると、各スライスは録音のまま鳴り、始まる位置だけが拍に合います。"
"Cut the loop into <n> equal slices" = "ループを <n> 等分にカット"
"Cut at the hits: wherever the loop gets suddenly louder" = "アタックでカット：ループが急に大きくなる所で切ります"
"How quiet a hit Detect still cuts at: left for only the big hits, right for every ghost note" = "Detect がどこまで小さな音で切るか：左は大きな音だけ、右はゴーストノートまで"
"Zoom out (cmd-scroll or pinch on the waveform)" = "縮小（波形の上で Cmd+スクロール、またはピンチ）"
"Zoom in (cmd-scroll or pinch on the waveform)" = "拡大（波形の上で Cmd+スクロール、またはピンチ）"
"Show the whole loop" = "ループ全体を表示"
"Click a slice to hear it.  Double-click to cut, drag a cut to move it (Alt: no snap), right-click to remove.  Cmd-scroll or pinch to zoom, scroll to move." = "スライスをクリックで試聴。ダブルクリックでカット、カットをドラッグで移動 (Alt: スナップなし)、右クリックで削除。Cmd+スクロールかピンチで拡大縮小、スクロールで移動。"
"Load a drum loop, or drop one here" = "ドラムループを読み込むか、ここにドロップ"
"No loop loaded" = "ループが読み込まれていません"

// DrumSynthEditor.cpp
"MIDI note <n>" = "MIDI ノート <n>"
"How this works, with the sound to try, in the interactive help (opens the browser)" = "しくみの説明と、音を試せるページを Web で開きます"

// UtauEditor.cpp: the "?" (its page has nothing to play)
"How UTAU singing works, in the interactive help (opens the browser)" = "UTAU の歌のしくみの説明を Web で開きます"

// Layout tables (kernels/plugin/EditorLayout.h): choice tooltips
"Which side of the cutoff gets through" = "カットオフ周波数のどちら側を通すか"
"Lock the time to a note length of the song's tempo, or Free to use the Time knob" = "ディレイの時間を曲のテンポの音符の長さに合わせる。Free なら Time のつまみで決める"

// EffectGraphs.cpp, EffectParameterWindow.h
"Drag across for Mono Below (to the far left for off), up and down for Width" = "左右にドラッグで Mono Below（左端でオフ）、上下で Width"
"stereo width by frequency" = "周波数ごとのステレオ幅"
"This effect has no editable parameters." = "このエフェクトには編集できるパラメーターがありません。"
)ja"
R"ja(
// ElectricBassEditor.cpp. Pluck / Hammer / Slide and the knobs are names.
"Every note plucked, overlapping or not" = "重なっていてもいなくても、すべてのノートを弾き直す"
"A note started over a held one hammers on (or pulls off, going down)" = "伸ばしているノートに重ねたノートはハンマリング（下がるときはプリング）"
"A note started over a held one is slid to" = "伸ばしているノートに重ねたノートへはスライド"
"A new note stops the one before, as on one string" = "1 本の弦のように、新しいノートで前のノートが止まる"
"A slide glides instead of stepping through the frets it crosses" = "スライドがフレットを刻まず、なめらかに移る"
"Play the note the drawings show" = "図に示しているノートを鳴らす"
"showing <note>" = "表示中: <note>"
"Drag the dot along the string to pluck somewhere else, the shaded edge to palm-mute. Double-click either to put it back." = "点を弦に沿ってドラッグで弾く位置を、影の端でパームミュートを変えます。ダブルクリックで元に戻します。"
"12th fret" = "12 フレット"
"harmonics 1-16" = "倍音 1〜16"
"Drag the handles up or down: Tone tilts the spectrum, Body lifts the lowest harmonics, Buzz the fret rattle. Grey is the note as recorded." = "ハンドルを上下にドラッグ：Tone でスペクトルの傾き、Body で低い倍音、Buzz でフレットのビビリ。グレーは録音のままの音です。"
"Drag the tail sideways to make the note ring longer or shorter. Grey is as recorded." = "余韻の端を左右にドラッグで、ノートの鳴る長さを変えます。グレーは録音のままです。"
"What a note started over a held one does. In the piano roll, notes can be marked one by one instead (Into the note, Out)" = "伸ばしているノートに重ねたノートの鳴り方。Piano Roll では、ノートごとに指定することもできます (Into the note, Out)"
"plucked again" = "弾き直す"
"hammered on" = "ハンマリング"
"slid to" = "スライド"
"held note" = "伸ばす音"
"next note, over it" = "重ねた次の音"
"level" = "音量"

// GabberKickEditor.cpp, GabberKickEditor.h. KICK / OUTPUT / DRIVE STAGES are
// section names and stay English.
"Play the kick (MIDI note 36; other notes repitch it)" = "キックを鳴らす（MIDI ノート 36。ほかのノートでは音程が変わります）"
"No drive stages: the kick goes straight to the output. + adds one." = "ドライブ段がないので、キックはそのまま出力に送られます。+ で追加します。"
"EQ -> Shaper, left to right. Drag a tab to reorder." = "EQ -> Shaper の順に左から。タブをドラッグで並べ替え。"
"Move this stage earlier in the chain" = "この段をチェーンの前へ移動"
"Move this stage later in the chain" = "この段をチェーンの後ろへ移動"
"Click to edit a stage, drag to change its place in the chain" = "クリックで段を編集、ドラッグでチェーン内の位置を変更"
"Normalize the kick's peak to -1 dBFS" = "キックのピークを -1 dBFS にノーマライズ"
"Export WAV" = "WAV を書き出す"

// GeneratorWindow.cpp, GeneratorWindow.h
"New pattern" = "新規 Pattern"
"Clone this pattern (cmd-D)" = "この Pattern を複製 (Cmd+D)"
"Rename, delete, copy, MIDI in/out" = "名前の変更、削除、コピー、MIDI の読み込み・書き出し"
"Percentage of the sample to play. 100% plays all of it (the whole slice, for one sent from the Break Slicer). Double-click to reset." = "サンプルを再生する割合。100% で全体を鳴らします（Break Slicer から送ったものはスライス全体）。ダブルクリックで元に戻します。"
"Load Sample..." = "サンプルを読み込む..."
"or drop an audio file here" = "またはオーディオファイルをここにドロップ"

// InstrumentFxPanels.h
"Compress the whole kit" = "キット全体にコンプレッサーをかける"
"off -- the kit as recorded" = "オフ：キットは録音のまま"
"Drag the knee along the diagonal for the threshold, the right-hand end up or down for the ratio" = "ニーを対角線に沿ってドラッグでスレッショルド、右端を上下でレシオ"
"The kit's level (grey) and the gain the compressor takes off it (orange). Drag the line for the threshold." = "キットの音量（グレー）と、コンプレッサーが下げる量（オレンジ）。線をドラッグでスレッショルド。"
"Play the bass through the amp" = "ベースをアンプに通して鳴らす"
"off -- straight from the DI" = "オフ：DI からそのまま"
"The curve the bass goes through. Drag the handle up for more drive." = "ベースが通るカーブ。ハンドルを上にドラッグで歪みを強く。"
"Bass and Treble up or down; Mid anywhere -- across for its frequency, up or down for its gain" = "Bass と Treble は上下に。Mid はどこへでも：左右で周波数、上下でゲイン"

// MixerComponent.cpp
"- group -" = "- Group -"
"Which group bus this track plays through" = "このトラックを通す Group バス"
"Hear this reference instead of the mix (backslash)" = "ミックスの代わりにこの Reference を聴く (バックスラッシュ)"
"Trim on the reference, on top of the loudness match" = "ラウドネスを合わせたうえでの、Reference の音量の微調整"
"Mastering mode (shift-cmd-M): hear the mastering chain. Off, it is bypassed -- no CPU, no latency -- but a mixdown export still goes through it" = "Mastering モード (Shift+Cmd+M)：マスタリングチェーンを通して聴きます。オフのときはバイパスされ（CPU も遅延も使いません）、ミックスダウンの書き出しだけがチェーンを通ります"
"Delete this return: the sends to it go too" = "このリターンを削除（ここへのセンドも消えます）"
"Ungroup: the tracks go back to the master" = "Group を解除：トラックは Master に戻ります"
"No generators" = "Generator がありません"

// PlaylistComponent.cpp
"<name> (missing)" = "<name>（見つかりません）"
"New audio track" = "新規 Audio track"
"New visual track" = "新規 Video track"
"Reference: solo it to hear it from its start" = "Reference：ソロにすると頭から聴けます"
"Audio track: plays in Song mode" = "Audio track：Song モードで再生されます"
"Pictures: show in Song mode" = "画像：Song モードで表示されます"
"No pattern" = "Pattern なし"

// RecentMediaList.h, SampleBrowser.cpp
"Nothing used yet" = "まだ使ったものはありません"
"Favorites" = "お気に入り"
"Preview files on click" = "クリックでファイルを試聴"
"Add a folder to the favourites" = "フォルダーをお気に入りに追加"
"Up a folder (Backspace)" = "1 つ上のフォルダーへ (Backspace)"
"Favourite this folder" = "このフォルダーをお気に入りにする"

// BassModelKernel.cpp (the Modelled Bass's layout table)
"Playing style" = "弾き方"
"What a note played over a held one does" = "押さえたままの音に重ねて弾いた音をどう鳴らすか"

// VocalModelKernel.cpp (the Modelled Voice's layout table)
"The vowels' shapes" = "母音の口の形"

// SlateEditor.cpp, SoundFontEditor.cpp, SoundFontEditor.h
"What LFO 1 moves" = "LFO 1 が動かすもの"
"Wave" = "波形"
"Filter type" = "フィルターの種類"
"Filter slope" = "フィルターの傾き"
"Voice mode" = "発音のしかた"
"LFO wave" = "LFO の波形"
"Load SF2..." = "SF2 を読み込む..."
"Filter presets" = "プリセットを絞り込む"
"Click a preset to hear it.  Drop an .sf2 anywhere here to load it." = "プリセットをクリックで試聴。.sf2 をここのどこかにドロップで読み込みます。"
"No SF2 loaded" = "SF2 が読み込まれていません"

// UtauEditor.cpp, VocalModelEditor.cpp
"A short phrase sung with the Expression knobs as they are set: the glides, the vibrato, Snap's steps." = "いまの Expression のつまみで歌う短いフレーズ：音程の移り、ビブラート、Snap の段。"
"Choose who sings: a voicebank from the sound library, one sung with lately, a zip, or a folder" = "歌い手を選ぶ：Sound Library のボイスバンク、最近使ったもの、zip、またはフォルダー"
"What a key on a MIDI keyboard (or a preview in the piano roll) sings: kana or romaji, a mora per key press, round and round" = "MIDI キーボードの鍵盤（や Piano Roll での試聴）で歌う言葉：かなかローマ字で、1 回押すごとに 1 拍ずつ、くり返し"
"Lyrics: double-click a note in the Piano Roll and type kana or romaji (Tab moves on). A note without one sings <lyric>." = "歌詞：Piano Roll でノートをダブルクリックし、かなかローマ字で入力します (Tab で次へ)。歌詞のないノートは「<lyric>」と歌います。"
)ja"
};

} // namespace carve::app::translations
