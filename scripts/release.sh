#!/bin/sh
# Build the Windows release archive in dist/.
# Usage: sh scripts/release.sh [version]
set -eu

version=$(printf '%s' "${1:-dev}" | tr '/ ' '--')
libusbVersion=1.0.30
libusbSha256=7fb1dfec805b97983763d7d0ae244320da12add1003d4249c96cc4d586398c79
libusbURL=https://github.com/libusb/libusb

root=$(cd "$(dirname "$0")/.." && pwd)
work="$root/build/release"
name="iclinkctl-$version-windows-x64"

# Rebuild everything so that no stale binary ends up in the archive.
make -C "$root" clean
rm -f "$root/bin/iclinkctl.exe" "$root/bin/iclinkctl-gui.exe"
mkdir -p "$work/libusb-mingw/include/libusb-1.0" "$work/libusb-mingw/lib"

cd "$work"
curl -fsSL -o libusb.7z \
  "$libusbURL/releases/download/v$libusbVersion/libusb-$libusbVersion.7z"
echo "$libusbSha256  libusb.7z" | sha256sum -c -
7z x libusb.7z -olibusb include MinGW64/static >/dev/null
cp libusb/include/libusb.h libusb-mingw/include/libusb-1.0/
cp libusb/MinGW64/static/libusb-1.0.a libusb-mingw/lib/

make -C "$root" windows windows-gui \
  LIBUSB_ROOT="$work/libusb-mingw" LDFLAGS=-s

mkdir -p "$name/docs" "$root/dist"
cp "$root/bin/iclinkctl.exe" "$root/bin/iclinkctl-gui.exe" \
  "$root/README.md" "$root/COPYING" "$name/"
cp "$root"/docs/* "$name/docs/"
curl -fsSL -o "$name/COPYING.libusb" \
  "https://raw.githubusercontent.com/libusb/libusb/v$libusbVersion/COPYING"

rm -f "$root/dist/$name.zip"
7z a -tzip "$root/dist/$name.zip" "$name" >/dev/null
echo "created dist/$name.zip"
