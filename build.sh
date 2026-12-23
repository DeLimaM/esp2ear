#!/usr/bin/env bash
# idf.py wrapper: everything generated or downloaded goes to ~/.cache/esp2ear, nothing to this folder.
# Usage: ./build.sh [idf.py arguments]   (default: build)
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
cache="${XDG_CACHE_HOME:-$HOME/.cache}/esp2ear"
build="$cache/build"
: "${IDF_PATH:=$HOME/softs/esp-idf-v6.0.3}"
export IDF_PATH IDF_COMPONENT_MANAGER=0

tinyusb_version="0.21.0_2"
export TINYUSB_DIR="$cache/components/tinyusb"
if [[ ! -f "$TINYUSB_DIR/CMakeLists.txt" ]]; then
    mkdir -p "$TINYUSB_DIR"
    curl -fsSL -o "$cache/tinyusb.zip" \
        "https://components-file.espressif.com/components/espressif/tinyusb/0.21.0~2/espressif__tinyusb-v$tinyusb_version.zip"
    python3 -m zipfile -e "$cache/tinyusb.zip" "$TINYUSB_DIR"
    rm "$cache/tinyusb.zip"
fi

# shellcheck disable=SC1091
. "$IDF_PATH/export.sh" >/dev/null
mkdir -p "$build"
# An existing sdkconfig keeps its values over new defaults: a change of the defaults starts a new one.
stamp="$(sha256sum <"$here/sdkconfig.defaults" | cut -c1-16)"
if [[ "$(cat "$build/sdkconfig.stamp" 2>/dev/null)" != "$stamp" ]]; then
    rm -f "$build/sdkconfig"
    echo "$stamp" >"$build/sdkconfig.stamp"
fi
exec idf.py -C "$here" -B "$build" -D SDKCONFIG="$build/sdkconfig" -D SDKCONFIG_DEFAULTS="$here/sdkconfig.defaults" \
    "${@:-build}"
