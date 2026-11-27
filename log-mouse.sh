#!/usr/bin/env bash
# Start Razor if needed, then log mouse motion/clicks while navigating menus.
# Stop with Ctrl-C; the log is /tmp/razor-mouse.log.

set -u

ROOT="$(cd "$(dirname "$0")" && pwd)"
LOG=/tmp/razor-mouse.log
GAME_OUT=/tmp/razor-native-mouse.out
DISPLAY="${DISPLAY:-:0}"
export DISPLAY

find_game_window() {
    local w cls
    for w in $(xdotool search --onlyvisible --name 'Shadow Force: Razor Unit' 2>/dev/null; \
               xdotool search --onlyvisible --class razor-native 2>/dev/null); do
        cls=$(xprop -id "$w" WM_CLASS 2>/dev/null || true)
        case "$cls" in
            *'"razor-native", "razor-native"'*) echo "$w"; return 0 ;;
        esac
    done
    return 1
}

if ! pgrep -x razor-native >/dev/null 2>&1; then
    echo "Starting razor-native..."
    (
        cd "$ROOT/Bin" || exit 1
        setsid env DISPLAY="$DISPLAY" ../native/razor-native \
            > "$GAME_OUT" 2>&1 < /dev/null &
    )
fi

W=""
for i in $(seq 1 180); do
    W=$(find_game_window || true)
    [ -n "$W" ] && break
    sleep 0.5
done
if [ -z "$W" ]; then
    echo "No visible razor-native game window found after 90s." >&2
    echo "Game output: $GAME_OUT" >&2
    exit 1
fi

# Give the game a moment to finish loading shaders / reach the main menu.
if [ -f "$GAME_OUT" ]; then
    for i in $(seq 1 120); do
        grep -qi 'Entering main loop' "$GAME_OUT" 2>/dev/null && break
        sleep 0.5
    done
else
    sleep 2
fi

{
    echo "=== razor mouse log ==="
    echo "date: $(date +%FT%T)"
    echo "window: $W"
    echo "--- xwininfo ---"
    xwininfo -id "$W" 2>&1 | grep -E 'Absolute upper-left|Relative upper-left|Width|Height|Corners' || true
    echo "--- xdotool geometry ---"
    xdotool getwindowgeometry "$W" 2>&1 || true
    echo "--- XI2 events ---"
} > "$LOG" 2>&1

trap 'echo "--- stopped $(date +%FT%T) ---" >> "$LOG" 2>&1; exit 0' INT TERM

echo "Logging mouse events to $LOG"
echo "Window: $W"
echo "Navigate to the mission, then press Ctrl-C to stop."
echo

stdbuf -oL -eL xinput --test-xi2 --root >> "$LOG" 2>&1
