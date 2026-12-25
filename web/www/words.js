// What the page says, in the browser's language: Japanese or English. The
// app's own names (Playlist, Pattern) are the same in both.

const JA = {
  open: "開く",
  samples: "見本の曲…",
  play: "再生",
  stop: "停止",
  toStart: "先頭へ",
  welcome: ".carve をここに落とすか、「開く」か見本の曲から選んでください。ファイルはこのブラウザーの中だけで開きます。",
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
  samples: "Sample songs…",
  play: "Play",
  stop: "Stop",
  toStart: "To the start",
  welcome: "Drop a .carve here, or pick one with Open or from the sample songs. The file stays in this browser.",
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
