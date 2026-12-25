// What the page says, in the browser's language: Japanese or English. The
// app's own names (Playlist, Pattern) are the same in both.

const JA = {
  open: "開く",
  save: "保存",
  edit: "Piano Roll",
  samples: "見本の曲…",
  play: "再生 (Space)",
  stop: "停止 (Space)",
  bar: "小節",
  bars: (n) => `${n} 小節`,
  buttons: {
    start: "先頭へ (Home)", loop: "ループ範囲を繰り返す", undo: "取り消し (⌘Z)", redo: "やり直し (⇧⌘Z)", save: ".carve をダウンロード (⌘S)", delete: "選んだものを削除 (Delete)",
    pattern: "Pattern", "new-pattern": "新しい Pattern", clone: "この Pattern の複製", shorter: "1 小節短く", longer: "1 小節長く", grid: "グリッド",
  },
  welcome: ".carve をここに落とすか、「開く」か見本の曲から選んでください。ファイルはこのブラウザーの中だけで開きます。",
  loses: "今の曲には保存していない変更があります。別の曲を開くと失われます。開きますか?",
  notKept: (why) => `このブラウザーに曲を残せません。「保存」でファイルにしてください: ${why}`,
  cannotOpen: (name, why) => `${name} を開けません: ${why}`,
  noAudio: (why) => `音を出せません: ${why}`,
  silent: "鳴らないトラックがあります",
  effects: "使えないエフェクトを飛ばしています",
  problems: {
    plugin: "外部プラグイン (VST3 / AU) はブラウザーで動きません",
    files: "音のファイルが要る音源は、まだ鳴らせません",
    voicebank: "UTAU の音源は、まだ鳴らせません",
    english: "英語の歌は、まだ歌えません",
    modifiers: "LFO を割り当てたトラックは鳴らせません",
    sidechain: "鳴らないトラックをサイドチェーンで聞いています",
    importedTable: "取り込んだウェーブテーブルの代わりに、付属のもので鳴らしています",
  },
};

const EN = {
  open: "Open",
  save: "Save",
  edit: "Piano Roll",
  samples: "Sample songs…",
  play: "Play (Space)",
  stop: "Stop (Space)",
  bar: "Bar",
  bars: (n) => `${n} ${n === 1 ? "bar" : "bars"}`,
  buttons: {
    start: "To the start (Home)", loop: "Repeat the loop range", undo: "Undo (⌘Z)", redo: "Redo (⇧⌘Z)", save: "Download the .carve (⌘S)", delete: "Delete what is selected (Delete)",
    pattern: "Pattern", "new-pattern": "New pattern", clone: "Clone this pattern", shorter: "A bar shorter", longer: "A bar longer", grid: "Grid",
  },
  welcome: "Drop a .carve here, or pick one with Open or from the sample songs. The file stays in this browser.",
  loses: "This song has changes that are not saved. Opening another loses them. Open it?",
  notKept: (why) => `This browser cannot keep the song. Save it as a file: ${why}`,
  cannotOpen: (name, why) => `Could not open ${name}: ${why}`,
  noAudio: (why) => `No sound: ${why}`,
  silent: "Some tracks are silent",
  effects: "Some effects are left out",
  problems: {
    plugin: "Plugins (VST3 / AU) do not run in a browser",
    files: "Instruments that play sound files do not play here yet",
    voicebank: "UTAU voicebanks do not play here yet",
    english: "English lyrics are not sung here yet",
    modifiers: "A track moved by an LFO does not play here",
    sidechain: "Its sidechain listens to a silent track",
    importedTable: "Plays a factory wavetable in place of an imported one",
  },
};

export const words = navigator.language.startsWith("ja") ? JA : EN;
