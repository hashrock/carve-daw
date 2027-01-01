cmake_minimum_required(VERSION 3.24)

# The version people see: the About window, the update check, the release's
# tag and file names (v1.0.0-alpha.1, CarveDAW-1.0.0-alpha.1.dmg). Semver,
# with an optional pre-release after a dash. Where only numbers are allowed --
# CMake's project VERSION, CFBundleShortVersionString, the Windows version
# resource -- the numbers before the dash stand for it.
# scripts/package-linux.sh reads this line.
set(CARVE_VERSION "1.6.0")
string(REGEX MATCH "^[0-9]+\\.[0-9]+\\.[0-9]+" CARVE_VERSION_NUMBER "${CARVE_VERSION}")
if(NOT CARVE_VERSION_NUMBER)
    message(FATAL_ERROR "CARVE_VERSION \"${CARVE_VERSION}\" does not start with major.minor.patch")
endif()

project(CarveDAW VERSION ${CARVE_VERSION_NUMBER} LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# build/compile_commands.json, for clang-tidy (scripts/check-tidy.sh) and
# editors. The Makefile and Ninja generators write it; Xcode ignores it.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# The sources are UTF-8 (the Japanese table, the punctuation in TRANS()
# strings). MSVC otherwise reads them in the system code page -- CP932 on a
# Japanese Windows -- and the literals that reach juce::String::fromUTF8 are
# no longer UTF-8: the app corrupted its heap at startup loading the table.
add_compile_options("$<$<C_COMPILER_ID:MSVC>:/utf-8>" "$<$<CXX_COMPILER_ID:MSVC>:/utf-8>")

# A large translation unit (MainComponent.cpp, with every template it pulls
# in) passes the 2^16 sections a COFF object holds by default, and MSVC
# stops with C1128. /bigobj raises the limit; clang and GCC have none.
add_compile_options("$<$<CXX_COMPILER_ID:MSVC>:/bigobj>")

# The iPad build. scripts/appstore-ios.sh makes the store's .ipa; for the
# simulator, configure it with the Xcode generator:
#
#   cmake -B build-ios -G Xcode -DCMAKE_SYSTEM_NAME=iOS \
#         -DCMAKE_OSX_SYSROOT=iphonesimulator -DCMAKE_OSX_ARCHITECTURES=arm64
#   cmake --build build-ios --config Debug --target carve -- -sdk iphonesimulator
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(CARVE_IOS TRUE)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "16.0" CACHE STRING "Minimum iOS version")
elseif(APPLE)
    set(CARVE_IOS FALSE)
    # A plain variable, not a cache entry. project() has already made the
    # cache entry by this line (empty), so a set(... CACHE ...) here changed
    # nothing, and JUCE then filled it in with its own 10.13: the Intel half
    # of the app was being built for a macOS the app has never been run on,
    # while the website said 11. This shadows the cache for everything below.
    # 12.0 because Xcode 27 builds nothing for macOS below it.
    set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0")
else()
    set(CARVE_IOS FALSE)
endif()

# The Android build (experimental): android/ is a Gradle project that runs
# this file for the native half of the APK. JUCE's CMake says it does not
# support Android; what it lacks is the Java half, which is there too. See
# docs/android.md.
if(CMAKE_SYSTEM_NAME STREQUAL "Android")
    set(CARVE_ANDROID TRUE)
else()
    set(CARVE_ANDROID FALSE)
endif()

# Everything but the app -- the renderer, the tests, the playground, the lab
# -- is for a machine with a command line.
if(CARVE_IOS OR CARVE_ANDROID)
    set(CARVE_DESKTOP FALSE)
else()
    set(CARVE_DESKTOP TRUE)
endif()

# The default build is the AGPL binary described in LICENSE. The App Store
# binary is a different licence (JUCE 8 Starter):
# its About text says so, and it hosts no third-party plugins at all: the App
# Sandbox will not load other vendors' code into the process, so neither a
# VST3 nor an Audio Unit host would have anything it could load. (The VST3
# SDK's own licence is no longer the reason: the JUCE in this tree ships it
# under MIT -- format_types/VST3_SDK/LICENSE.txt.) See LICENSING.md.
#
# Do not define JUCE_DISPLAY_SPLASH_SCREEN or JUCE_USE_DARK_SPLASH_SCREEN.
# JUCE 8.0.6 ignores both and warns if they are defined. JUCE_REPORT_APP_USAGE
# is not a macro in this JUCE; there is no usage report left to switch off.
option(CARVE_APP_STORE
    "Mac App Store build: commercial JUCE notices, no plugin hosting"
    OFF)

# An iOS app reaches its users through the App Store and no other way, so
# there is no AGPL iPad binary to build: it is always the store's licences.
if(CARVE_IOS)
    set(CARVE_APP_STORE ON CACHE BOOL "" FORCE)
endif()

# LIVE(x) (src/base/LiveTweaks.h): UI constants a running build re-reads from
# its source when the file is saved. Local builds are Release too, so this is
# not tied to CMAKE_BUILD_TYPE: on by default, off where artefacts for users
# are made -- on CI (GitHub Actions sets CI), for the App Store and the iPad
# or Android (no source tree on the device), and scripts/release.sh turns it
# off. Off, LIVE(x) is just (x).
if(NOT CARVE_DESKTOP OR CARVE_APP_STORE OR DEFINED ENV{CI})
    set(_carve_live_default OFF)
else()
    set(_carve_live_default ON)
endif()
option(CARVE_LIVE_TWEAKS "LIVE(x) constants re-read from the source while the app runs" ${_carve_live_default})
if(NOT CARVE_DESKTOP OR CARVE_APP_STORE)
    set(CARVE_LIVE_TWEAKS OFF CACHE BOOL "" FORCE)
endif()
unset(_carve_live_default)
# The same on every target (and the same string in every checkout, so ccache
# still shares compiles between worktrees).
if(CARVE_LIVE_TWEAKS)
    add_compile_definitions(CARVE_LIVE_TWEAKS=1)
endif()

# No plugin formats exist for Android; the licence there is the default one.
if(CARVE_APP_STORE OR CARVE_ANDROID)
    set(CARVE_PLUGIN_HOSTING 0)
else()
    set(CARVE_PLUGIN_HOSTING 1)
endif()

# ccache, when it is installed: a rebuild after a branch switch, a fresh
# build directory (build-asan) or a fresh worktree then gets back from the
# cache what any checkout has compiled before. Before any target is made,
# since the launcher is read when a target is created. The Makefile and Ninja
# generators honour it; Xcode does not, and is left alone. A launcher given
# on the command line (the CI workflow's) is left as it is.
#
# base_dir is what makes the cache shared between checkouts: paths inside
# this checkout are hashed relative to the build directory, so the same file
# in two worktrees is the same compile. That holds while build directories
# sit inside the checkout (build/, build-asan/, ...) and nothing outside it
# differs between checkouts -- which is why JUCE lives in the shared
# directory below, at one absolute path for all of them, and why no compile
# line carries this checkout's absolute path in a -D (see the CARVE_SOURCE_
# definitions on Main.cpp).
# -DCARVE_USE_CCACHE=OFF to do without.
option(CARVE_USE_CCACHE "Compile through ccache when it is installed" ON)
if(CARVE_USE_CCACHE AND NOT CMAKE_GENERATOR STREQUAL "Xcode")
    find_program(CARVE_CCACHE_PROGRAM ccache)
    if(CARVE_CCACHE_PROGRAM)
        file(REAL_PATH "${CMAKE_SOURCE_DIR}" _carve_base_dir)
        foreach(_carve_lang C CXX OBJC OBJCXX)
            if(NOT CMAKE_${_carve_lang}_COMPILER_LAUNCHER)
                set(CMAKE_${_carve_lang}_COMPILER_LAUNCHER
                    "${CARVE_CCACHE_PROGRAM}" "base_dir=${_carve_base_dir}")
            endif()
        endforeach()
        unset(_carve_lang)
        unset(_carve_base_dir)
    endif()
endif()

include(FetchContent)

# JUCE, with this tree's fixes to it. Each patch is explained in its own
# header:
#   * a processing instruction in an element's text no longer hangs the
#     XML parser (found by fuzz/, the song target)
#   * reading a number too long for an int no longer overflows one
#     (undefined behaviour; found by fuzz/ under UBSan)
#   * a hex character reference at the very end of the text no longer
#     reads past the document (found by fuzz/ under ASan)
#
# The release is the one the app has been built against since before carve-core
# (8.0.17-security, commit dabd5ad1): 8.0.9
# moved iOS apps to the UIScene lifecycle, which iPadOS 27 requires, and the
# releases since carry fixes to it. Moving to another release changes what
# JUCE does under the app -- its file readers, its resamplers -- so do it as
# a change of its own, with the renders compared before and after.
set(CARVE_JUCE_TAG 8.0.17-security)
set(CARVE_JUCE_PATCHES
    juce-xml-processing-instruction-in-text.patch
    juce-number-parsing-overflow.patch
    juce-xml-hex-entity-at-end.patch
    juce-popup-menu-for-touch.patch
    juce-ios-no-bluetooth-microphone.patch)
# Last, and only here: the other platforms keep the checkout they have.
if(ANDROID)
    list(APPEND CARVE_JUCE_PATCHES juce-android-fallback-font-size.patch)
endif()

# The checkout (~300MB) is kept outside any one build directory, in a
# directory every checkout of this repository shares: a new worktree or
# build directory finds it there instead of cloning its own, and -- because it
# is at the same absolute path for all of them -- ccache finds JUCE compiled
# by any of them. Its name carries the tag and a hash of the patches, so a
# branch that changes a patch gets a checkout of its own and never edits the
# one the others are using. Old ones are safe to delete.
#
# -DFETCHCONTENT_SOURCE_DIR_JUCE=<dir> still overrides all of this, and
# -DCARVE_DEPS_DIR=<dir> moves the shared directory.
if(CMAKE_HOST_APPLE)
    set(_carve_deps_default "$ENV{HOME}/Library/Caches/carve-daw/deps")
elseif(DEFINED ENV{XDG_CACHE_HOME} AND NOT "$ENV{XDG_CACHE_HOME}" STREQUAL "")
    set(_carve_deps_default "$ENV{XDG_CACHE_HOME}/carve-daw/deps")
else()
    set(_carve_deps_default "$ENV{HOME}/.cache/carve-daw/deps")
endif()
set(CARVE_DEPS_DIR "${_carve_deps_default}" CACHE PATH
    "Where the JUCE checkout shared by every checkout of this repository is kept")
unset(_carve_deps_default)

# A FETCHCONTENT_SOURCE_DIR_JUCE that points into the shared directory is one
# this file chose before, in a build directory configured earlier; it would
# outlive the patches that chose it. One of the shared checkouts is never kept
# from an earlier configure: it is chosen again below.
string(FIND "${FETCHCONTENT_SOURCE_DIR_JUCE}" "${CARVE_DEPS_DIR}/juce-" _carve_shared_at)
if(_carve_shared_at EQUAL 0)
    unset(FETCHCONTENT_SOURCE_DIR_JUCE CACHE)
    unset(FETCHCONTENT_SOURCE_DIR_JUCE)
endif()
unset(_carve_shared_at)

if(NOT FETCHCONTENT_SOURCE_DIR_JUCE)
    set(_carve_key "${CARVE_JUCE_TAG}")
    foreach(_carve_patch IN LISTS CARVE_JUCE_PATCHES)
        file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/patches/${_carve_patch}" _carve_hash)
        string(APPEND _carve_key " ${_carve_patch}=${_carve_hash}")
    endforeach()
    string(SHA256 _carve_key "${_carve_key}")
    string(SUBSTRING "${_carve_key}" 0 12 _carve_key)
    set(_carve_juce_dir "${CARVE_DEPS_DIR}/juce-${CARVE_JUCE_TAG}-${_carve_key}")

    # Cloned and patched beside its final name and renamed into place only
    # when complete, so a checkout never sees a half-made one, and two
    # configures racing to make it cannot step on each other: the second
    # rename fails, and that configure uses the first one's.
    if(NOT EXISTS "${_carve_juce_dir}/.carve-complete")
        string(RANDOM LENGTH 8 _carve_suffix)
        set(_carve_partial "${_carve_juce_dir}.partial-${_carve_suffix}")
        message(STATUS "Fetching JUCE ${CARVE_JUCE_TAG} into ${_carve_juce_dir}")
        file(MAKE_DIRECTORY "${CARVE_DEPS_DIR}")
        execute_process(
            COMMAND git clone --quiet --depth 1 --branch ${CARVE_JUCE_TAG}
                    https://github.com/juce-framework/JUCE.git "${_carve_partial}"
            RESULT_VARIABLE _carve_result)
        if(NOT _carve_result EQUAL 0)
            file(REMOVE_RECURSE "${_carve_partial}")
            message(FATAL_ERROR "Cloning JUCE ${CARVE_JUCE_TAG} failed")
        endif()
        foreach(_carve_patch IN LISTS CARVE_JUCE_PATCHES)
            execute_process(
                COMMAND git apply "${CMAKE_CURRENT_SOURCE_DIR}/patches/${_carve_patch}"
                WORKING_DIRECTORY "${_carve_partial}"
                RESULT_VARIABLE _carve_result)
            if(NOT _carve_result EQUAL 0)
                file(REMOVE_RECURSE "${_carve_partial}")
                message(FATAL_ERROR "patches/${_carve_patch} does not apply to JUCE ${CARVE_JUCE_TAG}")
            endif()
        endforeach()
        file(TOUCH "${_carve_partial}/.carve-complete")
        file(RENAME "${_carve_partial}" "${_carve_juce_dir}" RESULT _carve_result)
        if(NOT _carve_result EQUAL 0)
            file(REMOVE_RECURSE "${_carve_partial}")
            if(NOT EXISTS "${_carve_juce_dir}/.carve-complete")
                message(FATAL_ERROR "Could not put JUCE at ${_carve_juce_dir}: ${_carve_result}")
            endif()
        endif()
    endif()

    # A plain variable, not the cache entry: it follows the patches, so a
    # reconfigure after one changes picks the new checkout.
    set(FETCHCONTENT_SOURCE_DIR_JUCE "${_carve_juce_dir}")
    unset(_carve_key)
    unset(_carve_hash)
    unset(_carve_patch)
    unset(_carve_suffix)
    unset(_carve_partial)
    unset(_carve_result)
    unset(_carve_juce_dir)
endif()

# JUCE configures juceaide in a CMake build of its own under its build
# directory, and that build refuses to run against a source directory other
# than the one it was made from. So when the checkout this build directory
# uses moves -- a patch changed -- JUCE's build directory goes, and is made
# again from the new checkout.
file(REAL_PATH "${FETCHCONTENT_SOURCE_DIR_JUCE}" _carve_juce_now)
if(NOT CARVE_JUCE_SOURCE_IN_USE STREQUAL _carve_juce_now)
    file(REMOVE_RECURSE "${FETCHCONTENT_BASE_DIR}/juce-build")
    set(CARVE_JUCE_SOURCE_IN_USE "${_carve_juce_now}" CACHE INTERNAL
        "The JUCE checkout this build directory's juce-build was made from")
endif()
unset(_carve_juce_now)

FetchContent_Declare(juce
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG        ${CARVE_JUCE_TAG}
    # JUCE's examples and extras stay out of the default build.
    EXCLUDE_FROM_ALL)

# For iOS, JUCE builds juceaide (a host tool, for macOS) while configuring,
# and hands it CMAKE_OSX_DEPLOYMENT_TARGET, and Xcode 27 builds nothing for
# macOS below 12.0. A macOS value while JUCE is added, then the cache's
# again: what the app is built for is left as it was.
if(CARVE_IOS)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0")
endif()

FetchContent_MakeAvailable(juce)

if(CARVE_IOS)
    unset(CMAKE_OSX_DEPLOYMENT_TARGET)
endif()

# TinySoundFont: the SF2 reader behind the SoundFont generator (carve-core plays
# what it read). One header,
# MIT, and no CMakeLists of its own, so making it available only fetches it;
# its implementation is compiled into SoundFontKernel.cpp alone.
FetchContent_Declare(tinysoundfont
    GIT_REPOSITORY https://github.com/schellingb/TinySoundFont.git
    GIT_TAG        853a0a171759f1ddba0de1442133a75912bbeffa)
FetchContent_MakeAvailable(tinysoundfont)

# ASIO on Windows: the drivers audio interfaces come with, for the latency
# WASAPI cannot reach. JUCE's ASIO device type needs three headers from
# Steinberg's SDK (common/iasiodrv.h and the two it includes). Since 2.3.4 the
# SDK is offered under the GPL v3 as well as Steinberg's own licence; the
# Windows build is distributed under the AGPL, which may be combined with the
# GPL v3 (section 13 of each), so that is the one it is used under -- see
# LICENSING.md. Fetched rather than kept here: Steinberg's archive, pinned by
# its hash. The App Store build is the Mac and the iPad only, so never sees it.
if(WIN32)
    option(CARVE_ASIO "Offer ASIO audio devices (Windows)" ON)
endif()
if(WIN32 AND CARVE_ASIO)
    FetchContent_Declare(asiosdk
        URL      https://download.steinberg.net/sdk_downloads/ASIO-SDK_2.3.4_2025-10-15.zip
        URL_HASH SHA256=d5ebf0c20dd2c5f43771fd0c1418f4b361bf52434ee670097cfa6b3a335e2eca)
    FetchContent_MakeAvailable(asiosdk)
endif()

# The generators' kernels (src/kernels): their sound, their state's layout
# and their MIDI handling, with neither the engine nor a GUI. A plugin in
# carve-core hosts one as a plugins::CorePlugin. Built as a library of their own, carve-kernels, below.
set(CARVE_KERNEL_SOURCES
    src/kernels/wavetable/WavetableDsp.h
    src/kernels/wavetable/WavetableDsp.cpp
    src/kernels/wavetable/WavetableParams.h
    src/kernels/wavetable/WavetableParams.cpp
    src/kernels/wavetable/WavetableKernel.h
    src/kernels/wavetable/WavetableKernel.cpp
    src/kernels/plugin/PluginKernel.h
    src/kernels/plugin/Exchange.h
    src/kernels/plugin/EditorLayout.h
    src/kernels/plugin/RustPort.h
    src/kernels/bitcrusher/Bitcrusher.h
    src/kernels/bitcrusher/Bitcrusher.cpp
    src/kernels/compressor/Compressor.h
    src/kernels/compressor/Compressor.cpp
    src/kernels/effects/Chorus.h
    src/kernels/effects/Chorus.cpp
    src/kernels/effects/Equaliser.h
    src/kernels/effects/Equaliser.cpp
    src/kernels/effects/Filter.h
    src/kernels/effects/Filter.cpp
    src/kernels/effects/Phaser.h
    src/kernels/effects/Phaser.cpp
    src/kernels/effects/Reverb.h
    src/kernels/effects/Reverb.cpp
    # Our own effects (stage 2, item 8).
    src/kernels/fx/InstrumentFx.h
    src/kernels/distortion/Distortion.h
    src/kernels/distortion/Distortion.cpp
    src/kernels/saturation/Saturation.h
    src/kernels/saturation/Saturation.cpp
    src/kernels/stereoimager/StereoImager.h
    src/kernels/stereoimager/StereoImager.cpp
    src/kernels/limiter/Limiter.h
    src/kernels/limiter/Limiter.cpp
    src/kernels/delay/Delay.h
    src/kernels/delay/Delay.cpp
    src/kernels/buscompressor/BusCompressor.h
    src/kernels/buscompressor/BusCompressor.cpp
    src/kernels/overtop/Overtop.h
    src/kernels/overtop/Overtop.cpp
    src/kernels/multiband/BandText.h
    src/kernels/multiband/Crossover.h
    src/kernels/multiband/MultibandCompressor.h
    src/kernels/multiband/MultibandCompressor.cpp
    src/kernels/multiband/MultibandLimiter.h
    src/kernels/multiband/MultibandLimiter.cpp
    src/kernels/pitchshifter/PitchShifter.h
    src/kernels/pitchshifter/PitchShifter.cpp
    src/kernels/ducker/DuckerDsp.h
    src/kernels/ducker/Ducker.h
    src/kernels/ducker/Ducker.cpp
    # Our own Slate and Sampler (stage 2, item 9).
    src/kernels/slate/Slate.h
    src/kernels/slate/Slate.cpp
    src/kernels/sampler/Sampler.h
    src/kernels/sampler/Sampler.cpp
    src/kernels/sfz/SfzFile.h
    src/kernels/sfz/SfzFile.cpp
    src/kernels/sfz/SfzKernel.h
    src/kernels/sfz/SfzKernel.cpp
    src/kernels/breakslicer/BreakSlicer.h
    src/kernels/breakslicer/BreakSlicer.cpp)

set(CARVE_CORE_SOURCES
    src/model/ModelIds.h
    src/model/SongModel.h
    src/model/SongTree.h
    src/model/SongModel.cpp
    src/model/SongLoad.cpp
    src/model/MediaRefs.cpp
    src/model/PatternModel.cpp
    src/model/NoteModel.cpp
    src/model/GeneratorModel.cpp
    src/model/SingerSwap.cpp
    src/model/BreakModel.cpp
    src/model/EffectModel.cpp
    src/model/PlaylistModel.cpp
    src/model/TempoModel.cpp
    src/model/ModelProblems.h
    src/model/ModelProblems.cpp
    src/model/LegacyInstruments.h
    src/model/LegacyInstruments.cpp
    src/model/SongBundle.cpp
    src/model/MidiPatternIO.h
    src/model/MidiPatternIO.cpp
    src/model/PatternSplit.h
    src/model/PatternSplit.cpp
    src/model/MidiSongImport.h
    src/model/MidiSongImport.cpp
    src/model/UstImport.h
    src/model/UstImport.cpp
    src/model/UstxImport.cpp
    src/model/UstSongImport.h
    src/model/UstSongImport.cpp
    src/voice/UtauLayout.h
    src/voice/VoiceStyle.h
    src/voice/SungDynamics.h
    src/voice/UtauLayout.cpp
    src/voice/Arpasing.h
    src/voice/Arpasing.cpp
    src/voice/CoreText.h
    src/voice/EnglishLyric.h
    src/voice/EnglishLyric.cpp
    src/voice/Korean.h
    src/voice/Korean.cpp
    src/model/Capture.h
    src/model/Capture.cpp
    src/model/VisualSampler.h
    src/model/VisualNotes.h
    src/model/GeneratorTypes.cpp
    src/model/VisualSampler.cpp
    src/model/QuickVideo.cpp
    src/model/VisualNotes.cpp
    src/visual/Flipbook.h
    src/visual/Flipbook.cpp
    src/visual/FlipbookImport.h
    src/visual/FlipbookImport.cpp
    src/visual/GifDecoder.h
    src/visual/GifDecoder.cpp
    src/visual/MediaCache.h
    src/visual/MediaCache.cpp
    src/visual/VisualRenderer.h
    src/visual/SongOverlays.h
    src/visual/TextFonts.h
    src/visual/Spectrum.h
    src/visual/VisualRenderer.cpp
    src/visual/LogoEnding.cpp
    src/visual/Portrait.cpp
    src/visual/PortraitGuess.cpp
    src/visual/PortraitShelf.cpp
    src/visual/PortraitLayers.cpp
    src/visual/PortraitPictures.cpp
    src/visual/VideoChoices.cpp
    src/visual/SongOverlays.cpp
    src/visual/TextFonts.cpp
    src/visual/Spectrum.cpp
    src/model/DemoSong.h
    src/model/DemoSong.cpp
    src/model/SampleSongs.h
    src/model/SampleSongs.cpp
    src/sync/ModelInstances.h
    src/sync/ModelInstances.cpp
    src/sync/SongPlugins.cpp
    src/sync/LiveSync.cpp
    src/sync/ClipContent.h
    src/sync/ClipContent.cpp
    src/sync/SongTempo.h
    src/sync/SongTempo.cpp
    src/sync/TempoMap.h
    src/sync/TempoSequence.h
    src/sync/TempoSequence.cpp
    src/sync/TriggerContent.cpp
    src/sync/RenderFile.h
    src/sync/RenderFile.cpp
    src/sync/VorbisComments.h
    src/sync/VorbisComments.cpp
    src/plugins/DistortionPlugin.h
    src/plugins/SaturationPlugin.h
    src/plugins/BitcrusherPlugin.h
    src/plugins/SlatePlugin.h
    src/plugins/SamplerPlugin.h
    src/plugins/SamplerPlugin.cpp
    src/plugins/SfzPlugin.h
    src/plugins/SfzPlugin.cpp
    src/plugins/BuiltinEffects.h
    src/plugins/BuiltinEffects.cpp
    src/plugins/CorePlugin.h
    src/plugins/CorePlugin.cpp
    src/plugins/PluginHost.h
    src/plugins/PluginHost.cpp
    src/plugins/HostedInstance.h
    src/plugins/HostedInstance.cpp
    src/plugins/DuckerDsp.h
    src/plugins/InstrumentFx.h
    src/plugins/DuckerPlugin.h
    src/plugins/MeteredCompressorPlugin.h
    src/plugins/DelayPlugin.h
    src/plugins/OvertopPlugin.h
    src/plugins/MultibandCompressorPlugin.h
    src/plugins/MultibandLimiterPlugin.h
    src/plugins/PitchShifterPlugin.h
    src/plugins/LimiterPlugin.h
    src/plugins/BusCompressorPlugin.h
    src/plugins/Loudness.h
    src/plugins/ReferencePlayerKernel.h
    src/plugins/ReferencePlayerKernel.cpp
    src/plugins/ReferencePlayer.h
    src/plugins/ReferencePlayer.cpp
    src/plugins/MasterAnalyzerKernel.h
    src/plugins/MasterAnalyzerKernel.cpp
    src/plugins/MasterAnalyzer.h
    src/plugins/StereoImagerPlugin.h
    src/plugins/DrumSynthKernel.h
    src/plugins/DrumSynthKernel.cpp
    src/plugins/EditorLayouts.h
    src/plugins/EditorLayouts.cpp
    src/plugins/DrumSynthPlugin.h
    src/plugins/GabberKickDsp.h
    src/plugins/GabberKickDsp.cpp
    src/plugins/GabberKickKernel.h
    src/plugins/GabberKickKernel.cpp
    src/plugins/GabberKickPlugin.h
    src/plugins/GabberKickPlugin.cpp
    src/plugins/PluginTarget.h
    src/plugins/InstrumentTargets.h
    src/plugins/InstrumentTargets.cpp
    src/plugins/EffectTargets.h
    src/plugins/EffectTargets.cpp
    src/plugins/InstrumentData.h
    src/plugins/CtdDecoder.h
    src/plugins/AcousticDrumsKernel.h
    src/plugins/AcousticDrumsKernel.cpp
    src/plugins/AcousticDrumsTables.cpp
    src/plugins/AcousticDrumsPlugin.h
    src/plugins/AcousticDrumsPlugin.cpp
    src/plugins/BassDecoder.h
    src/plugins/BassDecoder.cpp
    src/plugins/ElectricBassKernel.h
    src/plugins/ElectricBassKernel.cpp
    src/plugins/ElectricBassTables.cpp
    src/plugins/ElectricBassPlugin.h
    src/plugins/ElectricBassPlugin.cpp
    src/plugins/PianoModel.h
    src/plugins/PianoKernel.h
    src/plugins/PianoKernel.cpp
    src/plugins/PianoPlugin.h
    src/plugins/WavetablePlugin.h
    src/plugins/BassModel.h
    src/plugins/BassModel.cpp
    src/plugins/BassModelKernel.h
    src/plugins/BassModelKernel.cpp
    src/plugins/BassModelPlugin.h
    src/plugins/EffectId.h
    src/plugins/EffectTypes.h
    src/plugins/EffectTypes.cpp
    src/plugins/EffectPreview.h
    src/plugins/EffectPreview.cpp
    src/plugins/FactoryPresets.h
    src/plugins/FactoryPresets.cpp
    src/plugins/presets/AcousticDrumsPresets.cpp
    src/plugins/presets/BassModelPresets.cpp
    src/plugins/presets/DrumSynthPresets.cpp
    src/plugins/presets/DuckerPresets.cpp
    src/plugins/presets/ElectricBassPresets.cpp
    src/plugins/presets/FactoryBanks.h
    src/plugins/presets/PianoPresets.cpp
    src/plugins/presets/SlatePresets.cpp
    src/plugins/presets/VocalModelPresets.cpp
    src/plugins/presets/WavetablePresets.cpp
    src/plugins/SoundFontKernel.h
    src/plugins/SoundFontKernel.cpp
    src/plugins/SoundFontPlugin.h
    src/plugins/BreakPlugin.h
    src/plugins/BreakPlugin.cpp
    src/plugins/BreakAnalysis.h
    src/plugins/BreakAnalysis.cpp
    src/plugins/UtauPlugin.h
    src/plugins/UtauSinger.cpp
    src/plugins/UtauKernel.h
    src/plugins/UtauKernel.cpp
    src/voice/Voicebank.h
    src/base/AndroidBridge.h
    src/base/AndroidBridge.cpp
    src/base/JapaneseText.cpp
    src/base/ZipReader.cpp
    src/voice/Voicebank.cpp
    src/voice/VoicebankArchive.h
    src/voice/SingerMatch.h
    src/voice/VoicebankArchive.cpp
    src/voice/SingerMatch.cpp
    src/voice/LyricText.h
    src/voice/LyricText.cpp
    src/voice/VoiceSynth.h
    src/voice/VoiceSynth.cpp
    src/voice/VocalModel.h
    src/voice/VocalModel.cpp
    src/voice/VocalScore.h
    src/voice/VocalScore.cpp
    src/plugins/VocalModelKernel.h
    src/plugins/VocalModelKernel.cpp
    src/plugins/VocalModelPlugin.h
    src/plugins/VocalModelPlugin.cpp
    src/plugins/VocalModelSinger.cpp
    src/plugins/NoteMonitorKernel.h
    src/plugins/NoteMonitorKernel.cpp
    src/plugins/PluginType.h
    src/plugins/PluginIds.h)

# The modelled singer follows the web-voice prototype's JavaScript to rounding
# (see src/voice/VocalModel.cpp), which needs each multiply and add rounded on
# its own: no fused multiply-adds, which clang emits by default on arm64.
set_source_files_properties(src/voice/VocalModel.cpp
    PROPERTIES COMPILE_OPTIONS "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>")

# Shift_JIS, for UTAU voicebanks written by Windows UTAU (src/voice). glibc
# has iconv built in; macOS keeps it in a library of its own.
function(carve_link_iconv target)
    if(APPLE)
        target_link_libraries(${target} PRIVATE iconv)
    endif()
endfunction()

# The analysed instruments (Acoustic Drums, Electric Bass), compiled in: see
# src/plugins/InstrumentData.h for why not as content. The tools that made
# them are the web-acoustic-drum and web-bass prototypes; the recordings they
# were analysed from are CC0 (see THIRD_PARTY_NOTICES.txt).
juce_add_binary_data(carve-instrument-data
    HEADER_NAME CarveInstrumentData.h
    NAMESPACE CarveInstrumentData
    SOURCES
        assets/instruments/acoustic-drums.ctd
        assets/instruments/electric-bass.bas
        # Modelled Voice (EN)'s pronouncing dictionary: the CMU Pronouncing
        # Dictionary, as the web-voice prototype's tools/build-en-dict.mjs
        # writes it (see THIRD_PARTY_NOTICES.txt).
        assets/voice/en-dict.txt)

# The sample songs made in the app rather than built in code, compiled in
# (src/model/SampleSongs.cpp).
juce_add_binary_data(carve-sample-songs
    HEADER_NAME CarveSampleSongs.h
    NAMESPACE CarveSampleSongs
    SOURCES
        assets/songs/upstream.carve
        assets/songs/beyond-dusk.carve)

# JUCE, compiled once. JUCE modules hand their .cpp files to whatever links
# them, so the app, carve-render and carve-sync-tests would each compile them
# over again: three times the work for identical objects. This is how JUCE's own plugin targets
# share their code (_SharedCode): the modules are linked PRIVATE, so their
# sources stay in this library, and the include paths and definitions they
# need are handed on by name.
#
# Nothing of this tree's own is on these compile lines -- no src/, no build
# directory paths -- so every checkout, sharing the one JUCE directory
# (CARVE_DEPS_DIR), compiles it with the same command, and ccache serves the
# second from the first.
#
# The modules are the ones the app's audio engine has always brought in:
# what was compiled into every binary before carve-core is compiled now, so
# nothing of JUCE changes under the app.
add_library(carve-engine STATIC)
target_compile_definitions(carve-engine PUBLIC
    # What juce_add_gui_app / juce_add_console_app define for an app's code.
    JUCE_STANDALONE_APPLICATION=1
    JUCE_WEB_BROWSER=0
    # libcurl is for Linux alone (below); JUCE uses the system's own
    # networking everywhere else.
    $<$<NOT:$<PLATFORM_ID:Linux>>:JUCE_USE_CURL=0>
    JUCE_PLUGINHOST_VST3=${CARVE_PLUGIN_HOSTING}
    $<$<PLATFORM_ID:Darwin>:JUCE_PLUGINHOST_AU=${CARVE_PLUGIN_HOSTING}>
    # Always defined, including as 0: the sources branch on them with #if,
    # and an undefined macro would trip -Wundef under JUCE's warning flags.
    CARVE_PLUGIN_HOSTING=${CARVE_PLUGIN_HOSTING}
    CARVE_APP_STORE=$<BOOL:${CARVE_APP_STORE}>
    # Android's message loop is the system's, and JUCE has no way to run one
    # inside it.
    JUCE_MODAL_LOOPS_PERMITTED=$<IF:$<PLATFORM_ID:Android>,0,1>
    $<$<PLATFORM_ID:Android>:JUCE_CONTENT_SHARING=1>)
# https on Linux. Without curl, JUCE's Linux networking is a socket of its
# own that speaks plain http and nothing else (juce_Network_linux.cpp), so
# the sound library -- https throughout -- could never be listed there.
#
# libcurl is opened when the first URL is read rather than linked
# (JUCE_LOAD_CURL_SYMBOLS_LAZILY), so the app still starts on a system
# without it; src/app/SoundLibrary.cpp checks for it before reading one and
# says it is missing. So only its header is needed here: libcurl4-openssl-dev
# (or any libcurl's -dev package), which pkg-config is asked for, so that a
# machine without it is told so at configure time.
#
# As compile options, not definitions: the definitions are handed on to
# every target that links this one (below), and juce_add_gui_app and
# juce_add_console_app define JUCE_USE_CURL=0 for their own sources on
# Linux. The two would disagree on the same command line. Those sources
# compile no JUCE module code -- it is all in here -- so what they see of
# the switch changes nothing.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(CARVE_LIBCURL REQUIRED libcurl)
    target_compile_options(carve-engine PRIVATE
        -DJUCE_USE_CURL=1
        -DJUCE_LOAD_CURL_SYMBOLS_LAZILY=1
        ${CARVE_LIBCURL_CFLAGS_OTHER})
    target_include_directories(carve-engine SYSTEM PRIVATE ${CARVE_LIBCURL_INCLUDE_DIRS})
endif()
# ASIO (see the SDK's fetch above). As compile options, like curl's, so the
# switch stays on the one target that compiles JUCE's device code. JUCE lists
# ASIO after WASAPI and DirectSound, so a machine with no ASIO driver starts on
# WASAPI as before; with one, the settings' device type menu offers it, and
# its selector a button for the driver's own control panel.
if(WIN32 AND CARVE_ASIO)
    target_compile_options(carve-engine PRIVATE -DJUCE_ASIO=1)
    target_include_directories(carve-engine SYSTEM PRIVATE "${asiosdk_SOURCE_DIR}/common")
endif()
target_link_libraries(carve-engine PRIVATE
    juce::juce_audio_devices
    juce::juce_audio_formats
    juce::juce_audio_utils
    juce::juce_dsp
    juce::juce_gui_extra
    # SHA-256, to check the sound library's downloads (src/app/SoundLibrary).
    juce::juce_cryptography
    # Not JUCE's warning flags: this is JUCE's code, not
    # ours, and under them it says a couple of hundred things nobody here
    # is going to fix.
    juce::juce_recommended_config_flags)
# Nor clang's own defaults, for the same reason: with them gone, a warning
# in the build is always one of ours.
target_compile_options(carve-engine PRIVATE -w)
# JUCE's LV2 and ARA wrappers compile to nothing with those formats off, and
# Apple's ar and ranlib say so for each archive; there is nothing to do about
# it. ar is told to leave the symbol table (S) to ranlib, which can be told to
# keep quiet.
if(APPLE AND NOT CMAKE_GENERATOR STREQUAL "Xcode")
    foreach(_carve_lang C CXX OBJC OBJCXX)
        set(CMAKE_${_carve_lang}_ARCHIVE_CREATE "<CMAKE_AR> qcS <TARGET> <LINK_FLAGS> <OBJECTS>")
        set(CMAKE_${_carve_lang}_ARCHIVE_APPEND "<CMAKE_AR> qS <TARGET> <LINK_FLAGS> <OBJECTS>")
        set(CMAKE_${_carve_lang}_ARCHIVE_FINISH "<CMAKE_RANLIB> -no_warning_for_no_symbols <TARGET>")
    endforeach()
    unset(_carve_lang)
endif()
# The modules' include paths and definitions, for whatever links this -- the
# same re-export JUCE's plugin wrappers do (see _juce_link_plugin_wrapper).
# SYSTEM, so their headers stay quiet in our sources too, which do build
# with the warning flags.
target_include_directories(carve-engine SYSTEM INTERFACE
    $<TARGET_PROPERTY:carve-engine,INCLUDE_DIRECTORIES>)
target_compile_definitions(carve-engine INTERFACE
    $<TARGET_PROPERTY:carve-engine,COMPILE_DEFINITIONS>)

# The warnings that are errors in this tree's own code: every target below
# that compiles a source of src/ or tests/ calls this, and nothing that
# compiles JUCE or another project's code does (those are -w, and
# their headers are SYSTEM includes, so a warning in one never reaches here).
#
#   switch         a switch over an enum that misses one of its values and
#                  has no default. A new enumerator then fails the build at
#                  every switch that has to learn about it.
#   return-type    a function that can run off its end without returning.
#   uninitialized  a variable read before anything is stored in it, where
#                  the compiler can see it. (Not clang's
#                  -Wconditional-uninitialized or GCC's
#                  -Wmaybe-uninitialized: those guess, and say so.)
#   shadow         a name that hides another in an enclosing scope. Most of
#                  what this catches is harmless, but the rest is the bug
#                  where an assignment meant for the outer one lands on the
#                  inner.
#
# The compilers do not agree on what a shadow is. Clang's -Wshadow is a local
# hiding a local, a field of its own class or a global; -Wshadow-field (a
# member hiding a base class's member, always a mistake) is added to it. Not
# the rest of -Wshadow-all, which JUCE's warning flags turn on as warnings for
# most of these targets: -Wshadow-uncaptured-local fires on a lambda's
# parameter named like a local the lambda does not capture, and
# -Wshadow-field-in-constructor on the `x (x)` constructor idiom. GCC's
# -Wshadow, one flag, reaches further: a lambda's parameter as above, a
# constructor's parameter named like a member, and a local named like any
# member of a base class, private ones included -- so a local called `text`
# in a juce::Button, or `flags` in a juce::Component, is an error there and
# not on the Mac. The tree is clean under both.
#
# MSVC, which CI builds on Windows: the same four where it has the same
# warning. C4715 (not all paths return a value), C4700 (an uninitialized
# local used), C4456/C4457/C4458 (a declaration hiding a local, a parameter,
# a member -- for C4458 a member of an enclosing class too, which a nested
# class's parameters must also keep clear of). Its C4062, the -Wswitch of MSVC, is off by default even at /W4,
# so nobody has seen what it says of the Windows-only code; it is left off
# rather than switched on as an error unseen. C4459 (hiding a global) is left
# a warning: neither clang nor GCC calls a parameter hiding a global a shadow.
function(carve_strict_warnings target)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        set(_flags -Werror=switch -Werror=return-type -Werror=uninitialized
                   -Werror=shadow -Werror=shadow-field)
    elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        set(_flags -Werror=switch -Werror=return-type -Werror=uninitialized
                   -Werror=shadow)
    elseif(MSVC)
        set(_flags /we4715 /we4700 /we4456 /we4457 /we4458)
    endif()
    target_compile_options(${target} PRIVATE ${_flags})
endfunction()

# --- Kernels ---
#
# The generators' kernels (CARVE_KERNEL_SOURCES, src/kernels): compiled once,
# against the JUCE modules they may use and nothing else. No GUI module is on
# their include path, so a kernel that reaches for one does not compile -- the boundary is the compiler's to keep, not a
# reviewer's -- and src/kernels is their only include directory of ours, so
# one cannot include a header of the layers above it either.
#
# They take JUCE's headers and definitions from carve-kernel-juce without
# linking it: what links carve-kernels brings its own JUCE (carve-engine in
# the app, carve-tests-juce, carve-playground-juce) and two copies would
# collide. Nothing links carve-kernel-juce and it is never built: it is
# there for the include path and definitions of exactly the modules a
# kernel may use, which no other target has on its own.
add_library(carve-kernel-juce STATIC EXCLUDE_FROM_ALL)
target_compile_definitions(carve-kernel-juce PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_STANDALONE_APPLICATION=1)
target_link_libraries(carve-kernel-juce PRIVATE
    juce::juce_audio_formats
    juce::juce_data_structures
    juce::juce_dsp
    juce::juce_recommended_config_flags)
target_compile_options(carve-kernel-juce PRIVATE -w)
target_include_directories(carve-kernel-juce SYSTEM INTERFACE
    $<TARGET_PROPERTY:carve-kernel-juce,INCLUDE_DIRECTORIES>)
target_compile_definitions(carve-kernel-juce INTERFACE
    $<TARGET_PROPERTY:carve-kernel-juce,COMPILE_DEFINITIONS>)

add_library(carve-kernels STATIC ${CARVE_KERNEL_SOURCES})
target_include_directories(carve-kernels SYSTEM PRIVATE
    $<TARGET_PROPERTY:carve-kernel-juce,INTERFACE_INCLUDE_DIRECTORIES>)

target_compile_definitions(carve-kernels PRIVATE
    $<TARGET_PROPERTY:carve-kernel-juce,INTERFACE_COMPILE_DEFINITIONS>)
# What includes a kernel does so as "kernels/<name>/...", from src.
target_include_directories(carve-kernels INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(carve-kernels PRIVATE
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags)
carve_strict_warnings(carve-kernels)

# carve-core (the Rust engine in carve-core/) is what plays, exports and
# analyses every song (M3), with the Rust ports of the generators and
# effects: built with cargo (https://rustup.rs) and linked as a static
# library, always. Wired up for macOS (arm64, x86_64 and universal), iOS,
# Linux and Windows (MSVC).
set(CARVE_CORE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/carve-core" CACHE PATH "carve-core's sources (the Rust engine, in this repository)")
# release: the sound as shipped. dev: unoptimised, and the library then
# aborts on any allocation inside its audio-thread entry points
# (assert_no_alloc), the Rust counterpart of CARVE_REALTIME_SCOPE.
set(CARVE_RUST_PROFILE "release" CACHE STRING "cargo profile for carve-core (release or dev)")
find_program(CARVE_CARGO cargo HINTS "$ENV{HOME}/.cargo/bin" REQUIRED)
if(NOT EXISTS "${CARVE_CORE_DIR}/Cargo.toml")
    message(FATAL_ERROR "carve-core: none at CARVE_CORE_DIR (${CARVE_CORE_DIR})")
endif()

# One Rust target per architecture built; several are joined with lipo.
# In the build directory, so checkouts and carve-core's own builds do not
# wait on each other's cargo lock or overwrite each other's library.
set(_rust_dir "${CMAKE_BINARY_DIR}/carve-core-target")
set(_rust_env)
if(CARVE_IOS)
    if(CMAKE_OSX_SYSROOT MATCHES "[Ss]imulator")
        set(_rust_triples aarch64-apple-ios-sim)
    else()
        set(_rust_triples aarch64-apple-ios)
    endif()
    list(APPEND _rust_env "IPHONEOS_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}")
elseif(APPLE)
    set(_rust_archs ${CMAKE_OSX_ARCHITECTURES})
    if(NOT _rust_archs)
        set(_rust_archs ${CMAKE_HOST_SYSTEM_PROCESSOR})
    endif()
    set(_rust_triples)
    foreach(_arch IN LISTS _rust_archs)
        if(_arch STREQUAL "arm64")
            list(APPEND _rust_triples aarch64-apple-darwin)
        else()
            list(APPEND _rust_triples ${_arch}-apple-darwin)
        endif()
    endforeach()
    # Else the linker warns that each Rust object is for a newer macOS.
    list(APPEND _rust_env "MACOSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR MSVC)
    string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" _rust_arch)
    if(_rust_arch MATCHES "^(arm64|aarch64)$")
        set(_rust_arch aarch64)
    elseif(_rust_arch MATCHES "^(amd64|x86_64|x64)$")
        set(_rust_arch x86_64)
    else()
        message(FATAL_ERROR "carve-core: no Rust target for ${CMAKE_SYSTEM_PROCESSOR}")
    endif()
    # MSVC: Rust links the release DLL runtime (msvcrt), CMake's default
    # (/MD) for a release build; a debug build (/MDd) links, with a
    # warning that two runtimes are in play.
    if(MSVC)
        set(_rust_triples ${_rust_arch}-pc-windows-msvc)
    else()
        set(_rust_triples ${_rust_arch}-unknown-linux-gnu)
    endif()
    unset(_rust_arch)
elseif(CARVE_ANDROID)
    # A static library, which needs none of the NDK's tools: the app's link
    # is where Rust's code meets them.
    if(CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a")
        set(_rust_triples aarch64-linux-android)
    elseif(CMAKE_ANDROID_ARCH_ABI STREQUAL "x86_64")
        set(_rust_triples x86_64-linux-android)
    else()
        message(FATAL_ERROR "carve-core: no Rust target for ${CMAKE_ANDROID_ARCH_ABI}")
    endif()
else()
    message(FATAL_ERROR "carve-core is wired up for macOS, iOS, Android, Linux and Windows (MSVC) only")
endif()
# What cargo names the static library.
if(MSVC)
    set(_rust_lib_name carve_core.lib)
else()
    set(_rust_lib_name libcarve_core.a)
endif()

if(CARVE_RUST_PROFILE STREQUAL "dev")
    set(_rust_profile_dir debug)
else()
    set(_rust_profile_dir ${CARVE_RUST_PROFILE})
endif()

set(_rust_libs)
set(_rust_commands)
foreach(_triple IN LISTS _rust_triples)
    list(APPEND _rust_libs "${_rust_dir}/${_triple}/${_rust_profile_dir}/${_rust_lib_name}")
    list(APPEND _rust_commands COMMAND ${CMAKE_COMMAND} -E env --unset=MAKEFLAGS --unset=MFLAGS ${_rust_env}
        "${CARVE_CARGO}" build --lib --quiet --jobs 8 --profile ${CARVE_RUST_PROFILE} --no-default-features
        --manifest-path "${CARVE_CORE_DIR}/Cargo.toml" --target ${_triple} --target-dir "${_rust_dir}")
endforeach()
list(LENGTH _rust_libs _rust_count)
if(_rust_count GREATER 1)
    set(CARVE_RUST_LIB "${_rust_dir}/universal/libcarve_core.a")
    list(APPEND _rust_commands COMMAND ${CMAKE_COMMAND} -E make_directory "${_rust_dir}/universal"
                               COMMAND lipo -create ${_rust_libs} -output "${CARVE_RUST_LIB}")
else()
    set(CARVE_RUST_LIB "${_rust_libs}")
endif()

# Cargo knows what it depends on, but a custom command has to be told:
# every .rs and the manifests, globbed again at each build so a new file
# counts too. Cargo itself then decides how much to rebuild.
file(GLOB_RECURSE _rust_sources CONFIGURE_DEPENDS
    "${CARVE_CORE_DIR}/src/*.rs"
    "${CARVE_CORE_DIR}/Cargo.toml" "${CARVE_CORE_DIR}/Cargo.lock")
add_custom_command(OUTPUT "${CARVE_RUST_LIB}"
    ${_rust_commands}
    DEPENDS ${_rust_sources}
    COMMENT "cargo build carve-core (${_rust_triples}, ${CARVE_RUST_PROFILE})"
    USES_TERMINAL
    VERBATIM)
add_custom_target(carve-core-rust DEPENDS "${CARVE_RUST_LIB}")

# What rustc says the library needs (cargo rustc --crate-type staticlib
# -- --print native-static-libs), less what every program links anyway:
# Accelerate on Apple, for vDSP's FFT (elsewhere carve-core ports JUCE's
# fallback FFT, as JUCE uses there). Built without carve-core's "device"
# feature, so its audio output (cpal) and player are left out: the app
# has its own device.
if(APPLE)
    set(_rust_link "-framework Accelerate")
elseif(MSVC)
    # synchronization: std's Mutex and Condvar wait with WaitOnAddress.
    # rustc links it as a raw-dylib, which a static library does not
    # carry, so --print native-static-libs leaves it out.
    set(_rust_link ntdll userenv ws2_32 dbghelp synchronization)
elseif(CARVE_ANDROID)
    # Threads are in libc there, and the unwinder is clang's own.
    set(_rust_link dl m log)
else()
    set(_rust_link pthread dl m rt util gcc_s)
endif()
add_library(carve-core-rust-lib STATIC IMPORTED GLOBAL)
set_target_properties(carve-core-rust-lib PROPERTIES
    IMPORTED_LOCATION "${CARVE_RUST_LIB}"
    INTERFACE_INCLUDE_DIRECTORIES "${CARVE_CORE_DIR}/include"
    INTERFACE_LINK_LIBRARIES "${_rust_link}")
add_dependencies(carve-core-rust-lib carve-core-rust)

target_sources(carve-kernels PRIVATE
    src/kernels/wavetable/RustWavetableEngine.h
    src/kernels/wavetable/RustWavetableEngine.cpp)
target_link_libraries(carve-kernels PUBLIC carve-core-rust-lib)
unset(_rust_dir)
unset(_rust_env)
unset(_rust_archs)
unset(_rust_triples)
unset(_rust_profile_dir)
unset(_rust_libs)
unset(_rust_commands)
unset(_rust_count)
unset(_rust_sources)
unset(_rust_lib_name)
unset(_rust_link)

# What works out numbers carve-core plays from: an SF2's envelopes as it is
# read, an SFZ's regions laid out, the Kick Designer's curves. Without fused
# multiply-adds (clang makes them by default on arm64), so a song sounds the
# same to the bit whichever machine reads it.
set_source_files_properties(src/kernels/sfz/SfzKernel.cpp src/plugins/SoundFontKernel.cpp src/plugins/GabberKickDsp.cpp
    PROPERTIES COMPILE_OPTIONS "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>")

# The model, sync and plugin sources: everything the three engine targets
# share above the engine, also compiled once.
add_library(carve-core STATIC ${CARVE_CORE_SOURCES})
# The Rust engine rendering a song with this app's plugins (sync/CoreRender.h).
target_sources(carve-core PRIVATE src/sync/CoreRender.h src/sync/CoreRender.cpp src/sync/CoreSong.h src/sync/CoreSong.cpp
    src/sync/ClipCache.h src/sync/ClipCache.cpp src/sync/AudioRecorder.h src/sync/AudioRecorder.cpp
    src/sync/Click.h src/sync/Click.cpp)
target_include_directories(carve-core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
# SYSTEM, and by path rather than by linking the interface targets, so
# the headers' own warnings stay out of a build with JUCE's flags on.
target_include_directories(carve-core SYSTEM PUBLIC
    ${tinysoundfont_SOURCE_DIR})
target_link_libraries(carve-core
    PUBLIC
        carve-engine
        carve-kernels
        carve-instrument-data
    PRIVATE
        carve-sample-songs
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)
carve_link_iconv(carve-core)
carve_strict_warnings(carve-core)

# The JUCE modules (src/JucePch.h), precompiled. Parsing them was most of the
# compile time of every one of our sources that include them, and most of
# what an edit to a header like SongModel.h costs (docs/build-time-profile.md).
# One PCH per target (their definitions differ, so they cannot share one),
# and only for the targets with many sources: carve-sync-tests has one, and a
# PCH there would cost more than it saves.
#
# On by default on the Mac, where it is measured; elsewhere it is off until
# someone measures it there (MSVC's PCH of a header this size wants /Zm).
# Sources that are not plain C++ with the target's own flags do without it:
# Objective-C++ cannot use a C++ PCH, and a source with its own maths flags
# (-ffast-math changes a predefined macro) would not match it.
#
# The PCH is included ahead of every source, so a source that forgets an
# #include of JUCE still builds here; the Linux and Windows
# builds, which have no PCH, are what catch it. -DCARVE_USE_PCH=OFF to see
# it on the Mac.
if(APPLE AND NOT CARVE_IOS AND NOT CMAKE_GENERATOR STREQUAL "Xcode")
    set(_carve_pch_default ON)
else()
    set(_carve_pch_default OFF)
endif()
option(CARVE_USE_PCH "Precompile the JUCE modules for carve-core and the apps" ${_carve_pch_default})
unset(_carve_pch_default)
set_source_files_properties(
    src/voice/VocalModel.cpp src/voice/VocalScore.cpp
    PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
function(carve_skip_pch_for_objcxx target)
    get_target_property(_srcs ${target} SOURCES)
    foreach(_src IN LISTS _srcs)
        if(_src MATCHES "\\.mm$")
            set_source_files_properties(${_src} PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
        endif()
    endforeach()
endfunction()
function(carve_precompile_engine target)
    if(CARVE_USE_PCH)
        target_precompile_headers(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/JucePch.h")
        # The templates the header itself uses, instantiated once in the PCH
        # rather than in every source. CMake asks for this on Clang but not on
        # AppleClang; the flag does nothing on a compile that makes no PCH.
        target_compile_options(${target} PRIVATE
            "$<$<CXX_COMPILER_ID:AppleClang,Clang>:-fpch-instantiate-templates>")
        # What ccache asks of a compile that uses a PCH before it will cache
        # it: no timestamp in the PCH, and the two sloppinesses it cannot
        # check through one. Without them every source of these targets was
        # "could not use precompiled header", compiled every time. Only for
        # these targets: time_macros is wrong for a source that reads
        # __DATE__ or __TIME__, and none here does (JUCE's one is in
        # carve-engine).
        #
        # And the PCH must not cross checkouts the way the rest of the cache
        # does (base_dir, above). It records the absolute path of the
        # cmake_pch.hxx.cxx stub it was made from, in this build directory:
        #   * clang checks that file whenever it reads the PCH, so a PCH made
        #     in another worktree and handed back by the cache failed every
        #     compile here that missed the cache, once that worktree was
        #     deleted. The launcher script makes the PCH with a cache entry
        #     of this checkout's own, and writes <pch>.sum -- the PCH's
        #     inputs, without this checkout's path -- which
        #     pch_external_checksum has ccache hash in place of the PCH, so
        #     the compiles that use it are still shared between checkouts.
        #   * clang lists the stub among the inputs of every compile that
        #     uses the PCH, and ccache keeps that absolute path in its
        #     manifest: another checkout could hit those entries only while
        #     this one exists. The stub is a fixed comment (and in the .sum
        #     besides), so it is left out of the manifest.
        # docs/build-time-profile.md has the details.
        target_compile_options(${target} PRIVATE
            "$<$<CXX_COMPILER_ID:AppleClang,Clang>:SHELL:-Xclang -fno-pch-timestamp>")
        if(CMAKE_CXX_COMPILER_LAUNCHER)
            list(GET CMAKE_CXX_COMPILER_LAUNCHER 0 _carve_launcher)
            get_filename_component(_carve_launcher "${_carve_launcher}" NAME_WE)
            if(_carve_launcher STREQUAL "ccache")
                set_property(TARGET ${target} PROPERTY CXX_COMPILER_LAUNCHER
                    /bin/sh "${PROJECT_SOURCE_DIR}/scripts/ccache-pch-launcher.sh" "${CMAKE_COMMAND}"
                    ${CMAKE_CXX_COMPILER_LAUNCHER}
                    sloppiness=pch_defines,time_macros
                    pch_external_checksum=true
                    "ignore_headers_in_manifest=${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/${target}.dir/cmake_pch.hxx.cxx")
            endif()
        endif()
        # At the end of this directory, so sources added after this call
        # are seen too. (A deferred call's arguments are read when it runs,
        # so the name is put into it now.)
        cmake_language(EVAL CODE
            "cmake_language(DEFER CALL carve_skip_pch_for_objcxx [[${target}]])")
    endif()
endfunction()
carve_precompile_engine(carve-core)

function(carve_configure_target target)
    target_compile_definitions(${target} PRIVATE
        # Per target, which is why only Main.cpp may read them: the libraries
        # above are shared, and have neither.
        JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:${target},JUCE_PRODUCT_NAME>"
        # The full version, pre-release and all, not JUCE_VERSION: that one is
        # the numbers-only form the bundle and the version resource take.
        JUCE_APPLICATION_VERSION_STRING="${CARVE_VERSION}")
    target_link_libraries(${target} PRIVATE
        carve-core
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)
    carve_strict_warnings(${target})
endfunction()

# --- GUI app ---
# JUCE generates platform icons at configure time; regenerate when the PNG changes.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/icon-1024.png")

# CFBundleVersion. The App Store wants a number that goes up with every upload
# of the same version, which the version itself cannot do; scripts/appstore.sh
# passes one. Left alone, it is the version, as it always was.
set(CARVE_BUILD_NUMBER "${PROJECT_VERSION}" CACHE STRING "CFBundleVersion of the app")

# What JUCE's Info.plist does not say by itself, and the App Store reads:
# the category the app is filed under, that it has no encryption to declare
# (its only network use is HTTPS downloads of the sound library through the
# system's own URL loading, which is exempt), and the one
# language the interface is in. The first macOS it runs on is here because a
# Makefile build of JUCE leaves it out, and the store then assumes the oldest
# it knows of.
# CarveVersion is the full version (CARVE_VERSION), which
# CFBundleShortVersionString cannot hold: scripts/release.sh names the DMG
# from it.
set(CARVE_PLIST_TO_MERGE "<plist><dict>
<key>CarveVersion</key><string>${CARVE_VERSION}</string>
<key>ITSAppUsesNonExemptEncryption</key><false/>
<key>CFBundleDevelopmentRegion</key><string>en</string>
<key>CFBundleLocalizations</key><array><string>en</string><string>ja</string></array>")
# Why it would add to the photo library: Save Video, on the share sheet after a
# video's export, stops an app that does not say.
# One scene, whose delegate JUCE (8.0.9 on) names when the app asks for its
# configuration: iPadOS 27 stops an app at launch whose Info.plist declares no
# scene manifest.
if(CARVE_IOS)
    string(APPEND CARVE_PLIST_TO_MERGE "
<key>UIApplicationSceneManifest</key><dict>
<key>UIApplicationSupportsMultipleScenes</key><false/>
<key>UISceneConfigurations</key><dict/>
</dict>
<key>NSPhotoLibraryAddUsageDescription</key><string>Saves the videos you export to your photo library.</string>")
endif()
if(APPLE AND NOT CARVE_IOS)
    string(APPEND CARVE_PLIST_TO_MERGE "
<key>LSApplicationCategoryType</key><string>public.app-category.music</string>
<key>LSMinimumSystemVersion</key><string>${CMAKE_OSX_DEPLOYMENT_TARGET}</string>")
endif()
string(APPEND CARVE_PLIST_TO_MERGE "
</dict></plist>")
# A song double-clicked in the Finder opens in the app; without the type in
# Info.plist the Finder offers the app only through Open With, and nothing
# tells the app which file it was. The iPad has no Finder to ask, and an
# iOS document type needs a UTI declared with it, so the Mac alone.
set(CARVE_DOCUMENT_EXTENSIONS "")
if(APPLE AND NOT CARVE_IOS)
    set(CARVE_DOCUMENT_EXTENSIONS carve)
endif()
set(CARVE_MICROPHONE_TEXT "Records your voice or instrument onto an audio track of your song.")
juce_add_gui_app(carve
    PRODUCT_NAME "Carve DAW"
    BUNDLE_ID    "com.hashrock.carve"
    COMPANY_NAME "hashrock"
    # Finder's Get Info, as well as the About window.
    COMPANY_COPYRIGHT "Copyright (C) 2026 hashrock."
    COMPANY_WEBSITE "https://github.com/hashrock/carve-daw"
    ICON_BIG     "${CMAKE_CURRENT_SOURCE_DIR}/assets/icon-1024.png"
    BUILD_VERSION "${CARVE_BUILD_NUMBER}"
    PLIST_TO_MERGE "${CARVE_PLIST_TO_MERGE}"
    DOCUMENT_EXTENSIONS ${CARVE_DOCUMENT_EXTENSIONS}
    # Asked for when a recording is started, and not before (AudioRecording).
    # In Japanese: assets/ja.lproj/InfoPlist.strings.
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "${CARVE_MICROPHONE_TEXT}"
    # iOS only. An iPad any way up, an iPhone upright, and the app's Documents
    # folder shows in Files so songs can get in and out. The two that would otherwise
    # write a UI... key into the Mac's Info.plist are switched by platform.
    TARGETED_DEVICE_FAMILY "1,2"
    # An iPhone is held upright: its layout (PhoneLayout.h) goes by a narrow
    # screen, and on its side there is no height for either layout.
    IPHONE_SCREEN_ORIENTATIONS UIInterfaceOrientationPortrait
    IPAD_SCREEN_ORIENTATIONS UIInterfaceOrientationPortrait UIInterfaceOrientationPortraitUpsideDown
                             UIInterfaceOrientationLandscapeLeft UIInterfaceOrientationLandscapeRight
    REQUIRES_FULL_SCREEN TRUE
    STATUS_BAR_HIDDEN FALSE
    FILE_SHARING_ENABLED ${CARVE_IOS}
    DOCUMENT_BROWSER_ENABLED ${CARVE_IOS}
    BACKGROUND_AUDIO_ENABLED TRUE)
target_sources(carve PRIVATE
    src/app/Main.cpp
    src/app/LegalNotices.h
    src/app/LongPress.h
    src/app/Haptics.h
    src/app/Localisation.h
    src/app/Translations_ja.h
    src/app/MainComponent.h
    src/app/MainComponentActions.h
    src/app/MessageBoxes.h
    src/app/MainComponent.cpp
    src/app/MainComponentFiles.cpp
    src/app/MainComponentWindows.cpp
    src/app/MainComponentBounce.cpp
    src/app/MainComponentReference.cpp
    src/app/MainComponentUpdates.cpp
    src/app/CoreSongBench.cpp
    src/app/ReturnToStartKeys.h
    src/app/TransportBar.h
    src/app/AudioLoadView.h
    src/app/TransportBar.cpp
    src/app/Transport.h
    src/app/AudioInput.h
    src/app/AudioInput.cpp
    src/app/AudioRecording.h
    src/app/RecordPanel.h
    src/app/AudioRecording.cpp
    src/app/ClipPropertiesPanel.h
    src/app/ClipPropertiesPanel.cpp
    src/app/MissingMediaWindow.h
    src/app/MissingMediaWindow.cpp
    src/app/EffectGraphs.h
    src/app/EffectGraphs.cpp
    src/app/EffectParameterWindow.h
    src/app/WindowSeen.h
    src/app/EffectSlotList.h
    src/app/EffectSlotList.cpp
    src/app/ExportComponent.h
    src/app/ExportComponent.cpp
    src/app/PortraitSettings.cpp
    src/app/QuickVideoComponent.cpp
    src/app/Portraits.cpp
    src/app/PortraitChooser.cpp
    src/app/RenderThread.h
    src/app/RenderJob.h
    src/app/RenderJob.cpp
    src/app/TrackBouncer.h
    src/app/TrackBouncer.cpp
    src/app/BounceProgressWindow.h
    src/app/ExportWindow.h
    src/app/FactoryContent.h
    src/app/FaderLookAndFeel.h
    src/app/DrumPadGrid.h
    src/app/DrumPadGrid.cpp
    src/app/SlateEditor.h
    src/app/SlateEditor.cpp
    src/app/SoundButton.h
    src/app/SoundFontEditor.h
    src/app/SfzEditor.h
    src/app/UtauEditor.h
    src/app/VocalModelEditor.h
    src/app/RecentMediaList.h
    src/app/GeneratorController.h
    src/app/GeneratorController.cpp
    src/app/FlipbookEditor.h
    src/app/GeneratorPianoRoll.h
    src/app/PatternPicker.h
    src/app/GeneratorWindow.h
    src/app/PhoneLayout.h
    src/app/MenuRise.h
    src/app/PhoneScreen.h
    src/app/WindowHost.h
    src/app/WindowTabs.h
    src/app/WindowTabsSettings.h
    src/app/GeneratorSplit.h
    src/app/GeneratorSplitLayout.h
    src/app/KnobFlow.h
    src/app/KnobPanel.h
    src/app/MidiInputController.h
    src/app/MidiInputController.cpp
    src/app/MidiInputs.h
    src/app/MidiInputs.cpp
    src/app/AudioDevices.h
    src/app/AudioDevices.cpp
    src/app/AppSettings.h
    src/app/AppSettings.cpp
    src/app/PanelTooltipWindow.h
    src/app/ChosenFile.h
    src/app/RowMeters.h
    src/app/VolumeFaderPopup.h
    src/app/TrackLabel.h
    src/app/TrackPanel.h
    src/app/TrackPanel.cpp
    src/app/RecordPanel.cpp
    src/app/DetailsPane.h
    src/app/DetailsPane.cpp
    src/app/SongPanes.h
    src/app/SongPanes.cpp
    src/app/ReducedMotion.h
    src/app/ChannelStrip.h
    src/app/ChannelStrip.cpp
    src/app/EffectWindows.h
    src/app/EffectWindows.cpp
    src/app/MixerComponent.h
    src/app/MixerComponent.cpp
    src/app/MixerWindow.h
    src/app/ParameterRows.h
    src/app/PianoRollComponent.h
    src/app/PianoRollLyricEditor.h
    src/app/PianoRollComponent.cpp
    src/app/PianoRollPaint.cpp
    src/app/PianoRollMouse.cpp
    src/app/PianoRollSelection.cpp
    src/app/TransposeMenu.cpp
    src/app/PianoRollNoteSettings.cpp
    src/app/PianoRollSinging.cpp
    src/app/PianoRollDrawing.h
    src/app/PianoRollRuler.h
    src/app/PianoRollRuler.cpp
    src/app/PianoRollVelocityLane.h
    src/app/PianoRollVelocityLane.cpp
    src/app/PhonemeBand.h
    src/app/PhonemeBand.cpp
    src/app/SingBar.h
    src/app/VoiceColourMenu.h
    src/app/PianoRollWindow.h
    src/app/ActionBar.h
    src/app/PluginWindows.h
    src/app/PresetManager.h
    src/app/PresetManager.cpp
    src/app/SelectionModifiers.h
    src/app/Shortcuts.h
    src/app/Shortcuts.cpp
    src/app/AccentColour.h
    src/app/AccentSettings.h
    src/app/SettingsComponent.h
    src/app/SettingsComponent.cpp
    src/app/EditingSettings.h
    src/app/EditingSettings.cpp
    src/app/SettingsWindow.h
    src/app/BrowserPlaces.h
    src/app/SampleBrowser.h
    src/app/SampleBrowser.cpp
    src/app/PlaylistComponent.h
    src/app/PlaylistText.h
    src/app/PlaylistComponent.cpp
    src/app/PlaylistDrags.cpp
    src/app/PlaylistPaint.cpp
    src/app/PlaylistEditing.cpp
    src/app/PlaylistClipboard.cpp
    src/app/PlaylistTempoLane.cpp
    src/app/PlaylistAutomation.cpp
    src/app/PlaylistFileDrop.cpp
    src/app/ShortcutHelpBar.h
    src/app/TimelineView.h
    src/app/TypingKeyboard.h
    src/app/FileChooser.h
    src/app/FileMenu.h
    src/app/SampleSongMenu.h
    src/app/CloseShortcut.h
    src/app/OnScreenKeyboard.h
    src/app/TypingKeyboard.cpp
    src/app/TimeSigSupport.h
    src/app/TouchMetrics.h
    src/app/TouchUi.h
    src/app/FirstFingerWait.h
    src/app/FingerEdit.h
    src/app/TouchSettings.h
    src/app/PencilTaps.h
    src/app/FingerReach.h
    src/app/HoldRing.h
    src/app/OneFinger.h
    src/app/GestureTimer.h
    src/app/SandboxAccess.h
    src/app/SoundLibrary.h
    src/app/SoundLibraryPack.h
    src/app/SoundLibraryPack.cpp
    src/app/SoundLibrary.cpp
    src/app/UpdateFeed.h
    src/app/UpdateFeed.cpp
    src/app/UpdateChecker.h
    src/app/UpdateSettings.h
    src/app/SoundLibraryWindow.h
    src/app/SoundLibraryWindow.cpp
    src/app/GabberKickEditor.cpp
    src/app/ElectricBassEditor.cpp
    src/app/AcousticDrumsEditor.cpp
    src/app/BreakEditor.cpp
    src/app/UtauEditor.cpp
    src/app/WavetableEditor.cpp
    src/app/SoundButton.cpp
    src/app/SoundFontEditor.cpp
    src/app/SfzEditor.cpp
    src/app/DrumSynthEditor.cpp
    src/app/LayoutPage.h
    src/app/LayoutPage.cpp
    src/app/HelpLink.h
    src/app/VocalModelEditor.cpp
    src/app/PianoEditor.cpp
    src/app/BassModelEditor.cpp
    src/app/FlipbookEditor.cpp
    src/app/PianoRollWindow.cpp
    src/app/InstrumentEditors.cpp
    src/app/GeneratorWindow.cpp
    src/app/GeneratorPianoRoll.cpp
    src/app/PatternPicker.cpp
    src/app/PhoneLayout.cpp
    src/app/WindowTabs.cpp
    src/app/AnalyzerWindow.cpp
    src/app/MixCheckView.h
    src/app/MixCheckView.cpp
    src/app/MixCheckWindow.h
    src/app/MixCheckWindow.cpp
    src/app/EffectPreviewFeed.h
    src/app/EffectPreviewSource.h
    src/app/EffectPreviewSource.cpp
    src/app/EffectPreviewGraphs.h
    src/app/EffectPreviewGraphs.cpp
    src/app/EqualiserGraph.cpp
    src/app/AppFiles.h
    src/app/ImportTarget.h)
# Security-scoped bookmarks are Foundation, so the real thing is Objective-C++.
# The Mac's App Sandbox and the iPad, which keeps a file picked in Files
# readable the same way (see claimChosen).
if(APPLE)
    target_sources(carve PRIVATE src/app/PictureFileApple.mm src/app/SandboxAccess.mm src/app/SoundLibraryApple.mm src/app/WindowSeen.mm
        src/app/ReducedMotion.mm src/app/AudioInput.mm)
    target_link_libraries(carve PRIVATE "-framework ImageIO" "-framework AVFoundation")
    # Restarting for a new language (see src/app/Relaunch.h): AppKit, the Mac only.
    if(NOT CARVE_IOS)
        target_sources(carve PRIVATE src/app/Relaunch.mm)
    endif()
else()
    target_sources(carve PRIVATE src/app/PictureFile.cpp src/app/SandboxAccess.cpp src/app/ReducedMotion.cpp)
endif()

# Video export (see src/export/VideoEncoder.h and docs/video-export-xplat.md)
# and AAC / MP3 export (src/export/AudioEncoder.h), from one backend:
# the system's own encoders on the Mac, the iPad and Windows, the user's
# ffmpeg on Linux. Nothing is fetched for any of them. FFMPEG can be chosen
# on the Mac too, to try the Linux path without a Linux machine.
if(APPLE)
    set(_carve_video_default APPLE)
elseif(WIN32)
    set(_carve_video_default MEDIA_FOUNDATION)
elseif(CARVE_ANDROID)
    set(_carve_video_default NONE)
else()
    set(_carve_video_default FFMPEG)
endif()
set(CARVE_VIDEO_ENCODER "${_carve_video_default}" CACHE STRING
    "Video and AAC/MP3 export backend: APPLE, MEDIA_FOUNDATION, FFMPEG or NONE")
set_property(CACHE CARVE_VIDEO_ENCODER PROPERTY STRINGS APPLE MEDIA_FOUNDATION FFMPEG NONE)

function(carve_add_video_encoder target)
    if(CARVE_VIDEO_ENCODER STREQUAL "APPLE")
        target_sources(${target} PRIVATE src/export/VideoEncoderCommon.cpp src/export/VideoEncoderApple.mm
            src/export/AudioEncoderApple.mm)
        target_link_libraries(${target} PRIVATE "-framework AVFoundation" "-framework CoreMedia" "-framework CoreVideo"
            "-framework AudioToolbox")
    elseif(CARVE_VIDEO_ENCODER STREQUAL "MEDIA_FOUNDATION")
        target_sources(${target} PRIVATE src/export/VideoEncoderCommon.cpp src/export/VideoEncoderWindows.cpp
            src/export/AudioEncoderWindows.cpp)
        target_link_libraries(${target} PRIVATE mfplat mfreadwrite mfuuid ole32)
        # The N editions have no mfplat.dll until the Media Feature Pack is
        # installed: imported the usual way, the app would not start there.
        # Delay-loaded, it starts, and VideoEncoderWindows looks first.
        if(MSVC)
            target_link_libraries(${target} PRIVATE delayimp)
            target_link_options(${target} PRIVATE "/DELAYLOAD:mfplat.dll" "/DELAYLOAD:mfreadwrite.dll")
        endif()
    elseif(CARVE_VIDEO_ENCODER STREQUAL "FFMPEG")
        target_sources(${target} PRIVATE src/export/VideoEncoderCommon.cpp src/export/FfmpegVideoPlan.cpp
            src/export/FfmpegProgram.cpp src/export/VideoEncoderFfmpeg.cpp src/export/AudioEncoderFfmpeg.cpp)
    else()
        target_sources(${target} PRIVATE src/export/VideoEncoder.cpp src/export/AudioEncoder.cpp)
    endif()
endfunction()

carve_add_video_encoder(carve)

# The long press's tap (Haptics.h), the menus' window level (MenuLevel.h) and
# a double tap on an Apple Pencil (PencilTaps.h):
# UIKit, so the iPad only.
if(CARVE_IOS)
    target_sources(carve PRIVATE src/app/Haptics.mm src/app/MenuLevel.mm src/app/PencilTaps.mm src/app/PhotosAndSharing.mm)
    target_link_libraries(carve PRIVATE "-framework PhotosUI" "-framework UniformTypeIdentifiers")
endif()
if(CARVE_ANDROID)
    target_sources(carve PRIVATE src/app/AndroidApp.h src/app/AndroidApp.cpp)
    # The name JUCE's Java loads. JNI_OnLoad is in an archive (carve-engine)
    # and called by the system alone: asked for by name, or it is left out.
    set_target_properties(carve PROPERTIES OUTPUT_NAME juce_jni)
    target_link_options(carve PRIVATE "-Wl,-u,JNI_OnLoad")

    # JUCE's half of the app in Java, for Gradle to compile (android/app/
    # build.gradle): from the JUCE this file chose, patches and all.
    set(CARVE_ANDROID_JAVA_DIR "" CACHE PATH "Where Gradle looks for JUCE's Java sources")
    if(CARVE_ANDROID_JAVA_DIR)
        foreach(_carve_java
                juce_core/native/javacore/init juce_core/native/javacore/app juce_gui_basics/native/javaopt/app)
            file(COPY "${juce_SOURCE_DIR}/modules/${_carve_java}/" DESTINATION "${CARVE_ANDROID_JAVA_DIR}")
        endforeach()
    endif()
endif()
carve_configure_target(carve)
carve_precompile_engine(carve)

# The touch (iPad) layout in the desktop build, for looking at it without a
# simulator: see isTouchUi in src/app/TouchMetrics.h. A development aid only;
# nothing that ships sets it.
option(CARVE_FORCE_TOUCH_UI "Build the desktop app with the iPad's touch layout" OFF)
if(CARVE_FORCE_TOUCH_UI)
    target_compile_definitions(carve PRIVATE CARVE_FORCE_TOUCH_UI=1)
endif()

# --- Factory content ---
#
# The drum kit in content/ ships with the app as files rather than as binary
# data: the sample browser browses it, and a pad takes a sample by being
# dragged one, so what these have to be is real files in a real folder.
# Copied on every build -- copy_directory only rewrites what changed -- so
# regenerating the kit (scripts/generate-drums.py) is enough to see it.
#
# The source path is a fallback for anything that runs without the copy having
# happened, which in practice means a scratch program linked against these
# objects; see src/app/FactoryContent.h.
#
# On the two files that read them and no others: an absolute path of this
# checkout on a compile line makes that compile this checkout's alone, so
# ccache could not share it with another worktree (see CARVE_USE_CCACHE).
set_property(SOURCE src/app/Main.cpp src/app/SampleBrowser.cpp
    TARGET_DIRECTORY carve
    APPEND PROPERTY COMPILE_DEFINITIONS
    CARVE_SOURCE_CONTENT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/content"
    # Where About looks when the bundle copy below has not happened yet.
    CARVE_SOURCE_NOTICES_FILE="${CMAKE_CURRENT_SOURCE_DIR}/THIRD_PARTY_NOTICES.txt"
    # Where LIVE() finds the sources it watches (src/app/LiveTweaksWatcher.h).
    CARVE_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")

if(CARVE_IOS)
    # An iOS bundle is flat: no Contents/, the executable at the top.
    set(CARVE_CONTENT_DESTINATION "$<TARGET_BUNDLE_DIR:carve>/Content")
elseif(APPLE)
    set(CARVE_CONTENT_DESTINATION "$<TARGET_BUNDLE_CONTENT_DIR:carve>/Resources/Content")
else()
    set(CARVE_CONTENT_DESTINATION "$<TARGET_FILE_DIR:carve>/Content")
endif()

# An APK's files are Gradle's to pack: android/app/build.gradle takes both.
if(NOT CARVE_ANDROID)
add_custom_command(TARGET carve POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/content" "${CARVE_CONTENT_DESTINATION}"
    COMMENT "Copying the factory content into the app")
endif()

# Beside the factory content: the notices a review of the binary can open,
# in the same two places FactoryContent.h searches, plus the source-tree fallback compiled in above.
if(CARVE_IOS)
    set(CARVE_RESOURCE_DIR "$<TARGET_BUNDLE_DIR:carve>")
elseif(APPLE)
    set(CARVE_RESOURCE_DIR "$<TARGET_BUNDLE_CONTENT_DIR:carve>/Resources")
else()
    set(CARVE_RESOURCE_DIR "$<TARGET_FILE_DIR:carve>")
endif()

if(NOT CARVE_ANDROID)
add_custom_command(TARGET carve POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/THIRD_PARTY_NOTICES.txt"
            "${CARVE_RESOURCE_DIR}/THIRD_PARTY_NOTICES.txt"
    COMMENT "Copying third-party notices into the app")
endif()

# The privacy manifest: no tracking, nothing collected, and the reasons for
# the handful of system calls Apple asks a reason for. In every Apple build,
# since it is as true of the disk image as of the store's copy.
if(APPLE)
    add_custom_command(TARGET carve POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/assets/PrivacyInfo.xcprivacy"
                "${CARVE_RESOURCE_DIR}/PrivacyInfo.xcprivacy"
        COMMENT "Copying the privacy manifest into the app")
    # Why the app asks for what it asks for, in Japanese.
    add_custom_command(TARGET carve POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CARVE_RESOURCE_DIR}/ja.lproj"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/assets/ja.lproj/InfoPlist.strings"
                "${CARVE_RESOURCE_DIR}/ja.lproj/InfoPlist.strings"
        COMMENT "Copying the Japanese permission texts into the app")
endif()

# --- Headless renderer CLI ---
# Console programs, here and in the tests below, are for the desktop only.
if(CARVE_DESKTOP)
juce_add_console_app(carve-render
    PRODUCT_NAME "carve-render")
# The playback checks and SignalPathChecks are tests, but they need a playing
# engine, and carve-render is the console target that already links one.
target_sources(carve-render PRIVATE src/RenderMain.cpp tests/SignalPathChecks.cpp
    tests/ReinitialiseCheck.cpp tests/CorePlaybackCheck.cpp tests/CoreExportCheck.cpp tests/CoreReferences.cpp tests/PresetAudition.cpp tests/UtauResynthesis.cpp tests/WavetableAnalysis.cpp
    tests/WebGenerators.cpp tests/EnglishSinging.cpp tests/VideoExportCheck.cpp tests/InstrumentStressSong.cpp
    # --check-core-export renders through the app's own render jobs.
    src/app/RenderJob.cpp)
target_include_directories(carve-render PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
# --check-reinitialise plays the SoundFont player from TinySoundFont's example font.
target_compile_definitions(carve-render PRIVATE
    CARVE_TEST_SOUNDFONT="${tinysoundfont_SOURCE_DIR}/examples/florestan-subset.sf2"
    # Where the references for the carve-core checks' scenarios are kept
    # (rendered by the engine the app played through before carve-core).
    CARVE_CORE_REFERENCES_FILE="${CMAKE_CURRENT_SOURCE_DIR}/tests/references/core-references.json")
# For --check-video, which writes a short test video with the app's encoder.
carve_add_video_encoder(carve-render)
carve_configure_target(carve-render)
carve_precompile_engine(carve-render)
endif()

# --- Tests ---
#
# On by default. It was off to begin with, on the grounds that a plain build of
# the app has no use for Catch2 or RapidCheck -- but a test suite nobody runs
# without knowing to ask for it is a test suite nobody runs, and the two are a
# rounding error next to the ~300MB JUCE checkout the build needs
# anyway. Turn it off with -DCARVE_BUILD_TESTS=OFF.
#
#   ./run.sh --test                   builds and runs them
#
# ...or by hand:
#
#   cmake -B build-tests -DCMAKE_BUILD_TYPE=Debug
#   cmake --build build-tests --target carve-tests --parallel 8
#   ./build-tests/carve-tests_artefacts/Debug/carve-tests
#
# (run.sh builds it at -O1 instead, with the assertions still on: the DSP tests
# take three times as long at -O0.)
#
# Run the binary rather than ctest: the suites are Catch2 programs with
# options of their own (tags, RC_PARAMS), which ctest would not pass on.
#
# The properties run 100 cases each by default. To lean on them harder, or to
# replay a failure, RapidCheck reads its settings from the environment:
#
#   RC_PARAMS="max_success=20000 max_size=200 seed=1" ...carve-tests
option(CARVE_BUILD_TESTS "Fetch Catch2/RapidCheck and build the test target" ON)

if(CARVE_BUILD_TESTS AND CARVE_DESKTOP)
    FetchContent_Declare(Catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG        v3.9.1
        GIT_SHALLOW    TRUE)

    # RapidCheck has no tagged releases, hence a commit. Its own Catch
    # integration stays off: that one targets Catch2 v2, and rc::check() works
    # from inside a v3 TEST_CASE without it.
    set(RC_ENABLE_CATCH OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(rapidcheck
        GIT_REPOSITORY https://github.com/emil-e/rapidcheck.git
        GIT_TAG        6e8dadfdafa3a74eabb52ead87f8787f72eccd0b)

    FetchContent_MakeAvailable(Catch2 rapidcheck)

    # Their headers as system headers, so JUCE's warning flags (which the sync
    # suite builds with) are not turned on someone else's templates. The
    # SYSTEM option of FetchContent_Declare would say this, but needs 3.25.
    foreach(_carve_dep rapidcheck Catch2)
        get_target_property(_carve_dep_includes ${_carve_dep} INTERFACE_INCLUDE_DIRECTORIES)
        set_target_properties(${_carve_dep} PROPERTIES
            INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${_carve_dep_includes}")
    endforeach()
    unset(_carve_dep)
    unset(_carve_dep_includes)

    # Deliberately not carve_configure_target: what is under test is model-layer
    # arithmetic, document edits, and the piano roll's gesture maths -- none of
    # which reaches the engine, and linking carve-engine would compile the
    # whole of JUCE's audio modules for this one binary. src/app/NoteGestures.h is header-only and
    # free of JUCE, which is what lets a src/app header be tested here at all.
    juce_add_console_app(carve-tests PRODUCT_NAME "carve-tests")
    target_sources(carve-tests PRIVATE
        src/model/SongModel.cpp
        src/model/SongLoad.cpp
        src/model/MediaRefs.cpp
        src/model/PatternModel.cpp
        src/model/NoteModel.cpp
        src/model/GeneratorModel.cpp
        src/model/SingerSwap.cpp
        src/model/BreakModel.cpp
        src/model/EffectModel.cpp
        src/model/PlaylistModel.cpp
        src/model/TempoModel.cpp
        src/model/LegacyInstruments.cpp
        src/model/ModelProblems.cpp
        src/model/SongBundle.cpp
        src/model/Capture.cpp
        src/model/GeneratorTypes.cpp
        src/model/VisualSampler.cpp
        src/model/QuickVideo.cpp
        src/model/VisualNotes.cpp
        src/visual/Flipbook.cpp
        src/visual/FlipbookImport.cpp
        src/visual/GifDecoder.cpp
        src/visual/MediaCache.cpp
        src/visual/VisualRenderer.cpp
        src/visual/LogoEnding.cpp
        src/visual/Portrait.cpp
        src/visual/PortraitGuess.cpp
        src/visual/PortraitShelf.cpp
        src/visual/PortraitLayers.cpp
        src/visual/PortraitPictures.cpp
        src/visual/VideoChoices.cpp
        src/visual/SongOverlays.cpp
        src/visual/TextFonts.cpp
        src/visual/Spectrum.cpp
        src/base/JapaneseText.cpp
        src/base/ZipReader.cpp
        src/voice/Voicebank.cpp
        src/voice/VoicebankArchive.cpp
        src/voice/SingerMatch.cpp
        src/voice/LyricText.cpp
        src/model/UstImport.cpp
        src/model/UstxImport.cpp
        src/model/UstSongImport.cpp
        src/model/PatternSplit.cpp
        src/model/MidiPatternIO.cpp
        src/model/MidiSongImport.cpp
        src/voice/UtauLayout.cpp
        src/voice/Arpasing.cpp
        src/voice/EnglishLyric.cpp
        src/voice/Korean.cpp
        src/voice/VoiceSynth.cpp
        src/plugins/BreakAnalysis.cpp
        src/plugins/GabberKickDsp.cpp
        src/plugins/BassModel.cpp
        src/plugins/BassModelKernel.cpp
        src/plugins/NoteMonitorKernel.cpp
        src/plugins/MasterAnalyzerKernel.cpp
        src/plugins/ReferencePlayerKernel.cpp
        src/voice/VocalModel.cpp
        src/voice/VocalScore.cpp
        tests/VocalModelVoice.cpp
        src/sync/VorbisComments.cpp
        src/sync/SongTempo.cpp
        src/sync/TempoSequence.cpp
        src/export/FfmpegVideoPlan.cpp
        src/app/SoundLibraryPack.cpp
        src/app/UpdateFeed.cpp
        tests/FfmpegVideoPlanTests.cpp
        tests/LiveTweaksTests.cpp
        tests/BreakSliceProperties.cpp
        tests/GabberKickTests.cpp
        tests/SlateSamplerTests.cpp
        tests/SfzTests.cpp
        tests/UtilityKernelTests.cpp
        tests/DuckerTests.cpp
        tests/GeneratorEditTests.cpp
        tests/SingerSwapTests.cpp
        tests/EffectChainTests.cpp
        tests/WavetableTests.cpp
        tests/BassModelTests.cpp
        tests/CaptureProperties.cpp
        tests/ControllerCurveTests.cpp
        tests/VoicebankTests.cpp
        tests/PortraitTests.cpp
        tests/VoicebankArchiveTests.cpp
        tests/VoiceSynthTests.cpp
        tests/ArpasingTests.cpp
        tests/EnglishLyricTests.cpp
        tests/KoreanTests.cpp
        tests/VisualSamplerTests.cpp
        tests/VisualLayerTests.cpp
        tests/VisualOverlayTests.cpp
        tests/SongBundleTests.cpp
        tests/PlaylistItemTests.cpp
        tests/FlipbookTests.cpp
        tests/FlipbookImportTests.cpp
        tests/FingerTapTests.cpp
        tests/FingerEditTests.cpp
        tests/LocalisationTests.cpp
        tests/LyricTextTests.cpp
        tests/UstImportTests.cpp
        tests/UstSongImportTests.cpp
        tests/SingerMatchTests.cpp
        tests/SingingLineTests.cpp
        tests/VocalModelTests.cpp
        tests/VorbisCommentTests.cpp
        tests/NoteGestureProperties.cpp
        tests/GeneratorSplitTests.cpp
        tests/KnobRangeTests.cpp
        src/plugins/DrumSynthKernel.cpp
        tests/EffectWindowLayoutTests.cpp
        tests/PlayheadFollowerTests.cpp
        tests/SongDropTests.cpp
        tests/BrowserPlacesTests.cpp
        tests/SoundLibraryPackTests.cpp
        tests/UpdateFeedTests.cpp
        tests/NoteClipboardTests.cpp
        tests/KeyNamesTests.cpp
        tests/SongStateProperties.cpp
        tests/SongTimeProperties.cpp
        tests/PatternSplitProperties.cpp
        tests/MidiSongImportTests.cpp)
    target_include_directories(carve-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    # The seeds of the fuzzers, as files to open (PortraitTests).
    target_compile_definitions(carve-tests PRIVATE CARVE_FUZZ_CORPUS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus")
    # The JUCE modules it needs, compiled in a library of their own for the
    # same reason as carve-engine: so their warnings can be switched off
    # without switching off ours.
    add_library(carve-tests-juce STATIC)
    target_compile_definitions(carve-tests-juce PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_STANDALONE_APPLICATION=1)
    # The headless plugin module, not juce_audio_processors: that one brings
    # juce_gui_basics and juce_gui_extra, a third of this library's compile
    # time, and nothing under test draws a window (docs/build-time-profile.md).
    # juce_graphics stays, for juce::Image in src/visual.
    target_link_libraries(carve-tests-juce PRIVATE
        juce::juce_dsp
        juce::juce_audio_formats
        juce::juce_audio_processors_headless
        juce::juce_graphics
        juce::juce_data_structures
        juce::juce_recommended_config_flags)
    target_compile_options(carve-tests-juce PRIVATE -w)
    target_include_directories(carve-tests-juce SYSTEM INTERFACE
        $<TARGET_PROPERTY:carve-tests-juce,INCLUDE_DIRECTORIES>)
    target_compile_definitions(carve-tests-juce INTERFACE
        $<TARGET_PROPERTY:carve-tests-juce,COMPILE_DEFINITIONS>)
    target_link_libraries(carve-tests PRIVATE
        carve-instrument-data
        carve-kernels
        carve-tests-juce
        Catch2::Catch2WithMain
        rapidcheck
        juce::juce_recommended_config_flags)
    carve_link_iconv(carve-tests)
    carve_strict_warnings(carve-tests)

    # The same properties, one layer out: what the sync makes of a song. This
    # one does link the engine -- that is the point of it -- which is why it
    # belongs in the app's own build directory, where carve-engine is compiled
    # already. `./run.sh --test` builds the model-layer suite in build-tests;
    # this one comes with the app:
    #
    #   cmake --build build --target carve-sync-tests --parallel 8
    #   ./build/carve-sync-tests_artefacts/Release/carve-sync-tests
    juce_add_console_app(carve-sync-tests PRODUCT_NAME "carve-sync-tests")
    target_sources(carve-sync-tests PRIVATE tests/SyncProperties.cpp tests/QuintTraceReplay.cpp
        tests/ReloadProperties.cpp
        tests/LiveInputNoteOffs.cpp
        tests/ImportTargetTests.cpp
        tests/PluginHostTests.cpp
        tests/SameBeatOrderTests.cpp
        tests/LoopInfoTests.cpp
        tests/AudioDevicesTests.cpp
        tests/EffectPreviewTests.cpp
        tests/SfzRenderTests.cpp
        # The EQ's picture on its own, dragged (EqualiserGraphTests.cpp).
        tests/EqualiserGraphTests.cpp tests/BusCompressorWindowTests.cpp
        tests/EqualiserDuckTests.cpp
        # What Foresight does not work out while nobody looks.
        tests/ForesightIdleTests.cpp
        src/app/EffectPreviewSource.cpp
        tests/AccentColourTests.cpp
        tests/MultibandTests.cpp
        tests/PressHoldTests.cpp
        # The Flipbook editor on its own: what it saves, and when.
        tests/FlipbookEditorTests.cpp
        src/app/FlipbookEditor.cpp
        src/app/EqualiserGraph.cpp
        src/app/EffectPreviewGraphs.cpp
        # The piano roll on its own, told of a UST import (PianoRollRefreshTests.cpp).
        tests/PianoRollRefreshTests.cpp
        # A take placed in the song, over devices whose delays are known.
        tests/AudioRecorderTests.cpp
        # Notes edited under the playhead, and what still sounds after.
        tests/StuckNoteTests.cpp
        # What stopped people making their first song.
        tests/FirstSongTests.cpp
        tests/GeneratorMenuTests.cpp
        src/app/GeneratorController.cpp
        tests/ShortcutsTests.cpp
        # Settings > Editing on its own: a list scrolled by its buttons.
        tests/EditingSettingsTests.cpp
        src/app/EditingSettings.cpp
        # The File menu in both its places, and Cmd+W.
        tests/FileMenuTests.cpp
        src/app/Shortcuts.cpp
        src/app/PianoRollComponent.cpp
        src/app/PianoRollPaint.cpp
        src/app/PianoRollMouse.cpp
        src/app/PianoRollSelection.cpp
        src/app/TransposeMenu.cpp
        src/app/PianoRollNoteSettings.cpp
        src/app/PianoRollSinging.cpp
        # A track's strip beside the playlist, and the meters and clicks on
        # the playlist's row names (TrackPanelTests.cpp).
        # Where a loop turns round, over the real transport bar.
        tests/LoopTempoTests.cpp
        tests/LoadFailureTests.cpp
        tests/TransportTraceReplay.cpp
        src/app/TransportBar.cpp
        # Two fingers on the roll and the playlist.
        tests/TwoFingerTests.cpp
        tests/TransposeTests.cpp
        tests/TouchTraceReplay.cpp
        tests/TrackPanelTests.cpp
        src/app/ClipPropertiesPanel.cpp
        # Whether the browser is there on a first run.
        tests/SampleBrowserTests.cpp
        tests/SongPanesTests.cpp
        tests/PhoneLayoutTests.cpp
        # Return and Home after a click on the transport bar or the playlist.
        tests/ReturnToStartTests.cpp
        # The CPU load at the top of the window.
        tests/AudioLoadTests.cpp
        tests/TouchMenuTests.cpp
        tests/PortraitLibraryTests.cpp tests/VideoLogoTests.cpp
        tests/PortraitClipTests.cpp
        tests/QuickVideoTests.cpp
        # The export dialog in less room than it asks for, and the opening tempo.
        tests/ExportDialogTests.cpp
        tests/OpeningTempoTests.cpp
        tests/VisualClipPanelTests.cpp
        src/app/MissingMediaWindow.cpp
        src/app/ExportComponent.cpp
        src/app/PortraitSettings.cpp
        src/app/QuickVideoComponent.cpp
        src/app/Portraits.cpp
        src/app/PortraitChooser.cpp
        src/app/RenderJob.cpp
        # Every instrument's Inst tab and effect's window at a phone's width.
        tests/NarrowEditorTests.cpp
        src/app/GeneratorWindow.cpp
        src/app/GeneratorPianoRoll.cpp
        src/app/PianoRollWindow.cpp
        src/app/PatternPicker.cpp
        src/app/PhonemeBand.cpp
        src/app/PianoRollRuler.cpp
        src/app/PianoRollVelocityLane.cpp
        src/app/InstrumentEditors.cpp
        src/app/EffectGraphs.cpp
        src/app/DrumPadGrid.cpp
        src/app/PresetManager.cpp
        src/app/LayoutPage.cpp
        src/app/SoundButton.cpp
        src/app/SlateEditor.cpp
        src/app/DrumSynthEditor.cpp
        src/app/GabberKickEditor.cpp
        src/app/AcousticDrumsEditor.cpp
        src/app/ElectricBassEditor.cpp
        src/app/BreakEditor.cpp
        src/app/UtauEditor.cpp
        src/app/WavetableEditor.cpp
        src/app/SoundFontEditor.cpp
        src/app/SfzEditor.cpp
        src/app/VocalModelEditor.cpp
        src/app/PianoEditor.cpp
        src/app/BassModelEditor.cpp
        tests/PatternLengthTests.cpp
        src/app/PhoneLayout.cpp
        src/app/SampleBrowser.cpp
        src/app/SoundLibrary.cpp
        src/app/SoundLibraryPack.cpp
        # The plain one on macOS too: a test is in no sandbox.
        src/app/SandboxAccess.cpp
        src/app/TrackPanel.cpp
    src/app/RecordPanel.cpp
        src/app/DetailsPane.cpp
        src/app/SongPanes.cpp
        src/app/ChannelStrip.cpp
        src/app/EffectSlotList.cpp
        src/app/PlaylistComponent.cpp
        src/app/PlaylistDrags.cpp
        src/app/PlaylistPaint.cpp
        src/app/PlaylistEditing.cpp
        src/app/PlaylistClipboard.cpp
        src/app/PlaylistTempoLane.cpp
        src/app/PlaylistAutomation.cpp
        src/app/PlaylistFileDrop.cpp
        # The live keyboard path, built again here: LiveInputNoteOffs.cpp
        # drives the app's own MidiInputController (spec/notes.qnt).
        src/app/MidiInputController.cpp
        src/app/MidiInputs.cpp
        # A take from the button to the clip (spec/recording.qnt).
        tests/AudioRecordingTests.cpp
        src/app/AudioRecording.cpp
        src/app/AudioDevices.cpp
        src/app/AppSettings.cpp
        src/app/TypingKeyboard.cpp)
    if(APPLE)
        target_sources(carve-sync-tests PRIVATE src/app/SoundLibraryApple.mm src/app/WindowSeen.mm src/app/PictureFileApple.mm)
        target_link_libraries(carve-sync-tests PRIVATE "-framework ImageIO")
    else()
        target_sources(carve-sync-tests PRIVATE src/app/PictureFile.cpp)
    endif()
    # The export dialog, for its video: encoded for real by the test.
    carve_add_video_encoder(carve-sync-tests)
    carve_configure_target(carve-sync-tests)
    # The Quint traces QuintTraceReplay.cpp replays (scripts/quint-traces.py
    # writes them), read from the checkout rather than copied next to the
    # binary.
    target_compile_definitions(carve-sync-tests PRIVATE
        CARVE_FUZZ_CORPUS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus"
        CARVE_TRACES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/traces"
        # What ships in the app, which carve-core has to play.
        CARVE_FACTORY_CONTENT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/content"
        # The preview's pitch test plays TinySoundFont's example font.
        CARVE_TEST_SOUNDFONT="${tinysoundfont_SOURCE_DIR}/examples/florestan-subset.sf2")
    # Catch2 without its main(): this suite writes its own, so that the engine
    # and JUCE are opened and closed in a scope rather than at atexit. See the
    # note at the bottom of SyncProperties.cpp.
    target_link_libraries(carve-sync-tests PRIVATE Catch2::Catch2 rapidcheck)
endif()

# --- UI playground ---
#
# The app's components one at a time, with made-up data, in a window of their
# own: a story per component in src/playground/stories/, picked from a list,
# or written to a PNG from the command line (--story X --snapshot out.png).
# See docs/ui-playground.md.
#
# The point is a rebuild in seconds, so it does not link carve-core: only the
# JUCE modules a component needs (compiled once, in a library of their own,
# as carve-tests-juce is), the few model sources the stories' components
# read, and the components themselves.
#
#   ./run.sh --playground [--story PhonemeBand] [--snapshot out.png]
#
# which is this, then the binary in carve-playground_artefacts/Release
# (inside carve-playground.app on the Mac):
#
#   cmake --build build --target carve-playground --parallel 8
#
# Off with -DCARVE_BUILD_PLAYGROUND=OFF.
option(CARVE_BUILD_PLAYGROUND "Build the UI playground (carve-playground)" ON)
if(CARVE_BUILD_PLAYGROUND AND CARVE_DESKTOP)
    add_library(carve-playground-juce STATIC)
    target_compile_definitions(carve-playground-juce PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_STANDALONE_APPLICATION=1
        # The app's own switches, which its headers test with #if.
        CARVE_PLUGIN_HOSTING=0
        CARVE_APP_STORE=0)
    target_link_libraries(carve-playground-juce PRIVATE
        juce::juce_audio_utils
        juce::juce_cryptography
        juce::juce_dsp
        juce::juce_recommended_config_flags)
    target_compile_options(carve-playground-juce PRIVATE -w)
    target_include_directories(carve-playground-juce SYSTEM INTERFACE
        $<TARGET_PROPERTY:carve-playground-juce,INCLUDE_DIRECTORIES>)
    target_compile_definitions(carve-playground-juce INTERFACE
        $<TARGET_PROPERTY:carve-playground-juce,COMPILE_DEFINITIONS>)

    juce_add_gui_app(carve-playground
        # No spaces: it is run from the command line more than from Finder.
        PRODUCT_NAME "carve-playground"
        BUNDLE_ID    "com.hashrock.carve.playground"
        COMPANY_NAME "hashrock")

    # Every story file: adding a story is adding a file, with nothing to list here.
    file(GLOB CARVE_PLAYGROUND_STORIES CONFIGURE_DEPENDS
        ${CMAKE_CURRENT_SOURCE_DIR}/src/playground/stories/*.cpp)
    target_sources(carve-playground PRIVATE
        src/playground/PlaygroundMain.cpp
        src/playground/Story.cpp
        # The transport bar's beats and seconds, as the app turns them.
        src/sync/SongTempo.cpp
        src/sync/TempoSequence.cpp
        ${CARVE_PLAYGROUND_STORIES}
        # The components the stories show, where they have a .cpp.
        src/app/PianoRollComponent.cpp
        src/app/PianoRollPaint.cpp
        src/app/PianoRollMouse.cpp
        src/app/PianoRollSelection.cpp
        src/app/TransposeMenu.cpp
        src/app/PianoRollNoteSettings.cpp
        src/app/PianoRollSinging.cpp
        src/app/PianoRollRuler.cpp
        src/app/PianoRollVelocityLane.cpp
        src/app/PianoRollWindow.cpp
        src/app/PhonemeBand.cpp
        src/app/FlipbookEditor.cpp
        src/app/PortraitSettings.cpp
        src/app/QuickVideoComponent.cpp
        src/app/Portraits.cpp
        src/app/PortraitChooser.cpp
        src/app/MissingMediaWindow.cpp
        src/app/DrumPadGrid.cpp
        src/app/ClipPropertiesPanel.cpp
        # The track panel, with a stand-in for the effects' table, which
        # brings every effect's plugin with it (StandInEffectTypes.cpp).
        src/app/TrackPanel.cpp
    src/app/RecordPanel.cpp
        src/app/DetailsPane.cpp
        src/app/PhoneLayout.cpp
        src/app/PatternPicker.cpp
        src/app/SongPanes.cpp
        src/app/ChannelStrip.cpp
        src/app/EffectSlotList.cpp
        src/playground/StandInEffectTypes.cpp
        src/plugins/PluginHost.cpp
        src/app/TransportBar.cpp
        src/app/Shortcuts.cpp
        src/app/EditingSettings.cpp
        src/app/SettingsComponent.cpp
        src/app/MidiInputs.cpp
        src/app/PlaylistComponent.cpp
        src/app/PlaylistDrags.cpp
        src/app/PlaylistPaint.cpp
        src/app/PlaylistEditing.cpp
        src/app/PlaylistClipboard.cpp
        src/app/PlaylistTempoLane.cpp
        src/app/PlaylistAutomation.cpp
        src/app/PlaylistFileDrop.cpp
        src/app/SoundLibrary.cpp
        src/app/SoundLibraryPack.cpp
        src/app/SoundLibraryWindow.cpp
        src/app/SampleBrowser.cpp
        src/app/AppSettings.cpp
        src/app/WavetableEditor.cpp
        src/app/MixCheckView.cpp
        src/app/AnalyzerWindow.cpp
        src/plugins/MasterAnalyzerKernel.cpp   # what it reads
        src/plugins/ReferencePlayer.cpp
        src/app/LayoutPage.cpp
        src/app/EffectPreviewGraphs.cpp   # Foresight's pictures
        src/app/EqualiserGraph.cpp
        src/plugins/EffectPreview.cpp     # what they work out
        # The layout tables the layout stories draw.
        src/plugins/DrumSynthKernel.cpp
        src/plugins/ElectricBassTables.cpp
        src/plugins/AcousticDrumsTables.cpp
        src/plugins/PianoKernel.cpp
        src/plugins/BassModelKernel.cpp
        src/plugins/BassModel.cpp
        src/plugins/VocalModelKernel.cpp
        src/voice/VocalModel.cpp
        src/plugins/NoteMonitorKernel.cpp   # the pads' counts (DrumPadGrid)
        # The Wavetable editor's state, with no engine.
        src/playground/StandaloneWavetable.cpp
        # What those read: the song model and the singer's voicebank.
        src/model/SongModel.cpp
        src/model/SongLoad.cpp
        src/model/MediaRefs.cpp
        src/model/PatternModel.cpp
        src/model/NoteModel.cpp
        src/model/GeneratorModel.cpp
        src/model/SingerSwap.cpp
        src/model/BreakModel.cpp
        src/model/EffectModel.cpp
        src/model/PlaylistModel.cpp
        src/model/TempoModel.cpp
        src/model/LegacyInstruments.cpp
        src/model/GeneratorTypes.cpp
        src/model/PatternSplit.cpp   # the playlist's Split
        src/model/VisualSampler.cpp
        src/model/QuickVideo.cpp
        src/model/VisualNotes.cpp
        src/model/SampleSongs.cpp
        src/model/DemoSong.cpp
        src/visual/Flipbook.cpp
        src/visual/FlipbookImport.cpp
        src/visual/GifDecoder.cpp
        src/visual/MediaCache.cpp
        src/visual/VisualRenderer.cpp
        src/visual/LogoEnding.cpp
        src/visual/Portrait.cpp
        src/visual/PortraitGuess.cpp
        src/visual/PortraitShelf.cpp
        src/visual/PortraitLayers.cpp
        src/visual/PortraitPictures.cpp
        src/visual/VideoChoices.cpp
        src/visual/SongOverlays.cpp
        src/visual/TextFonts.cpp
        src/visual/Spectrum.cpp
        src/base/JapaneseText.cpp
        src/base/ZipReader.cpp
        src/voice/Voicebank.cpp
        src/voice/VoicebankArchive.cpp
        src/voice/SingerMatch.cpp
        src/voice/LyricText.cpp
        src/voice/UtauLayout.cpp
        src/voice/Arpasing.cpp
        src/voice/EnglishLyric.cpp
        src/voice/Korean.cpp
        src/voice/VocalScore.cpp)
    if(APPLE)
        target_sources(carve-playground PRIVATE src/app/SandboxAccess.mm src/app/SoundLibraryApple.mm src/app/PictureFileApple.mm)
        target_link_libraries(carve-playground PRIVATE "-framework ImageIO")
    else()
        target_sources(carve-playground PRIVATE src/app/SandboxAccess.cpp src/app/PictureFile.cpp)
    endif()
    target_include_directories(carve-playground PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(carve-playground PRIVATE
        # The About window's notices and logo, read from the source tree as
        # an unbundled carve build reads them.
        CARVE_SOURCE_NOTICES_FILE="${CMAKE_CURRENT_SOURCE_DIR}/THIRD_PARTY_NOTICES.txt"
        # A picture for the stories that place one on the playlist.
        CARVE_SOURCE_PICTURE="${CMAKE_CURRENT_SOURCE_DIR}/assets/icon-1024.png"
        # Where LIVE() finds the sources it watches.
        CARVE_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}"
        JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:carve-playground,JUCE_PRODUCT_NAME>"
        JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:carve-playground,JUCE_VERSION>")
    if(CARVE_FORCE_TOUCH_UI)
        target_compile_definitions(carve-playground PRIVATE CARVE_FORCE_TOUCH_UI=1)
    endif()
    # Not juce_recommended_config_flags: that is -O3 in Release, and a
    # component on show needs no optimiser -- the compile is the wait. The
    # JUCE library above keeps it, so the framework itself is not slowed.
    target_compile_options(carve-playground PRIVATE
        $<IF:$<CXX_COMPILER_ID:MSVC>,/Od,-O0>)
    # JUCE's headers, parsed once: they are most of every story's compile,
    # and they do not change between one edit and the next.
    target_precompile_headers(carve-playground PRIVATE
        <juce_gui_basics/juce_gui_basics.h>
        <juce_audio_processors/juce_audio_processors.h>
        <juce_audio_utils/juce_audio_utils.h>)
    # Not for its Objective-C++ (SandboxAccess.mm, ...), which cannot use a
    # C++ PCH. With CARVE_USE_PCH on, carve_precompile_engine(carve) marks
    # those same sources, and the mark is the source file's, so it held here
    # too; with it off nothing did, and they failed to compile.
    carve_skip_pch_for_objcxx(carve-playground)
    target_link_libraries(carve-playground PRIVATE
        carve-playground-juce
        carve-kernels
        carve-sample-songs
        juce::juce_recommended_warning_flags)
    carve_link_iconv(carve-playground)
    carve_strict_warnings(carve-playground)
endif()

# carve-core playing a VST3 / AU instrument hosted by JUCE (src/devhost/
# CoreHostProbe.cpp): the experiment that led to carve-core playing the app.
# Its own JUCE with plugin hosting on, whatever CARVE_PLUGIN_HOSTING says.
#
#   cmake --build build --target carve-core-host-probe --parallel 8
if(APPLE AND NOT CARVE_IOS)
    juce_add_gui_app(carve-core-host-probe
        PRODUCT_NAME "carve-core-host-probe"
        BUNDLE_ID    "com.hashrock.carve.core-host-probe"
        COMPANY_NAME "hashrock"
        MICROPHONE_PERMISSION_ENABLED FALSE)
    target_sources(carve-core-host-probe PRIVATE src/devhost/CoreHostProbe.cpp)
    target_compile_definitions(carve-core-host-probe PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_PLUGINHOST_VST3=1
        JUCE_PLUGINHOST_AU=1)
    target_link_libraries(carve-core-host-probe PRIVATE
        juce::juce_audio_utils
        juce::juce_recommended_config_flags
        carve-core-rust-lib)
endif()

# carve-lab: a playground for seeing what a mix knob does without listening
# (src/app/lab/LabComponent.h). A song rendered once keeping its tracks' dry
# signals, then re-rendered from them at every knob turn.
#
#   cmake --build build --target carve-lab --parallel 8
#   build/carve-lab_artefacts/Release/carve-lab.app/Contents/MacOS/carve-lab <song.carve>
if(CARVE_DESKTOP)
    juce_add_gui_app(carve-lab
        PRODUCT_NAME "carve-lab"
        BUNDLE_ID    "com.hashrock.carve.lab"
        COMPANY_NAME "hashrock"
        MICROPHONE_PERMISSION_ENABLED FALSE)
    target_sources(carve-lab PRIVATE src/app/lab/LabMain.cpp src/app/lab/LabComponent.cpp)
    carve_configure_target(carve-lab)
    carve_precompile_engine(carve-lab)
endif()

# --- Fuzzing ---
#
# libFuzzer targets for the parsers and decoders (a .carve, a .ust, MIDI, GIF,
# a voicebank's text files), and a replay of each that runs their corpora as
# regression tests with any compiler. Off by default: scripts/fuzz.sh turns it
# on in a build directory of its own (build-fuzz), with a clang that has
# libFuzzer. See fuzz/CMakeLists.txt and docs/DEVELOPMENT.md.
option(CARVE_BUILD_FUZZERS "Build the fuzz targets (fuzz/) and their corpus replays" OFF)
if(CARVE_BUILD_FUZZERS AND CARVE_DESKTOP)
    add_subdirectory(fuzz)
endif()
