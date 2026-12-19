#!/usr/bin/env bash
# Test the product executable using only a new headless compositor and a synthetic PNG.
set -eu
exec </dev/null
ulimit -c 0
if [[ ${1:-} != --inside ]]; then
  sdk=$(realpath "${1:?SDK cache}")
  program=$(realpath "${2:?DeskSkim clipboard binary}")
  fixture=$(realpath "${3:?synthetic RGBA test card}")
  script=$(realpath "$0")
  root=$(mktemp -d /tmp/deskskim-clip-test.XXXXXX)
  trap 'rm -rf --one-file-system -- "$root"' EXIT
  mkdir -p "$root"/{home,config,data,lab,run}
  chmod 700 "$root/run"
  echo '<labwc_config></labwc_config>' > "$root/lab/rc.xml"
  unset DISPLAY WAYLAND_DISPLAY XAUTHORITY SWAYSOCK HYPRLAND_INSTANCE_SIGNATURE
  export HOME="$root/home" XDG_CONFIG_HOME="$root/config" XDG_DATA_HOME="$root/data" XDG_RUNTIME_DIR="$root/run"
  export PATH="$sdk/sdk/usr/bin:$PATH" LD_LIBRARY_PATH="$sdk/sdk/usr/lib"
  export WLR_BACKENDS=headless WLR_RENDERER=gles2 WLR_RENDER_DRM_DEVICE=/dev/dri/renderD129
  export DESKSKIM_TEST_PROGRAM="$program" DESKSKIM_TEST_FIXTURE="$fixture" DESKSKIM_TEST_ROOT="$root"
  dbus-run-session -- timeout 35 labwc -C "$root/lab" -S "bash '$script' --inside" > "$root/log" 2>&1 || true
  if [[ ! -f $root/pass ]]; then tail -30 "$root/log"; exit 1; fi
  cat "$root/pass"
  exit 0
fi
root=$DESKSKIM_TEST_ROOT
program=$DESKSKIM_TEST_PROGRAM
fixture=$DESKSKIM_TEST_FIXTURE
[[ $root == /tmp/deskskim-clip-test.* && $HOME == "$root/home" && $XDG_RUNTIME_DIR == "$root/run" && -S $XDG_RUNTIME_DIR/$WAYLAND_DISPLAY ]]
unset DISPLAY
trap 'labwc --exit >/dev/null 2>&1 || true' EXIT
export QT_QPA_PLATFORM=wayland QT_ACCESSIBILITY=0 QT_NO_GLIB=1
"$program" --copy-image "$fixture"
wl-paste --list-types | grep -Fx image/png
"$program" --save-image "$root/saved.png"
magick "$fixture" -depth 8 RGBA:"$root/reference.rgba"
magick "$root/saved.png" -depth 8 RGBA:"$root/saved.rgba"
cmp "$root/reference.rgba" "$root/saved.rgba"
printf 'file://%s\r\n' "$fixture" | wl-copy --type text/uri-list
if "$program" --save-image "$root/saved.png"; then exit 1; fi
magick "$root/saved.png" -depth 8 RGBA:"$root/after.rgba"
cmp "$root/after.rgba" "$root/reference.rgba"
echo "isolated Wayland: PNG published, read from another process and RGBA matched; URI rejected, saved file preserved" > "$root/pass"
