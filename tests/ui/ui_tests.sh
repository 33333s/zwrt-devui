#!/bin/bash
# Host tests of the screen program on the real htmlmain.c, for both backends: the ubus one (plain OpenWrt:
# tests/mock_ubus.sh, tests/mock_uci.sh) and the datad one (tests/mock_datad.py).
#   lock_overlay_test   locking leaves no dialog over the lock screen
#   sheet_bar_test      a pulled sheet (SMS list, control center) keeps one status bar, in place
#   sig_settings_test   the signalling switches (高级设置) only where they do something: hidden on plain OpenWrt
#   carrier_rows_test   the signal page lists every carrier (SA secondary ones without a bandwidth too), the bandwidth in use, those standing by apart, lines that fit
#   sms_modal_test      a long message (CR LF line ends) stays inside its view at every scroll; buttons untouched
#   gesture_test        sheets open only from their edge strip, axis lock, release physics, armed sliders, back pill band
#   speedtest_ui_test   the speed test page: binary path, its tile, option rows on one line, >= 4 px apart, armed and locked
#   settings_test       factory reset (hold, let go, confirm; every way out), network modes, the keyboards, answers of the backend
#   share_test          the Wi-Fi QR code (text, matrix, white field, lock, dark screen, guest network), the data plan and a failed update
#   guard_test          再点一次: Wi-Fi off, open hotspot, the other SIM card: the first tap sends nothing, the second one command; TOPFLOW at once
#   old_backend_test    services older than the screen program: nothing asked they do not have, entries hidden, refusals told
#   season_test         holiday decorations: any date, setting, the snowflakes' places, nothing on texts, controls and the ring, still snowflakes, off = the frame without
#   season_none_test    a release built without them: nothing drawn, no card on the system page, old settings harmless
#   polish_test         near misses of small controls, the random password button in reach, one spelling of Wi-Fi
# Built with the preview's FreeType and litehtml (tests/ui/build_preview.sh builds them once).
# usage: bash tests/ui/ui_tests.sh [test ...]   (gcc/g++, git, python3, a CJK font as for preview.sh)
set -e

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
PORT="${DEVUI_PREVIEW_PORT:-29463}"
CACHE="${DEVUI_PREVIEW_CACHE:-$HOME/.cache/devui-preview}"
TESTS="${*:-lock_overlay_test sheet_bar_test sig_settings_test carrier_rows_test sms_modal_test gesture_test speedtest_ui_test settings_test share_test guard_test old_backend_test season_test season_none_test polish_test}"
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

# the mocks are run as programs (a checkout or an archive may not keep their mode)
install -m 755 "$ROOT/tests/mock_ubus.sh" "$O/mock_ubus.sh"
install -m 755 "$ROOT/tests/mock_uci.sh" "$O/mock_uci.sh"
install -m 755 "$ROOT/tests/mock_ubus_old.sh" "$O/mock_ubus_old.sh"
cp -R "$ROOT/tests/fixtures" "$O/fixtures"
# the ui with a 01a-cell.html (the decoded signalling page of datad builds; the U60's ui has none)
cp -a "$ROOT/ui" "$O/ui-sig"
cp "$ROOT/ui/01-signal.html" "$O/ui-sig/01a-cell.html"

build() {   # build <data source> <dir> [extra cflags]
    local src="$1" dir="$O/$2"
    local cflags="-std=c11 -O1 -w -D_GNU_SOURCE -DUI_DIR=\"$ROOT/ui\" -DDEVUI_BACKEND_PORT=$PORT -I$ROOT -I$ROOT/include -I$ROOT/third_party/stb -I$FT/include -pthread $3"
    mkdir -p "$dir/common"
    for f in "$src" json touch_input key_input backlight devui_ext drm_disp livewp selfcheck; do
        gcc $cflags -c "$ROOT/src/$f.c" -o "$dir/common/$f.o"
    done
    g++ -std=c++17 -O1 -w -I"$ROOT/include" -I"$FT/include" -I"$LH/include" -I"$LH/include/litehtml" \
        -I"$ROOT/third_party/stb" -c "$ROOT/src/html_view.cpp" -o "$dir/common/html_view.o"
    for t in $TESTS; do
        gcc $cflags -c "$ROOT/tests/ui/$t.c" -o "$dir/$t.o"
        g++ "$dir/$t.o" "$dir"/common/*.o "$CACHE/liblitehtml.a" "$CACHE/libfreetype.a" -pthread -lm -o "$dir/$t"
    done
}

build data_ubus ubus -DDEVUI_PLAIN_OPENWRT
build data datad

rc=0
run() {   # run <dir> <test>
    local e=()
    [ "$1" = ubus ] && e+=(DEVUI_UBUS="$O/mock_ubus.sh" DEVUI_UCI="$O/mock_uci.sh" DEVUI_UBUS_WARMUP_MS=1200)
    [ "$2" = sig_settings_test ] && e+=(SIG_TEST_UI="$O/ui-sig")
    [ "$2" = settings_test ] && { rm -f "$O"/st-"$1"*; e+=(MOCK_LOG="$O/st-$1.log" MOCK_STATE="$O/st-$1"); }
    [ "$2" = share_test ] && { rm -rf "$O"/sh-"$1"*; e+=(MOCK_LOG="$O/sh-$1.log" MOCK_STATE="$O/sh-$1" DEVUI_LAST_UPDATE="$O/sh-$1.lu" DEVUI_UBUS_WIFI_MS=300 DEVUI_NET_DIR="$O/sh-$1.net"); }
    [ "$2" = guard_test ] && { rm -rf "$O"/gd-"$1"*; e+=(MOCK_LOG="$O/gd-$1.log" MOCK_STATE="$O/gd-$1" DEVUI_UBUS_WIFI_MS=300 DEVUI_NET_DIR="$O/gd-$1.net"); }
    [ "$2" = old_backend_test ] && { rm -f "$O"/ob-"$1"*; e+=(MOCK_LOG="$O/ob-$1.log" MOCK_STATE="$O/ob-$1" DEVUI_LAST_UPDATE="$O/ob-$1.lu" DEVUI_UBUS_WIFI_MS=300 DEVUI_NET_DIR="$O/ob-net"); mkdir -p "$O/ob-net/guest0"; echo 9 > "$O/ob-net/guest0/ifindex"; }
    [ "$2" = polish_test ] && { rm -f "$O"/po-"$1"*; e+=(MOCK_LOG="$O/po-$1.log" MOCK_STATE="$O/po-$1"); }
    [[ "$2" = season*_test ]] && { rm -rf "$O/se-$1"; mkdir -p "$O/se-$1"; e+=(SEASON_TEST_DIR="$O/se-$1" DEVUI_UCI="$O/mock_uci.sh"); }
    env "${e[@]}" "$O/$1/$2" 2>/dev/null || { rc=1; echo "!! $2 ($1) failed"; }
}

echo "== ubus backend (plain OpenWrt)"
for t in $TESTS; do run ubus "$t"; done
echo "== ubus backend (TOPFLOW)"
echo MU5252 > "$O/model"
for t in $TESTS; do
    case "$t" in season_test|season_none_test|share_test|guard_test|lock_overlay_test|polish_test|carrier_rows_test) MOCK_TOPFLOW=1 DEVUI_MODEL_FILE="$O/model" run ubus "$t";; esac
done

echo "== datad backend"
python3 "$ROOT/tests/mock_datad.py" "$PORT" "$O/calls.log" "$ROOT/tests/ui/sample_state.json" &
MOCK=$!
for _ in $(seq 50); do
    python3 -c "import socket,sys; socket.create_connection(('127.0.0.1', int(sys.argv[1])), 1)" "$PORT" 2>/dev/null && break
    sleep 0.1
done
for t in $TESTS; do run datad "$t"; done

[ "$rc" = 0 ] && echo "ui_tests: PASS ($TESTS; both backends)" || echo "ui_tests: FAIL"
exit "$rc"
