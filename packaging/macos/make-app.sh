#!/bin/sh
# Run after cmake --build: packaging/macos/make-app.sh build/macos-release
set -eu
build=${1:?pass the CMake build directory}
here=$(cd "$(dirname "$0")" && pwd)
stage=$(mktemp -d "$build/package.XXXXXXXX")
trap 'rm -rf "$stage"' EXIT
cmake --install "$build" --prefix "$stage"
version=$("$stage/offroad-recomp" --version)
version=${version#Offroad Recomp }

app="$build/Offroad Recomp.app"
contents="$app/Contents"
res="$contents/Resources"
mkdir -p "$contents/MacOS" "$contents/Frameworks" "$res"
cp "$stage/offroad-recomp" "$contents/MacOS/"
cp "$stage/libtcc.dylib" "$contents/Frameworks/"
# SDL_GetBasePath points to Resources in a bundle. Keep the same lookup as the CLI.
ln -sf ../Frameworks/libtcc.dylib "$res/libtcc.dylib"
cp "$stage"/LICENSE-*.txt "$stage/THIRD_PARTY_NOTICES.md" "$stage/README.md" "$res/"

icons="$stage/AppIcon.iconset"
mkdir "$icons"
for size in 16 32 128 256 512; do
    sips -z "$size" "$size" "$here/../icon-512.png" --out "$icons/icon_${size}x${size}.png" >/dev/null
    if [ "$size" -lt 512 ]; then
        pixels=$((size * 2))
        sips -z "$pixels" "$pixels" "$here/../icon-512.png" --out "$icons/icon_${size}x${size}@2x.png" >/dev/null
    fi
done
iconutil -c icns "$icons" -o "$res/AppIcon.icns"

cat > "$contents/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleIdentifier</key><string>io.github.offroadrecomp</string>
    <key>CFBundleName</key><string>Offroad Recomp</string>
    <key>CFBundleExecutable</key><string>offroad-recomp</string>
    <key>CFBundlePackageType</key><string>APPL</string>
    <key>CFBundleIconFile</key><string>AppIcon</string>
    <key>CFBundleShortVersionString</key><string>$version</string>
    <key>CFBundleVersion</key><string>$version</string>
    <key>NSHighResolutionCapable</key><true/>
    <key>NSLocalNetworkUsageDescription</key><string>Race with other players on your local network.</string>
    <key>NSBluetoothAlwaysUsageDescription</key><string>Use Bluetooth game controllers.</string>
</dict>
</plist>
EOF
codesign --force --sign - "$contents/Frameworks/libtcc.dylib"
codesign --force --sign - "$app"
codesign --verify --deep --strict "$app"
echo "Built $app"
