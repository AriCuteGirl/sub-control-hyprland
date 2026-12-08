#!/usr/bin/env bash
# Builds the hyprcapture-exclude plugin against the installed Hyprland headers
# and copies it to ~/.local/share/hyprcapture-exclude/. It does NOT load it:
# a compositor plugin runs inside Hyprland, so load it yourself when ready:
#   hyprctl plugin load ~/.local/share/hyprcapture-exclude/hyprcapture-exclude.so
# Rebuild after every Hyprland update (the plugin refuses to load on a mismatch).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
dest=$HOME/.local/share/hyprcapture-exclude
make -C "$here/plugin" clean all
mkdir -p "$dest"
install -m 755 "$here/plugin/hyprcapture-exclude.so" "$dest/hyprcapture-exclude.so"
echo "installed $dest/hyprcapture-exclude.so (not loaded)"
echo "load now:     hyprctl plugin load $dest/hyprcapture-exclude.so"
echo "check:        hyprctl capture-exclude"
echo "unload:       hyprctl plugin unload $dest/hyprcapture-exclude.so"
