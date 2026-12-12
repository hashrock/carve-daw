#!/usr/bin/env bash
#
# Package a Linux build as a distributable tar.gz archive.
#
# Usage:
#   ./scripts/package-linux.sh                    # Package from build-linux/
#   ./scripts/package-linux.sh build-custom       # Package from a custom build dir
#
# The archive is created in dist/ as carve-daw-linux-x86_64.tar.gz

set -euo pipefail

cd "$(dirname "$0")/.."

BUILD_DIR="${1:-build-linux}"
CONFIG="${2:-Release}"

if [[ ! -f "$BUILD_DIR/carve_artefacts/$CONFIG/Carve DAW" ]]; then
    echo "Error: Could not find built binary at $BUILD_DIR/carve_artefacts/$CONFIG/Carve DAW"
    echo "Please build first: cmake -B $BUILD_DIR -DCMAKE_BUILD_TYPE=$CONFIG -DCARVE_RUST_WAVETABLE=ON && cmake --build $BUILD_DIR --target carve carve-render --parallel $(nproc)"
    exit 1
fi

# carve-core (the Rust engine) is in every release build, as release.sh checks
# for the Mac. No grep -q: under pipefail, nm cut off by a closed pipe fails.
if ! nm "$BUILD_DIR/carve_artefacts/$CONFIG/Carve DAW" | grep " T carve_engine_free$" > /dev/null; then
    echo "Error: the app has no carve-core in it: configure with -DCARVE_RUST_WAVETABLE=ON"
    exit 1
fi

VERSION=$(grep 'project(CarveDAW VERSION' CMakeLists.txt | sed 's/.*VERSION \([0-9.]*\).*/\1/')
DIST_NAME="carve-daw-${VERSION}-linux-x86_64"

echo "Packaging Carve DAW $VERSION for Linux..."

rm -rf "dist/$DIST_NAME"
mkdir -p "dist/$DIST_NAME"

# Copy main binary
cp "$BUILD_DIR/carve_artefacts/$CONFIG/Carve DAW" "dist/$DIST_NAME/"

# Copy headless renderer if it exists
if [[ -f "$BUILD_DIR/carve-render_artefacts/$CONFIG/carve-render" ]]; then
    cp "$BUILD_DIR/carve-render_artefacts/$CONFIG/carve-render" "dist/$DIST_NAME/"
fi

# Copy resources
cp -r "$BUILD_DIR/carve_artefacts/$CONFIG/Content" "dist/$DIST_NAME/"
cp "$BUILD_DIR/carve_artefacts/$CONFIG/THIRD_PARTY_NOTICES.txt" "dist/$DIST_NAME/"
cp "$BUILD_DIR/carve_artefacts/$CONFIG/powered-by-tracktion-engine.png" "dist/$DIST_NAME/"

# Copy documentation
cp README.md "dist/$DIST_NAME/"
cp LICENSE "dist/$DIST_NAME/"

# Create the archive
cd dist
tar -czvf "${DIST_NAME}.tar.gz" "$DIST_NAME"

echo ""
echo "Created: dist/${DIST_NAME}.tar.gz"
echo ""
echo "To install, extract the archive and run:"
echo "  tar -xzf ${DIST_NAME}.tar.gz"
echo "  cd $DIST_NAME"
echo "  ./Carve\\ DAW"
