#!/bin/sh
# Builds dist/Chicken.exe (Windows) and dist/Chicken.app (macOS, universal) on any Linux or macOS machine.
# Needs: Zig (https://ziglang.org) and rcodesign (https://crates.io/crates/apple-codesign)
# Usage: sh build.sh        optional: ZIG=/path/to/zig RCODESIGN=/path/to/rcodesign OUT=/output/folder
set -e
cd "$(dirname "$0")"
ZIG=${ZIG:-zig}
RCODESIGN=${RCODESIGN:-rcodesign}
OUT=${OUT:-dist}
TMP=$(mktemp -d)
CORE="src/model.c src/behavior.c src/ground.c"
FLAGS="-O3 -s -ffast-math -Wno-macro-redefined"
mkdir -p "$OUT"

$ZIG rc assets/chicken.rc "$TMP/chicken.res"
$ZIG cc -target x86_64-windows-gnu $FLAGS -municode -Wl,--subsystem,windows src/windows.c $CORE \
    "$TMP/chicken.res" -o "$TMP/Chicken.exe" -luser32 -lgdi32 -lshell32 -ladvapi32 & P1=$!
$ZIG cc -target aarch64-macos.11.0 $FLAGS -fblocks src/macos.c $CORE -o "$TMP/arm64" & P2=$!
$ZIG cc -target x86_64-macos.11.0 $FLAGS -fblocks src/macos.c $CORE -o "$TMP/x86_64" & P3=$!
wait $P1; wait $P2; wait $P3

cp "$TMP/Chicken.exe" "$OUT/Chicken.exe"
APP="$OUT/Chicken.app/Contents"
mkdir -p "$APP/MacOS" "$APP/Resources"
$RCODESIGN macho-universal-create "$TMP/arm64" "$TMP/x86_64" -o "$APP/MacOS/Chicken"
chmod 755 "$APP/MacOS/Chicken"
cp assets/Info.plist "$APP/"
cp assets/chicken.icns "$APP/Resources/"
$RCODESIGN sign "$OUT/Chicken.app"   # ad-hoc signature, no Apple developer account needed
rm -r "$TMP"
