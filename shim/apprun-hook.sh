# Sub Control: Hyprland port (sourced by AppRun before the app starts).
#
# The binary in this build reads SUBCTL_DESKTOP_HINT where upstream reads
# XDG_CURRENT_DESKTOP (two lookups, patched by build.sh), so the desktop it
# believes it is on can be set without lying to child processes.
#
# On KDE/anything else: the hint is your real XDG_CURRENT_DESKTOP, nothing else
# changes. On Hyprland: the hint says KDE, and stand-ins for the KDE tools the
# app calls (gdbus, kreadconfig6, kwriteconfig6, qdbus6) turn the KWin rule
# into Hyprland window rules. Set SUBCONTROL_NO_HYPR_PORT=1 to skip all of it.

export SUBCTL_DESKTOP_HINT="${SUBCTL_DESKTOP_HINT:-$XDG_CURRENT_DESKTOP}"
# The app's self-updater would swap this build for the KDE-only upstream one.
export DROP_UPDATE_CHECK="${DROP_UPDATE_CHECK:-0}"
_hypr_port_dir="$this_dir/usr/lib/hyprland-port"
_hypr_port_on=

if [ -n "${HYPRLAND_INSTANCE_SIGNATURE:-}" ] && [ -z "${SUBCONTROL_NO_HYPR_PORT:-}" ]; then
    _hypr_port_on=1
    export SUBCTL_DESKTOP_HINT=KDE
    export PATH="$_hypr_port_dir/bin:$PATH"
    # xdg-desktop-portal-hyprland offers cursor modes hidden|embedded, not metadata.
    export DROP_CURSOR="${DROP_CURSOR:-hidden}"
    # Hyprland can't leave the overlay out of the screen capture. In sync mode the
    # overlay repaints whole captured frames, so it would show up as a mirror of
    # the screen; Lite (non-sync) mode only draws the effects.
    export DROP_SYNC="${DROP_SYNC:-0}"
    # hypr-overlay-placer learns each overlay's monitor from these log lines.
    export RUST_LOG="${RUST_LOG:-error,drop=info}"
fi

hypr_port_exec() {
    if [ -z "$_hypr_port_on" ]; then exec "$@"; fi
    local state="${XDG_RUNTIME_DIR:-/tmp}/subcontrol-hypr-shim"
    mkdir -p "$state"
    local fifo="$state/log-$$.fifo"
    rm -f "$fifo"; mkfifo "$fifo"
    "$_hypr_port_dir/bin/hypr-overlay-placer" "$$" "$fifo" </dev/null >/dev/null 2>&1 &
    # -p: keep passing stderr through even if the placer goes away.
    exec "$@" 2> >(tee -p "$fifo" >&2)
}
