#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")"

if [[ "${1:-}" == "test" ]]; then
    echo "==> Building & running Switcher core unit tests..."
    mkdir -p build
    clang++ -std=c++17 -O2 -Wall -Wextra -Wpedantic core/switcher_core.cpp tests/core_tests.cpp -o build/core_tests
    ./build/core_tests
    exit 0
fi

APP_NAME="Switcher"
APP_BUNDLE="dist/${APP_NAME}.app"
MACOS_DIR="${APP_BUNDLE}/Contents/MacOS"
RES_DIR="${APP_BUNDLE}/Contents/Resources"

echo "==> Preparing ${APP_BUNDLE}..."
rm -rf "${APP_BUNDLE}"
mkdir -p "${MACOS_DIR}" "${RES_DIR}"

COMMON_FLAGS=(
    -std=c++17
    -O3
    -Wall
    -Wextra
    -fobjc-arc
    -mmacosx-version-min=11.0
    -framework Cocoa
    -framework Carbon
    -framework CoreGraphics
    -framework ApplicationServices
    -framework AVFoundation
)

echo "==> Compiling Universal Binary (arm64 + x86_64)..."
if clang++ "${COMMON_FLAGS[@]}" -arch arm64 -arch x86_64 \
    core/switcher_core.cpp macos/main_macos.mm \
    -o "${MACOS_DIR}/${APP_NAME}"; then
    echo "    Built Universal Binary (arm64 + x86_64)"
    lipo -info "${MACOS_DIR}/${APP_NAME}" || true
else
    if [[ -n "${CI:-}" ]]; then
        echo "[ERROR] Universal Binary build failed in CI!" >&2
        exit 1
    fi
    echo "    Universal SDK unavailable, building for host architecture ($(uname -m))..."
    clang++ "${COMMON_FLAGS[@]}" \
        core/switcher_core.cpp macos/main_macos.mm \
        -o "${MACOS_DIR}/${APP_NAME}"
fi

strip -x "${MACOS_DIR}/${APP_NAME}" || true

cp macos/Info.plist "${APP_BUNDLE}/Contents/Info.plist"
cp resources/exceptions.txt resources/games.txt resources/switch.wav resources/on.wav resources/off.wav "${RES_DIR}/"

echo "==> Signing ${APP_BUNDLE} (ad-hoc)..."
codesign --force --deep --sign - "${APP_BUNDLE}"

echo "==> Creating release archive dist/Switcher-macos-universal.zip..."
ditto -c -k --sequesterRsrc --keepParent "${APP_BUNDLE}" "dist/Switcher-macos-universal.zip"

echo "[OK] Done! App bundle: ${APP_BUNDLE}"