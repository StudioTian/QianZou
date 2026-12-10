#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
case "$(uname -m)" in aarch64|arm64) arch=arm64;; x86_64) arch=x64;; *) exit 2;; esac
build="$PWD/build/linux-$arch"
version=$(cat "$build/qianzou-version.txt")
dist="$PWD/dist"
mkdir -p "$dist"
stage=$(mktemp -d "$build/package.XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT
cmake --install "$build" --component Runtime --prefix "$stage/AppDir/usr"
cpack --config "$build/CPackConfig.cmake" -B "$stage/packages"
for ext in deb rpm; do
    file="QianZou-$version-linux-$arch-setup.$ext"
    cp "$stage/packages/$file" "$dist/$file"
done
# Extraction mode also works on hosted runners without FUSE.
export APPIMAGE_EXTRACT_AND_RUN=1 VERSION="$version"
export OUTPUT="$dist/QianZou-$version-linux-$arch-portable.AppImage"
cp resources/icon/QianZou.png "$stage/org.studiotian.QianZou.png"
linuxdeploy --appdir "$stage/AppDir" --desktop-file "$build/org.studiotian.QianZou.desktop" \
    --icon-file "$stage/org.studiotian.QianZou.png" --output appimage
test -s "$OUTPUT"
