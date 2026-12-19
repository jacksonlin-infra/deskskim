#!/bin/bash
# Bundle the standalone image utility for testing, with its own Qt runtime.
set -eu
binary=${1:?pass built deskskim-clipboard executable}
deploy=${2:?pass macdeployqt path}
output=${3:?pass output directory}
mkdir -p "$output"
stage=$(mktemp -d "$output/.clipboard-stage.XXXXXX")
app="$stage/DeskSkim Clipboard.app"
mkdir -p "$app/Contents/MacOS"
cp "$binary" "$app/Contents/MacOS/deskskim-clipboard"
cat > "$app/Contents/Info.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleIdentifier</key><string>io.github.jacksonlin-infra.deskskim.clipboard</string>
<key>CFBundleName</key><string>DeskSkim Clipboard</string>
<key>CFBundleExecutable</key><string>deskskim-clipboard</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>0.1.0</string>
<key>CFBundleVersion</key><string>1</string>
</dict></plist>
PLIST
here=$(cd "$(dirname "$0")" && pwd)
notices="$app/Contents/Resources/licenses"
mkdir -p "$notices/Qt"
cp "$here"/../../src/fork/licenses/Qt-*.txt "$notices/"
sdk=$(cd "$(dirname "$deploy")/.." && pwd)
cp "$sdk"/sbom/{qtbase,qtsvg,qttranslations}-6.9.3.spdx "$notices/Qt/"
"$deploy" "$app" -no-strip -always-overwrite -codesign=-
codesign --verify --deep --strict "$app"
archive="$stage/DeskSkim-Clipboard-macOS.zip"
ditto -c -k --norsrc --keepParent "$app" "$archive"
mv "$archive" "$output/DeskSkim-Clipboard-macOS.zip"
# This temporary directory was created above and contains only the assembled copy.
rm -rf -- "$stage"
