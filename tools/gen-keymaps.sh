#!/bin/sh
set -e
out=$(dirname "$0")/../system/init/keymaps
for m in us be-latin1 de-latin1 uk es it fr_CH-latin1 de_CH-latin1 dvorak colemak; do
	loadkeys -b "$m" > "$out/$m.bmap"
done
loadkeys -b fr-latin9 > "$out/fr.bmap"
