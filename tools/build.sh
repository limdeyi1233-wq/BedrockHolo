#!/usr/bin/env bash
# Builds libbedrockholo.so for arm64-v8a and packs dist/bedrockholo.levipack.
# Usage: tools/build.sh [path-to-android-ndk]
set -euo pipefail
cd "$(dirname "$0")/.."

NDK="${1:-${ANDROID_NDK_HOME:-${ANDROID_NDK_ROOT:-${ANDROID_NDK_LATEST_HOME:-}}}}"
if [[ -z "$NDK" || ! -f "$NDK/build/cmake/android.toolchain.cmake" ]]; then
  echo "Android NDK not found: pass its path or set ANDROID_NDK_HOME" >&2
  exit 1
fi

cmake -S . -B build-android -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-28 \
  -DANDROID_STL=c++_shared \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-android --target bedrockholo

rm -rf dist/pack && mkdir -p dist/pack
cp manifest.json dist/pack/
cp build-android/libbedrockholo.so dist/pack/
"$NDK"/toolchains/llvm/prebuilt/*/bin/llvm-strip --strip-unneeded dist/pack/libbedrockholo.so
rm -f dist/bedrockholo.levipack
(cd dist/pack && python3 -c "import zipfile,sys; z=zipfile.ZipFile('../bedrockholo.levipack','w',zipfile.ZIP_DEFLATED); [z.write(f) for f in sys.argv[1:]]; z.close()" manifest.json libbedrockholo.so)
echo "Built dist/bedrockholo.levipack"
