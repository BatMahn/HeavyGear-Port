#!/bin/sh
# Compare both directions of the options transition with fresh shell screens.
# Run from the project root with a copy of a local game folder.
set -eu
game=${1:?Supply the Heavy Gear game folder}
tmp=$(mktemp -d)
trap 'rm -f "$tmp"/controls.ppm "$tmp"/controls-after.ppm "$tmp"/combat.ppm "$tmp"/combat-after.ppm && rmdir "$tmp"' EXIT
HG_SCRIPT="S0x41;s $tmp/controls.ppm;S0x40;s $tmp/combat-after.ppm;S0x41;s $tmp/controls-after.ppm" ./heavygear "$game"
HG_SCRIPT="S0x40;s $tmp/combat.ppm" ./heavygear "$game"
cmp "$tmp/controls.ppm" "$tmp/controls-after.ppm"
cmp "$tmp/combat.ppm" "$tmp/combat-after.ppm"
