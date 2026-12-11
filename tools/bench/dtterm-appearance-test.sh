#!/bin/sh
# Run on a private Xvfb display: this test replaces the root X resources.
set -eu

DTTERM=${DTTERM:-$(dirname "$0")/../../programs/dtterm/dtterm}
work=$(mktemp -d)
pid=
trap 'if [ -n "$pid" ]; then kill "$pid" 2>/dev/null || :; wait "$pid" 2>/dev/null || :; fi; rm -rf "$work"' EXIT
export HOME="$work" LC_ALL=C.UTF-8 SHELL=/bin/sh
unset XENVIRONMENT XAPPLRESDIR
mkdir -p "$HOME/.dt/sessions/current"

launch() {
    "$DTTERM" -title AppearanceTest -geometry 80x24 "$@" -e sleep 30 &
    pid=$!
    window=$(timeout 8 xdotool search --sync --onlyvisible --name '^AppearanceTest$')
    hints=$(xprop -id "$window" WM_NORMAL_HINTS | grep 'resize increment:')
}

close_terminal() {
    kill "$pid"
    wait "$pid" 2>/dev/null || :
    pid=
}

check_theme() {
    xwd -silent -nobdrs -id "$window" | python3 -I -c '
import struct, sys
blob = sys.stdin.buffer.read()
h = struct.unpack_from(">25I", blob)
assert h[3] == 24 and h[11] == 32 and h[14:17] == (0xff0000, 0xff00, 0xff)
start = h[0] + 12 * h[19]
i = start + (h[5] // 2) * h[12] + (h[4] // 2) * 4
actual = int.from_bytes(blob[i:i+4], "little" if h[7] == 0 else "big") & 0xffffff
assert actual == int(sys.argv[1], 16), f"expected {sys.argv[1]}, got {actual:06x}"
' "$1"
}

xprop -root -f RESOURCE_MANAGER 8s -set RESOURCE_MANAGER '*userFont: fixed'
xprop -root -f _DT_RESTORE_MODE 8s -set _DT_RESTORE_MODE current
launch
bitmap=$hints
close_terminal
launch -fa monospace -fs 18
scalable=$hints
close_terminal
if [ "$scalable" = "$bitmap" ]; then
    printf 'SKIP: scalable font rendering unavailable\n'
    exit 77
fi
printf 'face=monospace\nbitmap=\nsize=18\ntheme=dark\n' > "$HOME/.dt/dttermrc"
launch
check_theme 1e1e1e
[ "$hints" = "$scalable" ] || { printf 'Desktop userFont masked the saved face\n'; exit 1; }
close_terminal
launch -fn fixed -theme light
check_theme fafafa
[ "$hints" = "$bitmap" ]
close_terminal
launch -xrm 'Dtterm*userFont: fixed'
[ "$hints" = "$bitmap" ]
close_terminal

session="$HOME/.dt/sessions/current/legacy"
printf '%s\n' '*dtterm.numClonedTerms: 1' '*dtterm_0.x: 0' '*dtterm_0.y: 0' \
    '*dtterm_0.width: 720' '*dtterm_0.height: 480' '*dtterm_0*rows: 24' \
    '*dtterm_0*columns: 80' '*dtterm_0.charCursorStyle: CHARCURSOR_BOX' \
    '*dtterm_0.blinkRate: 0' '*dtterm_0.userFontListIndex: 0' \
    '*dtterm_0*userKeyLock: False' '*dtterm_0*autoLineFeed: False' \
    '*dtterm.sessionFileVersionId: dttermSessionFileVersion.1.0.0' > "$session"
launch -session legacy
check_theme 1e1e1e
[ "$hints" = "$scalable" ]
close_terminal
printf '%s\n' '*dtterm_0*faceName:' '*dtterm_0*faceSize: 12' '*dtterm_0*colorTheme: light' >> "$session"
launch -session legacy
check_theme fafafa
[ "$hints" = "$bitmap" ]
close_terminal

launch -fn 9x15
large_bitmap=$hints
close_terminal
if [ "$large_bitmap" = "$bitmap" ]; then
    printf 'SKIP: distinct 9x15 bitmap font unavailable\n'
else
    printf 'face=\nbitmap=9x15\nsize=18\ntheme=light\n' > "$HOME/.dt/dttermrc"
    launch
    check_theme fafafa
    [ "$hints" = "$large_bitmap" ]
    close_terminal
fi
printf 'PASS: saved appearance, desktop font precedence, startup overrides and session restore\n'
