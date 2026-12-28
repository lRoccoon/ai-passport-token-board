#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
root=$PWD
python_cmd=${PYTHON:-python3}
if [[ $python_cmd == */* && $python_cmd != /* ]]; then python_cmd=$PWD/$python_cmd; fi
if [[ -z ${IDF_PATH:-} ]]; then
    idf=$(command -v idf.py) || { echo "Activate ESP-IDF or set IDF_PATH" >&2; exit 1; }
    export IDF_PATH
    IDF_PATH=$(cd "$(dirname "$idf")/.." && pwd)
fi
export IDF_COMPONENT_MANAGER=0 IDF_TARGET=esp32c3
mkdir -p "${1:-build}"
b=$(cd "${1:-build}" && pwd)
# Use a dedicated configuration so a developer's sdkconfig stays untouched.
cd firmware/token_board
if ! cmp -s sdkconfig.defaults "$b/board.defaults"; then
    if [[ -f "$b/sdkconfig" ]]; then mv "$b/sdkconfig" "$b/sdkconfig.previous"; fi
    cp sdkconfig.defaults "$b/board.defaults"
fi
"$python_cmd" "$IDF_PATH/tools/idf.py" -B "$b" -D SDKCONFIG="$b/sdkconfig" reconfigure build
cd "$b"
"$python_cmd" -m esptool --chip esp32c3 merge-bin -o tokenboard-full.bin @flash_args
cp token_board.bin tokenboard-app.bin
"$python_cmd" "$root/scripts/verify_build.py" tokenboard-full.bin
sha256sum tokenboard-full.bin tokenboard-app.bin > SHA256SUMS
sha256sum -c SHA256SUMS
