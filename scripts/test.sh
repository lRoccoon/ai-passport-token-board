#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
export PYTHONPATH="$PWD/scripts"
python_cmd=${PYTHON:-python3}
b=build/host
mkdir -p "$b"
f=firmware/token_board
d=$f/components/dash_proto
flags=(-std=c11 -Wall -Wextra -Werror -O2 -I"$b" -I"$d/include" -I"$f/main")
if [[ ${SANITIZE:-0} == 1 ]]; then
    flags+=(-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all)
    if [[ $(uname) == Linux ]]; then flags+=(-no-pie); fi
fi
compile() {
    "${CC:-cc}" "${flags[@]}" "$@"
}
common=("$d/dash_proto.c" "$f/main/"{ui,gesture}.c)
compile "${common[@]}" "$f/main/"{display,font}.c tests/test_dash.c -o "$b/test_dash"
compile "${common[@]}" "$f/main/"{console,display,font}.c tests/host_console.c -o "$b/host_console"
compile "${common[@]}" "$f/main/console.c" tests/test_channels.c -o "$b/test_channels"
"$b/test_channels" <tests/fixtures/device.txt
sed -n '/^static void on_sync(void)/,/^}/p; /^void board_ble_start(void)/,/^}/p; /^void write_ble(/,/^}/p' "$f/main/ble.c" >"$b/ble_board.inc"
compile "${common[@]}" "$f/main/console.c" tests/test_ble_board.c -o "$b/test_ble_board"
{ cat tests/fixtures/device.txt; echo; } | "$b/test_ble_board"
# Compile the production function against host LCD and LEDC stubs.
sed -n '/^void screen_show(int level)/,/^}/p' "$f/main/board.c" >"$b/screen_show.inc"
compile tests/test_backlight.c -o "$b/test_backlight"
sed -n '/^static bool released_stably(void)/,/^}/p; /^void sleep_board(void)/,/^}/p' "$f/main/board.c" >"$b/sleep_board.inc"
compile tests/test_sleep.c -o "$b/test_sleep"
"$b/test_sleep"
compile "$f/main/ui.c" tests/test_prefs.c -o "$b/test_prefs"
"$b/test_prefs"
"$b/test_backlight"
(cd "$b" && ./test_dash) <tests/fixtures/device.txt
"$python_cmd" scripts/preview.py
"$python_cmd" -m unittest discover -s tests -v
"$python_cmd" tests/pty_check.py
