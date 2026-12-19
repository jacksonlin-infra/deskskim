#!/usr/bin/env bash
# Exercise the packaged GUI via its Edit menu on an independent virtual desktop.
set -euo pipefail
if [[ ${1:-} != --inside ]]; then
  package=$(realpath "${1:?directory with bin/deskskim}")
  script=$(realpath "$0")
  exec bwrap --unshare-all --new-session --die-with-parent --clearenv \
    --ro-bind /usr /usr --symlink usr/bin /bin --symlink usr/lib /lib --symlink usr/lib /lib64 \
    --dir /etc --ro-bind /etc/fonts /etc/fonts --ro-bind /etc/passwd /etc/passwd \
    --ro-bind /etc/group /etc/group --ro-bind /etc/ld.so.cache /etc/ld.so.cache \
    --ro-bind /etc/machine-id /etc/machine-id --proc /proc --dev /dev --tmpfs /tmp \
    --dir /home --dir /home/test --ro-bind "$package" /app --ro-bind "$script" /smoke.sh \
    --setenv HOME /home/test --setenv LANG C.UTF-8 --setenv PATH /usr/bin \
    /usr/bin/dbus-run-session -- xvfb-run -a -s '-screen 0 1024x768x24 -nolisten tcp' bash /smoke.sh --inside
fi
[[ $HOME == /home/test && -e /app/bin/deskskim && -z ${WAYLAND_DISPLAY:-} ]]
export XDG_RUNTIME_DIR=/tmp/runtime QT_QPA_PLATFORM=xcb
mkdir -m 700 "$XDG_RUNTIME_DIR"
/app/bin/deskskim > /tmp/gui.log 2>&1 &
pid=$!
trap 'result=$?; if [[ $result != 0 ]]; then cat /tmp/gui.log; xdotool search --onlyvisible --name ".*" getwindowname %@ || true; fi; kill "$pid" 2>/dev/null || true' EXIT
window=$(timeout 5 xdotool search --sync --onlyvisible --pid "$pid" --name '^DeskSkim$' | head -1)
echo "Settings window: $(xdotool getwindowname "$window")"
xdotool windowfocus --sync "$window"
xdotool key --clearmodifiers alt+e
sleep .2
xdotool key Down Return
panel=$(timeout 5 xdotool search --sync --onlyvisible --name '^DeskSkim · 图片剪贴板$' | head -1)
child=$(xdotool getwindowpid "$panel")
[[ $(readlink "/proc/$child/exe") == /app/bin/deskskim-clipboard ]]
if pgrep -x deskskim-core >/dev/null; then exit 1; fi
echo 'PASS Edit menu to clipboard window; sibling executable verified; core absent'
