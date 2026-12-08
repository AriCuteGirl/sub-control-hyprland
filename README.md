# Sub Control on Hyprland

Port of KinkyRaven's **Sub Control** v2.4.8 (`linux-latest.AppImage`, "KDE/KWin" build) to Hyprland.
There is no source, so this port changes the shipped AppImage: one 19-byte string patch in the binary, plus shell/Python stand-ins for the KDE tools the app calls.

**Status:** the app starts and captures on Hyprland. The effects need the bundled Hyprland plugin `hyprcapture-exclude` (see below), which stands in for KWin's "exclude from capture". Tested nested and live with Sub Control.

## Quick start (Linux, Hyprland only)

This repo does **not** contain Sub Control. It is proprietary software by KinkyRaven; get `linux-latest.AppImage` from the official site. This port patches your own copy.

Needs: Hyprland 0.57.x with xdg-desktop-portal-hyprland, `squashfs-tools` (`mksquashfs`), Python 3, and, to build the plugin, `g++` plus the Hyprland headers (`pkg-config hyprland`).

```bash
git clone https://github.com/AriCuteGirl/sub-control-hyprland
cd sub-control-hyprland
./build.sh ~/Downloads/linux-latest.AppImage     # -> dist/SubControl-hyprland-x86_64.AppImage
./install-plugin.sh                               # builds + installs the plugin, does not load it
hyprctl plugin load ~/.local/share/hyprcapture-exclude/hyprcapture-exclude.so
./dist/SubControl-hyprland-x86_64.AppImage
```

The release also has a prebuilt `hyprcapture-exclude.so` for Hyprland 0.57.2 (it refuses to load on any other version; build your own with `./install-plugin.sh`). The plugin runs inside your compositor: if it ever misbehaves, `hyprctl plugin unload ~/.local/share/hyprcapture-exclude/hyprcapture-exclude.so`.

Without the plugin loaded the app still runs, but starts with effects off ("capture blocked") instead of mirroring your screen.

Free effects can be tried from the effects list: turn the power on, then press **Test** on an effect.

## What the app is

A Rust app built with winit, wgpu and ONNX Runtime. The settings panel is a WebKitGTK web view. It captures the screen through the xdg-desktop-portal ScreenCast API and PipeWire, runs NSFW/OCR/skin detection, and draws effects in a full-screen overlay window whose app_id is `com.KinkyRaven.SubControl.overlay`.

## What was KDE/KWin-specific

| Where (binary `usr/bin/drop`) | What it does on Plasma | Hyprland port |
|---|---|---|
| `XDG_CURRENT_DESKTOP` must contain `KDE` (2 lookups) | otherwise shows "effects need KDE Plasma with Wayland" and turns capture off | `build.sh` renames the variable to `SUBCTL_DESKTOP_HINT` (same length). The AppRun hook sets it to `KDE` on Hyprland and to your real desktop elsewhere, so child processes (`xdg-open` and others) still see the truth |
| `gdbus … org.kde.KWin.supportInformation` | needs KWin ≥ 6.6 | `shim/bin/gdbus` answers with a fake version. Any other call goes to the real gdbus |
| `kwriteconfig6`/`kreadconfig6 --file kwinrulesrc` | writes a KWin window rule for the overlay: exclude from capture, keep above, no focus, no border, hide from taskbar/switcher/pager | `shim/bin/kwriteconfig6`/`kreadconfig6` store the rule in `$XDG_RUNTIME_DIR/subcontrol-hypr-shim/` |
| `gdbus/qdbus6 org.kde.KWin /KWin reconfigure` | applies the rule | `shim/bin/hypr-apply-rules` turns it into a Hyprland window rule through `hyprctl eval 'hl.window_rule{…}'` (Lua config), with `hyprctl keyword windowrule` as a fallback for older hyprlang configs |
| winit `set_fullscreen(output)` for the overlay | KWin fullscreens it on the captured monitor | Hyprland ignores fullscreen requests from winit apps (Alacritty fails the same way), and it can't pin a fullscreen window anyway. `shim/bin/hypr-overlay-placer` reads the target monitor from the app's own log, then floats, pins and sizes the overlay exactly to that monitor. A pinned window draws above another app's fullscreen window, which matches KWin's "keep above" |
| ScreenCast cursor mode 4 (metadata) | KDE's portal supports it | xdg-desktop-portal-hyprland offers only hidden/embedded. The hook sets `DROP_CURSOR=hidden`, a switch the app already has |
| `qdbus6 org.kde.plasmashell … evaluateScript` | wallpaper effect | `shim/bin/hypr-wallpaper` sets it with noctalia, hyprpaper, awww/swww or swaybg (or `SUBCONTROL_WALLPAPER_CMD="cmd %f"`). `hypr-wallpaper --restore` puts back the old one. A Wallpaper Engine layer (wallpiper) would still cover it |
| `org_kde_kwin_blur` Wayland protocol | optional blur | not on Hyprland. The app skips it when absent |
| self-updater | replaces the AppImage file | the hook sets `DROP_UPDATE_CHECK=0` so it can't swap in the KDE-only build. Re-run `build.sh` on a new upstream AppImage instead |

Tested on Hyprland 0.57.2 with xdg-desktop-portal-hyprland 1.5.0:
- the KWin rule turns into a Hyprland rule;
- PipeWire capture starts (zero-copy dmabuf);
- the overlay floats, stays pinned, takes no focus, is click-through, and covers its monitor exactly;
- a pinned window stays above another app's fullscreen window.

## Exclude-from-capture: the hyprcapture-exclude plugin

On KWin the overlay is left out of the screen capture (`excludefromcapture`, Plasma 6.6+). The app relies on that completely: the main overlay doesn't draw boxes on a transparent window. It **repaints the whole captured monitor** with the effects applied, in both Sync and Lite (`DROP_SYNC=0`) modes. Without exclusion the overlay captures itself, so the captured screen looks frozen or another monitor mirrors it.

Hyprland 0.57 has no setting for this:
- `no_screen_share` paints the window's box black in the capture, which turns the stream black;
- monitor shares copy the finished frame (`CScreenshareFrame::renderMonitor` → `getMirrorTexture`), so no window can be skipped.

`plugin/` is a small Hyprland plugin that adds it:
- it hooks `CScreenshareFrame::renderMonitor`. When a window tagged `no_capture` overlaps the shared monitor (by its on-screen box: a pinned window moved onto another monitor keeps its old monitor in Hyprland's bookkeeping), the share frame is re-rendered from the scene (windows and layer-shell, like Hyprland's own workspace shares) instead of copied;
- during that re-render, a hook on `IHyprRenderer::renderWindow` skips `no_capture` windows;
- with no tagged window on the monitor, Hyprland's own code runs untouched;
- it covers monitor shares (portal, grim) and region shares (wf-recorder, `grim -g`). Window shares are not affected;
- `hyprctl capture-exclude` prints JSON: the plugin version and the monitors shared in the last 2 seconds.

The port uses it in two places:
- `hypr-apply-rules` adds `tag = "+no_capture"` to the overlay rule. If the plugin isn't loaded, it exits with failure, so the app reports "excluded from capture: false" and keeps capture off, the same as upstream without KWin. It never mirrors;
- `hypr-overlay-placer` reads the really shared monitor from `hyprctl capture-exclude`. xdg-desktop-portal-hyprland reports position (0,0) for every monitor, so the app can name the wrong one (it said HDMI-A-1 while DP-2 was shared). When exactly one monitor is shared, the main overlay goes there. It keeps that monitor while a static screen sends no frames, instead of jumping back.

Install and load:

```bash
./install-plugin.sh          # builds against your Hyprland headers, copies to ~/.local/share/hyprcapture-exclude/
hyprctl plugin load ~/.local/share/hyprcapture-exclude/hyprcapture-exclude.so
hyprctl capture-exclude      # should print {"plugin":"hyprcapture-exclude",...}
```

To load it at every login, add this to your Lua config (only after it has worked for you by hand):

```lua
hl.on("hyprland.start", function() hl.exec_cmd("hyprctl plugin load ~/.local/share/hyprcapture-exclude/hyprcapture-exclude.so") end)
```

Tested in a nested Hyprland 0.57.2:
- grim (whole monitor and regions) and a wf-recorder dmabuf recording leave the tagged window out, with correct offsets, while the display still shows it;
- with a fullscreen window underneath: 0 tagged pixels in the capture, 10,742 on screen;
- 60 grim captures and a 20-second recording ran stably; unloading and reloading during a capture is clean.

Limits and risks:
- **It runs inside the compositor.** A bug in it crashes your whole Hyprland session. An early build did exactly that: it locked a weak pointer the wrong way, and that is fixed. Keep a TTY or a way to restart your autostart handy the first time.
- It uses Hyprland's private API: rebuild it (`./install-plugin.sh`) after every Hyprland update. A build for another version refuses to load.
- Special workspaces (scratchpads) aren't drawn in the share while the overlay is excluding.
- Loading or unloading any plugin reloads the Hyprland config, which drops rules added at runtime. The placer re-adds the overlay rule on `configreloaded`.
- Tested end to end with Sub Control on a live session (Hyprland 0.57.2, two monitors): the overlay covers the shared monitor, and every share frame leaves it out. An earlier build checked Hyprland's monitor assignment instead of the window's position and caused a capture feedback loop. That is fixed.
- If you test with a nested Hyprland: starting one overwrites `WAYLAND_DISPLAY` and `HYPRLAND_INSTANCE_SIGNATURE` in the systemd user environment, and the screen-share portal then fails with "Couldn't connect to a wayland compositor". Restore the variables with `systemctl --user set-environment` and restart `xdg-desktop-portal-hyprland`.

## Layout

- `original.AppImage`, `extract/`, `build/`, `dist/`: local only (git-ignored), never published.
- `shim/`: everything this port adds (`apprun-hook.sh`, `bin/*`).
- `plugin/`: the hyprcapture-exclude source; `install-plugin.sh` builds and installs it (it never loads it).
- `build.sh`: extracts, patches, adds the shims, and packs `dist/SubControl-hyprland-x86_64.AppImage` with the upstream type-2 runtime. It uses `mksquashfs` from PATH or `/nix/store`. Without it, `build/AppDir/AppRun` still runs.

Environment knobs:
- `SUBCONTROL_NO_HYPR_PORT=1`: run as upstream.
- `DROP_SYNC`, `DROP_CURSOR`, `RUST_LOG`: your values win over the hook's defaults.
- Shim log: `$XDG_RUNTIME_DIR/subcontrol-hypr-shim.log`.

## hyprland.conf

Nothing is required: the rule is added at runtime and added again after a config reload. To make it permanent, add this to `~/.config/hypr/custom/rules.lua`:

```lua
hl.window_rule({ match = { class = "^(com\\.KinkyRaven\\.SubControl\\.overlay)$" },
  float = true, no_focus = true, no_initial_focus = true, border_size = 0, rounding = 0,
  no_shadow = true, tag = "+no_capture", no_blur = true, no_anim = true, no_dim = true, opacity = "1.0 override 1.0 override" })
```

Don't add `pin = true` there: the placer pins the overlay once it knows the monitor.
