#!/bin/sh
# Exports every models/NAME/*.blend to assets/characters/NAME.char. Needs Blender.
set -e
cd "$(dirname "$0")/.."
for blend in models/*/*.blend; do
    name=$(basename "$(dirname "$blend")")
    blender -b --factory-startup --disable-autoexec "$blend" --python-exit-code 1 \
        --python tools/export_character.py -- "assets/characters/$name.char" | grep '^Exported'
    test -f "assets/characters/$name.char"
done
