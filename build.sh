#!/usr/bin/env bash
# Rebuilds the Hyprland port from an upstream Sub Control AppImage.
#   ./build.sh [path/to/linux-latest.AppImage]
# Output: dist/SubControl-hyprland-x86_64.AppImage and build/AppDir (runnable
# directly with build/AppDir/AppRun).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
src=${1:-$here/original.AppImage}
work=$here/build
rm -rf "$work"; mkdir -p "$work" "$here/dist"

echo "== extracting $src"
cp "$src" "$work/upstream.AppImage"; chmod +x "$work/upstream.AppImage"
(cd "$work" && ./upstream.AppImage --appimage-extract >/dev/null)
mv "$work/squashfs-root" "$work/AppDir"
app=$work/AppDir

echo "== patching usr/bin/drop (XDG_CURRENT_DESKTOP -> SUBCTL_DESKTOP_HINT)"
python3 -I - "$app/usr/bin/drop" <<'EOF'
import sys
p = sys.argv[1]; d = bytearray(open(p, 'rb').read())
old, new = b'XDG_CURRENT_DESKTOP', b'SUBCTL_DESKTOP_HINT'
assert len(old) == len(new)
n = d.count(old)
if n != 2:
    sys.exit(f"expected 2 occurrences of {old!r}, found {n}: upstream changed, re-check the port")
d = d.replace(old, new)
open(p, 'wb').write(d)
print(f"   replaced {n}")
EOF

echo "== adding Hyprland shims"
mkdir -p "$app/usr/lib/hyprland-port"
cp -r "$here/shim/bin" "$app/usr/lib/hyprland-port/"
chmod +x "$app/usr/lib/hyprland-port/bin/"*
cp "$here/shim/apprun-hook.sh" "$app/apprun-hooks/zzz-hyprland-port.sh"
python3 -I - "$app/AppRun" <<'EOF'
import sys
p = sys.argv[1]; s = open(p).read()
hook = 'source "$this_dir"/apprun-hooks/"zzz-hyprland-port.sh"\n'
old = 'exec "$this_dir"/AppRun.wrapped "$@"'
assert old in s, "AppRun layout changed"
if hook not in s:
    s = s.replace(old, hook + '\nhypr_port_exec "$this_dir"/AppRun.wrapped "$@"')
open(p, 'w').write(s)
EOF

echo "== packing AppImage"
mksq=$(command -v mksquashfs || ls /nix/store/*-squashfs-tools-*/bin/mksquashfs 2>/dev/null | head -1 || true)
if [ -z "$mksq" ]; then
    echo "mksquashfs not found: install squashfs-tools. build/AppDir/AppRun still runs as-is."; exit 0
fi
off=$("$work/upstream.AppImage" --appimage-offset)
out=$here/dist/SubControl-hyprland-x86_64.AppImage
"$mksq" "$app" "$work/payload.squashfs" -root-owned -noappend -comp zstd -quiet
head -c "$off" "$work/upstream.AppImage" > "$out"   # reuse the upstream type-2 runtime
cat "$work/payload.squashfs" >> "$out"
chmod +x "$out"
rm -f "$work/payload.squashfs" "$work/upstream.AppImage"
echo "== done: $out"
