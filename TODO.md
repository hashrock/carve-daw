# TODO

完了した項目は履歴にある (git log で追える)。ここには残作業と、
着手時に必要になる調査済みの事実だけを置く。

## 残作業

- [ ] モディファイアの編集 UI (エンジンとモデルは実装済み・.carve 直書きで動く。
      LFO の rate/depth/wave と ASSIGN を編集するパネルが無い)
- [ ] オートメーションのカーブベンド (PT.curve は保存・再生されるが
      レーン UI は直線描画のみ)
- [ ] オーディオ録音
      着手前に docs/DEVELOPMENT.md の「オーディオ入力を開かない理由」を読むこと
- [ ] Ducker: MIDI キーボードでその場で叩いたキック (クリップにないノート) では下がらない。
      トリガーはモデルのノートから作っている (DuckerPlugin.h)
- [ ] Flipbook のキャンバス: zoom < 1 では medium 補間にする
      (FlipbookEditor.cpp の `paintCanvas` は low 固定で、縮小すると網点が間引かれてモアレになる。
      網点の作り方は scripts/flipbook-tone-previews.py)
- [ ] 動画書き出し (Windows / Linux) の未確認事項。詳細は docs/video-export-xplat.md の 3 章
  - GitHub Actions の Windows ランナーで MF の H.264 / AAC エンコーダ MFT が使えるか
  - MF Sink Writer に RGB32 を渡したときの上下の向き (`MF_MT_DEFAULT_STRIDE`) と、
    色変換が BT.709 / limited range になるか (Mac 版との色差)
  - `MF_MPEG4SINK_MOOV_BEFORE_MDAT` (faststart 相当) の有効な Windows バージョン。
    いまは入れていないので Windows 版の MP4 は moov が末尾
  - Fedora `ffmpeg-free` のネイティブ `aac` エンコーダの有無
  - Windows 11 の新 Media Player の WebM (VP9 / Opus) 対応
- [ ] AAC / MP3 書き出し (Windows) の実機確認: CI はビルドだけ。MF の MP3 エンコーダが
      出力型 (`MF_MT_AUDIO_BLOCK_ALIGNMENT` = 1、16 bit PCM 入力) を受けるか、
      .m4a の先頭のエンコーダ遅延 (priming) が他のプレイヤーで詰められるか
- [ ] tests/NoteGestureProperties.cpp の性質「an odd division lands (2 * swing - 1)
      divisions late」が、乱数によってまれに失敗する (grid が 1/3 拍のとき)。
      浮動小数点の誤差か、量子化の境界かは未調査
