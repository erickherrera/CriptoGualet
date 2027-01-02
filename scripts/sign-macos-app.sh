#!/usr/bin/env bash
# Inside-out Apple Developer ID code signing for CriptoGualet.app (and optional DMG).
#
# Usage:
#   scripts/sign-macos-app.sh <path/to/CriptoGualet.app> <signing-identity>
#
# Signs nested dynamic libraries, Qt plugins, and frameworks before sealing the
# top-level app bundle with Hardened Runtime and a secure timestamp, as required
# by Apple's notary service.

set -euo pipefail

if [ "$#" -ne 2 ]; then
  echo "Usage: $0 <path/to/App.app> <signing-identity>" >&2
  exit 1
fi

APP_PATH="$1"
IDENTITY="$2"

if [ ! -d "$APP_PATH" ]; then
  echo "ERROR: App bundle not found: $APP_PATH" >&2
  exit 1
fi

sign_item() {
  local target="$1"
  codesign \
    --force \
    --options runtime \
    --timestamp \
    --sign "$IDENTITY" \
    "$target"
}

echo "Stripping extended attributes from $APP_PATH..."
xattr -cr "$APP_PATH"

# 1. Sign all nested shared libraries and Qt plugins (.dylib / .so) first
echo "Signing nested dylibs and plugins..."
while IFS= read -r -d '' lib; do
  sign_item "$lib"
done < <(find "$APP_PATH/Contents" -type f \( -name "*.dylib" -o -name "*.so" \) -print0 | sort -z)

# 2. Sign nested framework bundles
if [ -d "$APP_PATH/Contents/Frameworks" ]; then
  echo "Signing nested frameworks..."
  while IFS= read -r -d '' fw; do
    sign_item "$fw"
  done < <(find "$APP_PATH/Contents/Frameworks" -maxdepth 1 -type d -name "*.framework" -print0 | sort -z)
fi

# 3. Sign any auxiliary executables inside Contents/MacOS other than the main binary
MAIN_BIN="$(defaults read "$APP_PATH/Contents/Info.plist" CFBundleExecutable 2>/dev/null || true)"
if [ -d "$APP_PATH/Contents/MacOS" ]; then
  while IFS= read -r -d '' exe; do
    if [ "$(basename "$exe")" != "$MAIN_BIN" ]; then
      sign_item "$exe"
    fi
  done < <(find "$APP_PATH/Contents/MacOS" -maxdepth 1 -type f -perm -111 -print0 | sort -z)
fi

# 4. Sign the top-level application bundle last
echo "Signing application bundle: $APP_PATH"
sign_item "$APP_PATH"

# 5. Strict verification
echo "Verifying code signature..."
codesign --verify --deep --strict --verbose=2 "$APP_PATH"
echo "Signed and verified: $APP_PATH"
