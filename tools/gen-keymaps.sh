#!/bin/sh
set -e
out=$(dirname "$0")/../init/keymaps
for m in us fr fr-latin9 be-latin1 de-latin1 uk es it fr_CH-latin1 de_CH-latin1 dvorak colemak; do
	loadkeys -b "$m" > "$out/$m.bmap"
done
