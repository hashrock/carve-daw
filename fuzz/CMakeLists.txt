# --- Fuzz targets ---
#
# The parsers and decoders that read what a user hands the app -- a .carve,
# a .ust, a MIDI file, a GIF, a UTAU voicebank's text files, an .sfz -- each behind
# one LLVMFuzzerTestOneInput in targets/. None of them reaches the engine,
# so, like carve-tests, they link the JUCE modules they need and the model
# sources they read; and carve-core, which some of them ask.
#
# Each target is built twice:
#
#   carve-fuzz-<name>          against libFuzzer, for finding new inputs.
#                              Only where the compiler has it: Homebrew's
#                              clang has, Apple's has not. scripts/fuzz.sh
#                              configures build-fuzz with the former.
#   carve-fuzz-<name>-replay   against ReplayMain.cpp, which runs the files
#                              it is given once each: the corpus in
#                              corpus/<name> as a regression test, with any
#                              compiler (and the CI's).
#
# Both under AddressSanitizer and UndefinedBehaviorSanitizer unless
# CARVE_FUZZ_SANITIZE is off: a fuzzer without them finds only what crashes
# outright, and a replay without them would pass an input that once read
# past the end of a buffer. -fno-sanitize-recover makes UB stop the run, as
# a crash does, so it is a finding and not a line in a log.
#
# Adding one: a targets/<Name>Fuzz.cpp, a line in the list below, and a seed
# or two in corpus/<name>. See docs/DEVELOPMENT.md (ファジング).

option(CARVE_FUZZ_SANITIZE "Build the fuzz targets under ASan and UBSan" ON)

include(CheckCXXSourceCompiles)
set(CMAKE_REQUIRED_FLAGS "-fsanitize=fuzzer")
set(CMAKE_REQUIRED_LINK_OPTIONS "-fsanitize=fuzzer")
check_cxx_source_compiles(
    "#include <cstdint>
     #include <cstddef>
     extern \"C\" int LLVMFuzzerTestOneInput (const uint8_t*, size_t) { return 0; }"
    CARVE_HAVE_LIBFUZZER)
unset(CMAKE_REQUIRED_FLAGS)
unset(CMAKE_REQUIRED_LINK_OPTIONS)

if(NOT CARVE_HAVE_LIBFUZZER)
    message(STATUS "No libFuzzer in ${CMAKE_CXX_COMPILER}: building only the corpus replays (carve-fuzz-*-replay)")
endif()

set(_carve_fuzz_compile_flags -g -fno-omit-frame-pointer)
set(_carve_fuzz_link_flags)

if(CARVE_FUZZ_SANITIZE)
    list(APPEND _carve_fuzz_compile_flags -fsanitize=address,undefined -fno-sanitize-recover=undefined)
    list(APPEND _carve_fuzz_link_flags -fsanitize=address,undefined)
endif()

# Coverage instrumentation for everything a fuzzer links, JUCE included: the
# XML, MIDI and zip readers that the inputs reach first are JUCE's, and a
# fuzzer that cannot see their branches cannot steer through them.
if(CARVE_HAVE_LIBFUZZER)
    list(APPEND _carve_fuzz_compile_flags -fsanitize=fuzzer-no-link)
    list(APPEND _carve_fuzz_link_flags -fsanitize=fuzzer-no-link)
endif()

# The JUCE modules the parsers need, in a library of their own as
# carve-tests-juce is, and compiled with the same instrumentation.
add_library(carve-fuzz-juce STATIC EXCLUDE_FROM_ALL)
target_compile_definitions(carve-fuzz-juce PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_STANDALONE_APPLICATION=1)
target_link_libraries(carve-fuzz-juce PRIVATE
    juce::juce_dsp
    juce::juce_audio_formats
    juce::juce_audio_processors_headless
    juce::juce_graphics
    juce::juce_data_structures
    juce::juce_recommended_config_flags)
target_compile_options(carve-fuzz-juce PRIVATE -w ${_carve_fuzz_compile_flags})
target_include_directories(carve-fuzz-juce SYSTEM INTERFACE
    $<TARGET_PROPERTY:carve-fuzz-juce,INCLUDE_DIRECTORIES>)
target_compile_definitions(carve-fuzz-juce INTERFACE
    $<TARGET_PROPERTY:carve-fuzz-juce,COMPILE_DEFINITIONS>)

# Our sources the targets reach, compiled once for all of them; each target
# links what it uses of them.
add_library(carve-fuzz-sources STATIC EXCLUDE_FROM_ALL
    ${CMAKE_SOURCE_DIR}/src/model/SongModel.cpp
    ${CMAKE_SOURCE_DIR}/src/model/SongLoad.cpp
    ${CMAKE_SOURCE_DIR}/src/model/MediaRefs.cpp
    ${CMAKE_SOURCE_DIR}/src/model/PatternModel.cpp
    ${CMAKE_SOURCE_DIR}/src/model/NoteModel.cpp
    ${CMAKE_SOURCE_DIR}/src/model/GeneratorModel.cpp
    ${CMAKE_SOURCE_DIR}/src/model/SingerSwap.cpp
    ${CMAKE_SOURCE_DIR}/src/model/BreakModel.cpp
    ${CMAKE_SOURCE_DIR}/src/model/EffectModel.cpp
    ${CMAKE_SOURCE_DIR}/src/model/PlaylistModel.cpp
    ${CMAKE_SOURCE_DIR}/src/model/TempoModel.cpp
    ${CMAKE_SOURCE_DIR}/src/model/LegacyInstruments.cpp
    ${CMAKE_SOURCE_DIR}/src/model/GeneratorTypes.cpp
    ${CMAKE_SOURCE_DIR}/src/model/ModelProblems.cpp
    ${CMAKE_SOURCE_DIR}/src/model/MidiPatternIO.cpp
    ${CMAKE_SOURCE_DIR}/src/model/MidiSongImport.cpp
    ${CMAKE_SOURCE_DIR}/src/model/PatternSplit.cpp
    ${CMAKE_SOURCE_DIR}/src/model/UstImport.cpp
    ${CMAKE_SOURCE_DIR}/src/model/UstxImport.cpp
    ${CMAKE_SOURCE_DIR}/src/model/UstSongImport.cpp
    ${CMAKE_SOURCE_DIR}/src/base/JapaneseText.cpp
    ${CMAKE_SOURCE_DIR}/src/base/ZipReader.cpp
    ${CMAKE_SOURCE_DIR}/src/voice/Voicebank.cpp
    ${CMAKE_SOURCE_DIR}/src/voice/VoicebankArchive.cpp
    ${CMAKE_SOURCE_DIR}/src/voice/SingerMatch.cpp
    ${CMAKE_SOURCE_DIR}/src/voice/UtauLayout.cpp
    ${CMAKE_SOURCE_DIR}/src/voice/Arpasing.cpp
    ${CMAKE_SOURCE_DIR}/src/voice/EnglishLyric.cpp
    ${CMAKE_SOURCE_DIR}/src/voice/Korean.cpp
    ${CMAKE_SOURCE_DIR}/src/voice/LyricText.cpp
    ${CMAKE_SOURCE_DIR}/src/voice/VocalScore.cpp
    ${CMAKE_SOURCE_DIR}/src/visual/GifDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/visual/Flipbook.cpp
    ${CMAKE_SOURCE_DIR}/src/visual/FlipbookImport.cpp
    ${CMAKE_SOURCE_DIR}/src/visual/Portrait.cpp
    ${CMAKE_SOURCE_DIR}/src/visual/PortraitGuess.cpp
    ${CMAKE_SOURCE_DIR}/src/visual/PortraitLayers.cpp
    ${CMAKE_SOURCE_DIR}/src/visual/PortraitPictures.cpp
    ${CMAKE_SOURCE_DIR}/src/kernels/sfz/SfzFile.cpp
    ${CMAKE_SOURCE_DIR}/src/kernels/sfz/SfzKernel.cpp)
target_include_directories(carve-fuzz-sources PUBLIC ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(carve-fuzz-sources PUBLIC ${_carve_fuzz_compile_flags})
target_link_options(carve-fuzz-sources INTERFACE ${_carve_fuzz_link_flags})
target_link_libraries(carve-fuzz-sources
    PUBLIC
        carve-fuzz-juce
        carve-instrument-data
        carve-core-rust-lib   # reads lyrics and voicebanks; plays the SFZ target's instrument
    PRIVATE
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)
carve_link_iconv(carve-fuzz-sources)

set(CARVE_FUZZ_TARGETS
    song        # targets/SongFuzz.cpp       .carve (Song::fromXml and the load's fix-ups)
    ust         # targets/UstFuzz.cpp        .ust import into a UTAU pattern
    ustx        # targets/UstxFuzz.cpp       an OpenUtau project (YAML), begun as a song
    midi        # targets/MidiFuzz.cpp       MIDI import into a pattern, and as a song
    gif         # targets/GifFuzz.cpp        animated GIFs and flipbooks
    voicebank   # targets/VoicebankFuzz.cpp  oto.ini, prefix.map, character.txt/.yaml
    zip         # targets/ZipFuzz.cpp        a voicebank's zip: its names, its entries, the install
    sfz         # targets/SfzFuzz.cpp        an SFZ instrument's text, then played
    psd         # targets/PsdFuzz.cpp        a character drawn in layers, put together
    portrait)   # targets/PortraitFuzz.cpp   a singer's portrait in its zip, found and drawn

add_custom_target(carve-fuzzers)
add_custom_target(carve-fuzz-replays)

foreach(_carve_fuzz IN LISTS CARVE_FUZZ_TARGETS)
    string(SUBSTRING "${_carve_fuzz}" 0 1 _carve_first)
    string(TOUPPER "${_carve_first}" _carve_first)
    string(SUBSTRING "${_carve_fuzz}" 1 -1 _carve_rest)
    set(_carve_source "${CMAKE_CURRENT_SOURCE_DIR}/targets/${_carve_first}${_carve_rest}Fuzz.cpp")

    add_executable(carve-fuzz-${_carve_fuzz}-replay EXCLUDE_FROM_ALL
        ${_carve_source} ${CMAKE_CURRENT_SOURCE_DIR}/ReplayMain.cpp)
    target_link_libraries(carve-fuzz-${_carve_fuzz}-replay PRIVATE
        carve-fuzz-sources
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)
    add_dependencies(carve-fuzz-replays carve-fuzz-${_carve_fuzz}-replay)

    if(CARVE_HAVE_LIBFUZZER)
        add_executable(carve-fuzz-${_carve_fuzz} EXCLUDE_FROM_ALL ${_carve_source})
        target_link_libraries(carve-fuzz-${_carve_fuzz} PRIVATE
            carve-fuzz-sources
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)
        target_link_options(carve-fuzz-${_carve_fuzz} PRIVATE -fsanitize=fuzzer)
        add_dependencies(carve-fuzzers carve-fuzz-${_carve_fuzz})
    endif()
endforeach()

unset(_carve_first)
unset(_carve_rest)
unset(_carve_source)
unset(_carve_fuzz)
