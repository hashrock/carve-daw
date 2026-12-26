# Android 版 (experimental)

`android/` は、リポジトリの `CMakeLists.txt` を APK に包む Gradle の外枠。C++ と Rust はほかの版と同じもので、
画面は iPhone / iPad と同じ指の操作の画面になる (幅 600 dp 未満は `PhoneLayout`)。配布はまだしていない。
できるのは、デバッグ用の署名の APK まで。

対象は Android 10 (API 29) 以上の arm64。

## ビルドに要るもの

| もの | 版 |
|---|---|
| JDK | 21 (`brew install openjdk@21`)。JDK 26 では Gradle 8.13 が動かない |
| Android SDK | `platforms;android-36`、`build-tools;36.0.0`、`platform-tools` |
| NDK / CMake | `ndk;28.2.13676358`、`cmake;3.31.6` |
| Rust | `rustup target add aarch64-linux-android` |
| エミュレータ | `emulator`、`system-images;android-36;google_apis_ps16k;arm64-v8a` (16 KB ページの像) |

Gradle は `gradlew` が 8.13 を取ってくる。外の依存は Android Gradle Plugin 8.13.2 だけ (Oboe は JUCE に入っている)。

## 作って動かす

```sh
export JAVA_HOME=/opt/homebrew/opt/openjdk@21 ANDROID_HOME=~/Library/Android/sdk
cd android && ./gradlew :app:assembleDebug
adb install -r app/build/outputs/apk/debug/app-debug.apk
adb shell am start -n com.hashrock.carve.dev/com.hashrock.carve.CarveActivity
```

- C++ はどの APK でも Release でビルドする (Debug では音が間に合わない)。
- デバッグ版の ID は `com.hashrock.carve.dev`。
- タブレットの画面は `adb shell wm size 2560x1600; adb shell wm density 320` で見られる (`reset` で戻す)。
- 日本語は `adb shell cmd locale set-app-locales com.hashrock.carve.dev --locales ja-JP`。

## ほかの版と違うところ

| こと | Android では |
|---|---|
| Java にしかないもの | `CarveSupport.java` の static メソッドを `src/base/AndroidBridge.h` から名前で呼ぶ。Shift_JIS (bionic の iconv にない)、NFC への合成、触覚、動きを減らす設定、キーボード |
| 付属の中身 | APK の中は `juce::File` で読めないので、初回と APK が変わったときに `Carve DAW/Shipped` へ取り出す (`androidapp::unpackShippedFiles`) |
| 曲と書き出しの置き場所 | アプリのデータの `Documents`。`CarveDocuments.java` (`DocumentsProvider`) が、ファイル選択と Files アプリに「Carve DAW」として見せる。**アプリを消すと曲も消える** |
| ファイルを選ぶ | 選んだものは `content://` で、パスがない。`FileChooser.h` が `Carve DAW/Imported` へ取り込んでから渡す。自分の `Documents` のファイルは取り込まず、そのまま開く |
| フォルダーを選ぶ | できない (`appfiles::canChooseFolders`)。ボイスバンクは zip で入れる。SFZ はライブラリーのものだけ |
| 戻るボタン | メニュー・質問 → 窓 → 詳細 → ピアノロール → ホーム画面。アプリは終わらせない |
| 裏に回ったとき | 再生を止め、オーディオデバイスを閉じる (`Application::suspended`) |
| 質問 | `juce::NativeMessageBox` を使わない。Android では、外を触って閉じたのと 1 番目のボタンが同じ値 (0) で返る |
| 日本語の文字の大きさ | 予備のフォントを元のフォントと同じ大きさで描くパッチを、Android でだけ JUCE に当てる (`patches/juce-android-fallback-font-size.patch`)。ないと和文が英数字より約 2 割小さく出る。このため JUCE のチェックアウトはほかの版と別になる |
| まだないもの | 録音、MP3 / M4A の読み込み、AAC / MP3 / 動画の書き出し、裏での再生、更新の知らせ |

取り込んだファイルは曲が参照するので、自動では消さない。

自動バックアップは曲だけ (書き出し・取り込み・ライブラリーは除く)。25 MB を超えると、Android はまるごとバックアップしない。

## 音が同じかを確かめる

エミュレータの書き出しと Mac の `carve-render` は、ブロックの長さを揃えれば 1 ビットも違わない (2026-12-26、Back Room、
44.1 kHz / 32 bit)。アプリの書き出しはオーディオデバイスのブロックの長さを使う (エミュレータでは 4800)。`carve-render` は 512
なので、そのまま比べると違って見える。
