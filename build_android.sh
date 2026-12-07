#!/usr/bin/env bash
# build_android.sh -- builds wave mode game libraries for Android (UNTESTED)
#
# Run from the root of your hlsdk-portable fork, inside a GitHub Codespace
# (or any Linux machine):
#
#     chmod +x build_android.sh
#     ./build_android.sh
#
# It: installs the Android NDK, adds wave mode to the source (apply_wave_mode.py),
# builds for 64-bit and 32-bit ARM phones, and zips the results into
# wavemod-libs.zip.
#
# Take a screenshot or copy the last 30 lines if anything fails.

set -u
ROOT="$(pwd)"
GAMEDIR="wavemod"
ABIS="arm64-v8a armeabi-v7a"
NDK_VERSION="26.1.10909125"
ANDROID_HOME="${ANDROID_HOME:-$HOME/android-sdk}"
export ANDROID_HOME

step() { echo; echo "=== $* ==="; }

step "1/5  Installing tools"
sudo apt-get update -y
sudo apt-get install -y cmake ninja-build unzip zip wget openjdk-17-jdk python3 || {
    echo "Tool install failed"; exit 1; }

step "2/5  Installing the Android NDK (this downloads about 1 GB)"
if [ ! -d "$ANDROID_HOME/ndk/$NDK_VERSION" ]; then
    mkdir -p "$ANDROID_HOME/cmdline-tools"
    cd /tmp
    wget -q "https://dl.google.com/android/repository/commandlinetools-linux-11076708_latest.zip" -O cmdtools.zip || {
        echo "Could not download the Android command line tools"; exit 1; }
    unzip -q -o cmdtools.zip -d "$ANDROID_HOME/cmdline-tools"
    rm -rf "$ANDROID_HOME/cmdline-tools/latest"
    mv "$ANDROID_HOME/cmdline-tools/cmdline-tools" "$ANDROID_HOME/cmdline-tools/latest"
    yes | "$ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager" --licenses > /dev/null
    "$ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager" "ndk;$NDK_VERSION" || {
        echo "NDK install failed"; exit 1; }
    cd "$ROOT"
fi
NDK="$ANDROID_HOME/ndk/$NDK_VERSION"
echo "NDK: $NDK"

step "3/5  Adding wave mode to the source"
python3 apply_wave_mode.py || { echo "Fix the edits above, then run this again"; exit 1; }

step "4/5  Building"
rm -rf out
mkdir -p out
OK=""
for ABI in $ABIS; do
    echo "--- $ABI ---"
    cmake -S . -B "build-$ABI" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
        -DANDROID_ABI="$ABI" \
        -DANDROID_PLATFORM=android-21 \
        -DCMAKE_BUILD_TYPE=Release \
        -D64BIT=ON \
        -DGAMEDIR="$GAMEDIR" \
        -DCMAKE_INSTALL_PREFIX="$ROOT/out/$ABI" \
    && cmake --build "build-$ABI" --target install \
    && OK="$OK $ABI" \
    || echo "!!! $ABI failed. Scroll up for the first error."
done

step "5/5  Packaging"
echo "Built for:${OK:- (nothing)}"
if [ -z "$OK" ]; then
    echo "Nothing built. Copy the first error message from above."
    exit 1
fi
find out -name "*.so" -print
rm -f wavemod-libs.zip
zip -r wavemod-libs.zip out > /dev/null
echo
echo "Done. Download wavemod-libs.zip from the file list on the left:"
echo "long-press or right-click it, then Download."
