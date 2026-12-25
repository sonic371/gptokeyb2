#!/usr/bin/env bash
# Checks what the controller layout sends. Needs no controller.
#
#   tests/run.sh          key checks (a few seconds)
#   tests/run.sh --live   also the real program with a virtual controller:
#                         mouse smoothness and flick timing (needs /dev/uinput)
set -u
cd "$(dirname "$0")/.." || exit 2

out=build/tests
# the sources define _GNU_SOURCE as empty, SDL's flags as 1
flags="$(pkg-config --cflags --libs sdl2 libevdev) -lm -ldl -U_GNU_SOURCE -D_GNU_SOURCE="
sources=$(printf '%s ' src/*.c interpose/*.c)
mkdir -p "$out"

# main.c only provides globals here, keys.c has its own main
# shellcheck disable=SC2086
gcc -std=gnu11 -O1 -g -fsanitize=address,undefined -Dmain=gptokeyb2_main -c src/main.c \
    -Isrc -Iinterpose $(pkg-config --cflags sdl2 libevdev) -o "$out/main.o" || exit 2
# shellcheck disable=SC2086
gcc -std=gnu11 -O1 -g -fsanitize=address,undefined tests/keys.c "$out/main.o" \
    ${sources/src\/main.c /} -Isrc -Iinterpose $flags -o "$out/keys" || exit 2

export ASAN_OPTIONS=detect_leaks=0

check() {   # config, "name | steps | expected"
    local name steps want got
    IFS='|' read -r name steps want <<<"$2"
    read -r name <<<"$name"
    want=$(xargs <<<"$want")
    # shellcheck disable=SC2086
    got=$("$out/keys" "$1" $steps 2>&1 | xargs)

    if [ "$got" = "$want" ]; then
        echo "ok    $name"
    else
        echo "FAIL  $name"
        echo "      want: $want"
        echo "      got:  $got"
    fi
}

suite() {   # config, checks: run them side by side, print them in order
    local dir n=0 line
    dir=$(mktemp -d)

    while IFS= read -r line; do
        [[ -z $line || $line == \#* ]] && continue
        n=$((n + 1))
        check "$1" "$line" >"$dir/$(printf %03d $n)" &
    done <"$2"

    wait
    cat "$dir"/*
}

result=$(suite pro_8pen.ini tests/pro_8pen.txt; suite tests/cancel.ini tests/cancel.txt)
echo "$result"
failed=$(grep -c '^FAIL' <<<"$result")

if [ "${1:-}" = "--live" ]; then
    gcc -std=gnu11 -O1 -Wall tests/live.c -lm -o "$out/live" || exit 2
    "$out/live" build/gptokeyb2 pro_8pen.ini || failed=$((failed + 1))
fi

echo
[ "$failed" -eq 0 ] && echo "all passed" || echo "$failed failed"
[ "$failed" -eq 0 ]
