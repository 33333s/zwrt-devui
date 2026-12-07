#!/bin/bash
# Host test: locking leaves no dialog over the lock screen (tests/ui/lock_overlay_test.c).
# Built with the preview's FreeType and litehtml (tests/ui/build_preview.sh builds them once)
# for both backends: the ubus one (plain OpenWrt: tests/mock_ubus.sh, tests/mock_uci.sh) and
# the datad one (tests/mock_datad.py).
# usage: bash tests/ui/lock_overlay_test.sh   (gcc/g++, git, python3, a CJK font as for preview.sh)
set -e

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
PORT="${DEVUI_PREVIEW_PORT:-29463}"
CACHE="${DEVUI_PREVIEW_CACHE:-$HOME/.cache/devui-preview}"
for f in /usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc \
         /usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf; do
    [ -n "${DEVUI_FONT:-}" ] || { [ -f "$f" ] && export DEVUI_FONT="$f"; }
done

bash "$ROOT/tests/ui/build_preview.sh" "$PORT" >/dev/null   # the cached libraries
FT="$CACHE/src/freetype"
LH="$CACHE/src/litehtml"

O="$(mktemp -d)"
MOCK=
cleanup() {
    [ -z "$MOCK" ] || { kill "$MOCK" 2>/dev/null; wait "$MOCK" 2>/dev/null || true; }
    rm -rf "$O"
}
trap cleanup EXIT

build() {   # build <data source> <dir> [extra cflags]
    local src="$1" dir="$O/$2"
    local cflags="-std=c11 -O1 -w -D_GNU_SOURCE -DUI_DIR=\"$ROOT/ui\" -DDEVUI_BACKEND_PORT=$PORT -I$ROOT -I$ROOT/include -I$ROOT/third_party/stb -I$FT/include -pthread $3"
    mkdir -p "$dir"
    for f in "$src" json touch_input key_input backlight devui_ext drm_disp livewp selfcheck; do
        gcc $cflags -c "$ROOT/src/$f.c" -o "$dir/$f.o"
    done
    gcc $cflags -c "$ROOT/tests/ui/lock_overlay_test.c" -o "$dir/lock_overlay_test.o"
    g++ -std=c++17 -O1 -w -I"$ROOT/include" -I"$FT/include" -I"$LH/include" -I"$LH/include/litehtml" \
        -I"$ROOT/third_party/stb" -c "$ROOT/src/html_view.cpp" -o "$dir/html_view.o"
    g++ "$dir"/*.o "$CACHE/liblitehtml.a" "$CACHE/libfreetype.a" -pthread -lm -o "$dir/lock_overlay_test"
}

build data_ubus ubus -DDEVUI_PLAIN_OPENWRT
build data datad

rc=0
echo "== ubus backend (plain OpenWrt)"
DEVUI_UBUS="$ROOT/tests/mock_ubus.sh" DEVUI_UCI="$ROOT/tests/mock_uci.sh" DEVUI_UBUS_WARMUP_MS=1200 \
    "$O/ubus/lock_overlay_test" 2>/dev/null || rc=1

echo "== datad backend"
python3 "$ROOT/tests/mock_datad.py" "$PORT" "$O/calls.log" "$ROOT/tests/ui/sample_state.json" &
MOCK=$!
for _ in $(seq 50); do
    python3 -c "import socket,sys; socket.create_connection(('127.0.0.1', int(sys.argv[1])), 1)" "$PORT" 2>/dev/null && break
    sleep 0.1
done
"$O/datad/lock_overlay_test" 2>/dev/null || rc=1

[ "$rc" = 0 ] && echo "lock_overlay_test: PASS (both backends)" || echo "lock_overlay_test: FAIL"
exit "$rc"
