#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Assemble a native DeskSkim package on Ubuntu 24.04.
set -euo pipefail

if [[ $# -ne 8 ]]; then
  printf 'Usage: %s BUILD QT LIBEI_PREFIX LIBPORTAL_PREFIX LIBEI_SOURCE LIBPORTAL_SOURCE ICU_LICENSE OUTPUT.deb\n' "$0" >&2
  exit 2
fi

build=$(realpath "$1")
qt=$(realpath "$2")
ei=$(realpath "$3")
portal=$(realpath "$4")
ei_source=$(realpath "$5")
portal_source=$(realpath "$6")
icu_license=$(realpath "$7")
output=$(realpath -m "$8")
here=$(dirname "$(realpath "${BASH_SOURCE[0]}")")
arch=$(dpkg --print-architecture)
. /etc/os-release
if [[ $ID != ubuntu || $VERSION_ID != 24.04 || $arch != amd64 ]]; then
  printf 'Build the amd64 package on Ubuntu 24.04.\n' >&2
  exit 2
fi

work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
stage=$work/package
prefix=$stage/opt/deskskim
mkdir -p "$stage"/{DEBIAN,usr/bin,usr/share/applications} "$work/debian" "$prefix/lib"
cmake --install "$build" --strip --prefix "$prefix"

bins=("$prefix"/bin/{deskskim,deskskim-core,deskskim-clipboard,deskskim-audio-receiver,deskskim-audio-sender,deskskim-phone})
for program in "${bins[@]}"; do
  test -x "$program"
done

install -d "$prefix/plugins/platforms"
for platform in qxcb qwayland-generic qwayland-egl qoffscreen qminimal; do
  install -m 644 "$qt/plugins/platforms/lib$platform.so" "$prefix/plugins/platforms/"
done
for category in platforminputcontexts xcbglintegrations wayland-decoration-client \
    wayland-graphics-integration-client wayland-shell-integration imageformats iconengines tls; do
  if [[ -d $qt/plugins/$category ]]; then
    install -d "$prefix/plugins/$category"
    cp "$qt/plugins/$category/"*.so "$prefix/plugins/$category/"
  fi
done
test -f "$prefix/plugins/tls/libqopensslbackend.so"
test -f "$prefix/plugins/imageformats/libqsvg.so" # icons, switches and menu arrows
mapfile -d '' plugins < <(find "$prefix/plugins" -type f -name '*.so' -print0)

# Resolve the SDK's runtime libraries by SONAME, including each shipped plugin.
# Use the system libraries for the other dependencies.
for elf in "${bins[@]}" "${plugins[@]}"; do
  links=$(LD_LIBRARY_PATH="$qt/lib:$portal/lib:$ei/lib" ldd "$elf")
  if [[ $links == *'not found'* ]]; then
    printf '%s\n%s\n' "$elf" "$links" >&2
    exit 1
  fi
  while read -r name arrow path rest; do
    [[ $arrow == '=>' ]] || continue
    case "$path" in
      "$qt/lib/"*|"$portal/lib/"*|"$ei/lib/"*)
        if [[ ! -f $prefix/lib/$name ]]; then
          install -m 644 "$path" "$prefix/lib/$name"
        fi
        ;;
    esac
  done <<< "$links"
done

printf '[Paths]\nPrefix=..\nPlugins=plugins\nTranslations=share/qt6/translations\n' > "$prefix/bin/qt.conf"
install -d "$prefix/share/qt6/translations"
cp "$qt/translations/"{qt,qtbase}_*.qm "$prefix/share/qt6/translations/"

licenses=$prefix/share/licenses/deskskim
install -m 644 "$here/licenses/"*.txt "$licenses/"
install -m 644 "$ei_source/COPYING" "$licenses/libei.txt"
install -m 644 "$portal_source/COPYING" "$licenses/libportal.txt"
install -m 644 "$icu_license" "$licenses/ICU.txt"
for module in qtbase qtsvg qttranslations qtwayland; do
  install -m 644 "$qt/sbom/$module-6.9.3.spdx" "$licenses/"
done

appid=io.github.jacksonlin-infra.deskskim
install -Dm644 "$here/product-ui/app-icon.png" \
  "$stage/usr/share/icons/hicolor/512x512/apps/$appid.png"
ln -s /opt/deskskim/bin/deskskim "$stage/usr/bin/deskskim"
desktop=$stage/usr/share/applications/$appid.desktop
cat > "$desktop" <<EOF
[Desktop Entry]
Type=Application
Name=DeskSkim
Comment=Share a keyboard and mouse across devices
Comment[zh_CN]=在设备之间共享键盘和鼠标
Exec=/opt/deskskim/bin/deskskim
Icon=$appid
Terminal=false
Categories=Utility;
Keywords=keyboard;mouse;sharing;
EOF
desktop-file-validate "$desktop"

# Derive minimum system library versions from the release binaries and plugins.
cat > "$work/debian/control" <<'EOF'
Source: deskskim
Section: utils
Maintainer: DeskSkim Developers

Package: deskskim
Architecture: any
Description: Keyboard and mouse sharing utility
EOF
dependencies=$(
  cd "$work"
  dpkg-shlibdeps -O --ignore-missing-info -l"$prefix/lib" \
    "${bins[@]}" "${plugins[@]}" "$prefix/lib/"*.so.* |
    sed -n 's/^shlibs:Depends=//p'
)
test -n "$dependencies"
cat > "$stage/DEBIAN/control" <<EOF
Package: deskskim
Version: 0.3.0
Architecture: $arch
Section: utils
Priority: optional
Maintainer: DeskSkim Developers
Installed-Size: $(du -sk "$stage" | cut -f1)
Depends: $dependencies, libpipewire-0.3-0t64, pipewire-bin, zip
Recommends: wireplumber, xdg-desktop-portal
Description: Keyboard and mouse sharing utility
 Share a keyboard, mouse, and clipboard between trusted computers.
 Built for Ubuntu 24.04 with Wayland and X11 support.
EOF

mkdir -p "$(dirname "$output")"
dpkg-deb --root-owner-group --build "$stage" "$output"
