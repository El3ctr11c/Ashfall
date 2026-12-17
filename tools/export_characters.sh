#!/bin/sh
# Exports character sources to assets/characters/NAME.char. Needs Blender.
set -e
cd "$(dirname "$0")/.."
log=$(mktemp)
trap 'rm -f "$log"' EXIT HUP INT TERM
for blend in models/*/*.blend; do
    test -f "$blend" || continue
    case "$blend" in models/weapons/*) continue ;; esac
    name=$(basename "$(dirname "$blend")")
    if ! ALSOFT_DRIVERS=null blender -b -noaudio --factory-startup --disable-autoexec "$blend" --python-exit-code 1 \
        --python tools/export_character.py -- "assets/characters/$name.char" >"$log" 2>&1; then
        cat "$log" >&2
        exit 1
    fi
    grep '^Exported' "$log"
    test -f "assets/characters/$name.char"
done
