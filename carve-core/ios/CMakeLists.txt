# Carve Core Probe: an iPad app around carve-core's static library.
#
#   ios/build.sh device     build, install and launch on the connected iPad
#   ios/build.sh sim        the same on a simulator
#
# The Rust library is built by build.sh (cargo) before this project, for the
# SDK being built; CMake only links it.
cmake_minimum_required(VERSION 3.22)
project(CarveCoreProbe LANGUAGES C OBJC)

set(CARVE_CORE_LIB "" CACHE FILEPATH "libcarve_core.a for this SDK")

file(GLOB SONGS "${CMAKE_CURRENT_SOURCE_DIR}/../songs/*.json")

add_executable(CarveCoreProbe MACOSX_BUNDLE main.m ${SONGS})
set_source_files_properties(${SONGS} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)

target_include_directories(CarveCoreProbe PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../include")
target_compile_options(CarveCoreProbe PRIVATE -fobjc-arc -Wall -Wextra)
target_link_libraries(CarveCoreProbe PRIVATE
    "${CARVE_CORE_LIB}"
    "-framework UIKit" "-framework AVFoundation" "-framework AudioToolbox"
    "-framework CoreAudio" "-framework Accelerate" "-framework Foundation" "-framework QuartzCore")

set_target_properties(CarveCoreProbe PROPERTIES
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist"
    XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "com.hashrock.carve-core-probe"
    XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "2"
    XCODE_ATTRIBUTE_IPHONEOS_DEPLOYMENT_TARGET "16.0"
    XCODE_ATTRIBUTE_INFOPLIST_FILE "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist")
