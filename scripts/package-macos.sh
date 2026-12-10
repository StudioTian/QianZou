#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
arch=${1:?Pass x64 or arm64}
case "$arch" in x64) cpu=x86_64;; arm64) cpu=arm64;; *) exit 2;; esac
build="$PWD/build/macos-$arch"
version=$(cat "$build/qianzou-version.txt")
dist="$PWD/dist"
mkdir -p "$dist"
prefix="$dist/QianZou-$version-macos-$arch"
stage=$(mktemp -d "$build/package.XXXXXXXX")
keychain="$stage/signing.keychain-db"
cleanup() {
    if [[ -f "$keychain" ]]; then security delete-keychain "$keychain"; fi
    rm -rf -- "$stage"
}
trap cleanup EXIT
app="$stage/image/QianZou.app"
mkdir "$stage/image"
ditto "$build/QianZou.app" "$app"
for exe in QianZou qianzou_pluginhost qianzou_pluginscan; do lipo "$app/Contents/MacOS/$exe" -verify_arch "$cpu"; done
cp README.md LICENSE "$build/NOTICES.txt" "$app/Contents/Resources/"
real_sign=false
if [[ -n "${MACOS_CERT_P12:-}" && -n "${MACOS_CERT_PASSWORD:-}" && -n "${APPLE_ID:-}" &&
      -n "${APPLE_TEAM_ID:-}" && -n "${APPLE_APP_PASSWORD:-}" ]]; then
    real_sign=true
    password=$(openssl rand -hex 32)
    security create-keychain -p "$password" "$keychain"
    security unlock-keychain -p "$password" "$keychain"
    printf '%s' "$MACOS_CERT_P12" | base64 -D > "$stage/cert.p12"
    security import "$stage/cert.p12" -k "$keychain" -P "$MACOS_CERT_PASSWORD" -T /usr/bin/codesign
    security set-key-partition-list -S apple-tool:,apple:,codesign: -s -k "$password" "$keychain" >/dev/null
    identity=$(security find-identity -v -p codesigning "$keychain" | awk '/Developer ID Application:/ {print $2;exit}')
    test -n "$identity"
    sign=(codesign --force --keychain "$keychain" --timestamp --options runtime -s "$identity")
    for helper in qianzou_pluginscan qianzou_pluginhost; do
        # Both helpers load plugins signed by other developers.
        "${sign[@]}" --entitlements packaging/macos/host-entitlements.plist "$app/Contents/MacOS/$helper"
    done
    "${sign[@]}" "$app"
    ditto -c -k --keepParent "$app" "$stage/notarize.zip"
    auth=(--apple-id "$APPLE_ID" --team-id "$APPLE_TEAM_ID" --password "$APPLE_APP_PASSWORD")
    xcrun notarytool submit "$stage/notarize.zip" "${auth[@]}" --wait
    xcrun stapler staple "$app"
else
    for exe in qianzou_pluginscan qianzou_pluginhost; do codesign --force -s - "$app/Contents/MacOS/$exe"; done
    codesign --force --deep -s - "$app"
fi
codesign --verify --deep --strict "$app"
ditto -c -k --keepParent "$app" "$prefix-portable.zip"
ln -s /Applications "$stage/image/Applications"
hdiutil create -ov -format UDZO -volname "QianZou $version" -srcfolder "$stage/image" "$prefix-setup.dmg"
if [[ "$real_sign" == true ]]; then
    codesign --force --keychain "$keychain" --timestamp -s "$identity" "$prefix-setup.dmg"
    xcrun notarytool submit "$prefix-setup.dmg" "${auth[@]}" --wait
    xcrun stapler staple "$prefix-setup.dmg"
fi
