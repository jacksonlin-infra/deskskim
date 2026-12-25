#!/bin/bash
set -euo pipefail

if [[ $# -ne 3 ]]; then
  echo "Usage: bash package_macos.sh <fork-work-dir> <Qt-prefix> <output.dmg|output.zip>" >&2
  exit 2
fi
work=$(cd "$1" && pwd)
qt=$(cd "$2" && pwd)
output=$3
here=$(cd "$(dirname "$0")" && pwd)
scratch=$(mktemp -d "$work/bundle.XXXXXXXX")
trap 'rm -rf -- "$scratch"' EXIT
bundle="$scratch/DeskSkim.app"
ditto "$work/build/bin/DeskSkim.app" "$bundle"
version=$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=\([0-9]*\.[0-9]*\.[0-9]*\)\..*/\1/p' "$work/build/CMakeCache.txt")
test -n "$version"
plutil -replace CFBundleShortVersionString -string "$version" "$bundle/Contents/Info.plist"
plutil -replace CFBundleVersion -string "$version" "$bundle/Contents/Info.plist"
"$qt/bin/macdeployqt" "$bundle" \
  "-executable=$bundle/Contents/MacOS/deskskim-core" \
  "-executable=$bundle/Contents/MacOS/deskskim-clipboard" \
  "-executable=$bundle/Contents/MacOS/deskskim-audio-receiver" \
  "-executable=$bundle/Contents/MacOS/deskskim-audio-sender" \
  "-executable=$bundle/Contents/MacOS/deskskim-phone"
# Every line icon, switch and menu arrow is an SVG. Without this plugin they are silently blank.
for part in PlugIns/imageformats/libqsvg.dylib Frameworks/QtSvg.framework; do
  if [[ ! -e $bundle/Contents/$part ]]; then
    echo "Missing $part in the package. Install the Qt SVG module." >&2
    exit 1
  fi
done
# Without the text macOS refuses to let DeskSkim capture the sound of this Mac, and does not even ask.
plutil -extract NSAudioCaptureUsageDescription raw -o /dev/null "$bundle/Contents/Info.plist"
# The README promises macOS 12. Without a deployment target the programs are built for the macOS version of this computer.
for program in "$bundle"/Contents/MacOS/*; do
  minimum=$(vtool -show-build "$program" | awk '$1 == "minos" { print $2; exit }')
  if [[ $minimum != 12.0 ]]; then
    echo "$program is built for macOS $minimum. Build it with CMAKE_OSX_DEPLOYMENT_TARGET=12.0." >&2
    exit 1
  fi
done
# The functions for it came with macOS 14.2. A program that needs them does not start on an older one.
for program in "$bundle"/Contents/MacOS/*; do
  symbols=$(nm -m "$program")
  if grep "undefined" <<< "$symbols" | grep "ProcessTap\|CATapDescription" | grep -v " weak "; then
    echo "$program would not start on macOS versions before 14.2." >&2
    exit 1
  fi
done
# Include the headless platform used by development smoke tests.
cp "$qt/plugins/platforms/libqoffscreen.dylib" "$bundle/Contents/PlugIns/platforms/"
frameworks="$bundle/Contents/Frameworks"
receiver="$bundle/Contents/MacOS/deskskim-audio-receiver"
linked_crypto=$(awk -F= '/^OPENSSL_CRYPTO_LIBRARY:FILEPATH=/{print substr($0, index($0,"=")+1); exit}' "$work/build/CMakeCache.txt")
openssl_runtime=${DESKSKIM_MACOS_OPENSSL_RUNTIME:-$(dirname "$linked_crypto")}
read -r -a architectures <<< "$(lipo -archs "$receiver")"
for library in libcrypto.3.dylib libssl.3.dylib; do
  if [[ ! -f $openssl_runtime/$library ]]; then
    echo "Missing $library. Set DESKSKIM_MACOS_OPENSSL_RUNTIME to the matching OpenSSL 3 dynamic library directory." >&2
    exit 1
  fi
  lipo -verify_arch "${architectures[@]}" "$openssl_runtime/$library"
  cp -L "$openssl_runtime/$library" "$frameworks/$library"
  chmod u+w "$frameworks/$library"
  install_name_tool -id "@rpath/$library" "$frameworks/$library"
done
crypto_dependency=$(otool -L "$frameworks/libssl.3.dylib" | awk '$1 ~ /\/libcrypto\.3\.dylib$/ { print $1; exit }')
if [[ -z $crypto_dependency ]]; then
  echo "The packaged OpenSSL 3 libraries must come from the same build." >&2
  exit 1
fi
install_name_tool -change "$crypto_dependency" '@loader_path/libcrypto.3.dylib' "$frameworks/libssl.3.dylib"
resources="$bundle/Contents/Resources"
mkdir -p "$resources/licenses/Qt" "$resources/docs"
cp -R "$work/src/LICENSES" "$resources/licenses/Deskflow"
cp "$work/src/LICENSE" "$resources/licenses/Deskflow/LICENSE"
cp "$here"/licenses/*.txt "$resources/licenses/"
cp "$qt"/sbom/{qtbase,qtsvg,qttranslations}-6.9.3.spdx "$resources/licenses/Qt/"
cp "$work/src/docs/"{Readme,HelpMain,Configuration,Issues,Security}.md "$resources/docs/"
codesign --force --deep --sign "${APPLE_CODESIGN_DEV:--}" --timestamp=none "$bundle"
codesign --verify --deep --strict "$bundle"
if [[ " ${architectures[*]} " == *" $(uname -m) "* ]]; then
  env -u DYLD_LIBRARY_PATH -u DYLD_FALLBACK_LIBRARY_PATH "$receiver" --check-tls
fi
mkdir -p "$(dirname "$output")"
if [[ $output == *.dmg ]]; then
  # The release installer: open the disk image and drag DeskSkim onto Applications.
  disk="$scratch/disk"
  mkdir "$disk"
  ditto "$bundle" "$disk/DeskSkim.app"
  ln -s /Applications "$disk/Applications"
  hdiutil create -quiet -volname "DeskSkim $version" -srcfolder "$disk" -fs HFS+ -format UDZO -ov "$scratch/DeskSkim.dmg"
  hdiutil verify -quiet "$scratch/DeskSkim.dmg"
  mv "$scratch/DeskSkim.dmg" "$output"
else
  ditto -c -k --keepParent "$bundle" "$scratch/DeskSkim.zip"
  mv "$scratch/DeskSkim.zip" "$output"
fi
