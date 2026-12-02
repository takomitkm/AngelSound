#!/usr/bin/env bash
# Build the SAF fault-injection provider APK.
#
# Not part of the app build: run this on a machine with an Android SDK, then
#   adb install -r build/saf-fault-provider-debug.apk
# Pick "SAF Faults" in AngelSound's Folder dialog, then switch the injected
# fault with:
#   adb shell am start -a moe.aimo.saffault.SET -e fault write_throw
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
cd "$here"

if [ -z "${ANDROID_HOME:-}${ANDROID_SDK_ROOT:-}" ]; then
    echo "ANDROID_HOME / ANDROID_SDK_ROOT is not set; point it at an SDK with platform 35" >&2
    exit 1
fi

# Reuse the app's Gradle wrapper so both build with the same Gradle version.
../android/gradlew -p "$here" :app:assembleDebug "$@"

apk="src/build/outputs/apk/debug/app-debug.apk"
mkdir -p build
cp -f "$apk" build/saf-fault-provider-debug.apk
echo "built: $here/build/saf-fault-provider-debug.apk"
