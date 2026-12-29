# Dependencies

Polaris uses only libraries already present in the distribution. Vendored protocol XMLs
under `protocols/` (copyright headers kept): `xdg-shell.xml` from wayland-protocols
(MIT) and `wlr-foreign-toplevel-management-unstable-v1.xml`,
`wlr-screencopy-unstable-v1.xml`, `wlr-layer-shell-unstable-v1.xml` from installed
`wlr-protocols` 1.0. They are only protocol descriptions and are compiled with
`wayland-scanner` at build time; no new runtime library is required.

| Library | Used by | Purpose |
| --- | --- | --- |
| wlroots 0.20 (`wlroots-0.20`) | `polaris` | backend, renderer, scene graph, xdg-shell, layer-shell, seat/input |
| scenefx-0.5 (SceneFX 0.5) | `polaris` only | wlroots-compatible scene graph with GPU backdrop blur, rounded corners and shadows |
| wayland-server | `polaris` | Wayland server core |
| wayland-client | clients | Wayland client core |
| xkbcommon | `polaris`, `polaris-launcher` | keymaps and key translation |
| pixman | `polaris` | software rendering path |
| cairo, pango, pangocairo | bar, launcher, settings, title bars, screenshot | 2D drawing and text |
| librsvg-2.0 (`rsvg_handle_render_document`) | bar (shared UI icon cache in `src/ui/icons.c`) | renders themed SVG app icons at the requested pixel size |
| libinput, libdrm | `polaris` (wlroots) | input and DRM backends |
| wayland-scanner | build only | generates xdg-shell client glue |
| gdk-pixbuf-2.0 | `polaris`, `polaris-wallpaper` | decodes wallpaper image files (PNG/JPEG/WebP/BMP/TIFF/GIF) to ARGB32 surfaces |
| libsystemd (`sd-bus`, `libsystemd`) | `polaris` | standard D-Bus client/server for the optional `org.freedesktop.Notifications` session service, logind `Session.SetBrightness` (system bus, best effort) and one 300 ms read of the portal `org.freedesktop.appearance` colour-scheme (session bus, best effort, `src/compositor/systemtheme.c`) |

Build-time tools: `wayland-scanner` generates client glue for xdg-shell, foreign-toplevel
and screencopy, and the layer-shell server glue.

Round 2 policy: every new library must be justified here before use; prefer existing
dependencies and plain POSIX/libc. Missing packages are listed in `MORNING.md`.

`libsystemd` is already installed on the primary system (`systemd-libs`, part of the base
desktop stack) and is linked only into `polaris` for its small `sd-bus` client API. It
replaces what would otherwise be either a separate notification daemon process or a
from-scratch D-Bus authentication/marshalling stack; it adds no daemon, no polling and is
optional at runtime (a missing session bus or owned bus name is ignored). The portal
colour-scheme read reuses the same `sd-bus` client already linked for notifications: a
single method call at compositor start with a 300 ms timeout, no subscription, no
polling and no new library; when no portal/session bus answers, System simply stays at
its previous hint or Black.

`librsvg-2.0` is already installed as part of the GTK/desktop stack (it is the renderer
`gtk-update-icon-cache` and every GTK app depend on) and is linked only into `polaris-bar`
(the one client drawing app icons today; the Makefile's `ICON_PKGS`/`ICON_OBJ` can be
attached to another client when it needs icons) for one small call: rasterising an SVG
icon at the exact device-pixel size into a cairo image surface. PNG icons are read by
cairo alone; the cache (`src/ui/icons.c`, up to 256 entries, negative results cached too)
lives inside the client process, does no polling and never touches the network. Missing
librsvg only disables SVG; the bar falls back to letter badges, so the taskbar never
depends on an icon theme. Cost measured: bar PSS about +1 MB while every other UI client
stays free of librsvg.

Runtime helpers (optional, detected): `foot` (default terminal), `Xwayland` (X11 apps),
an audio tool (`wpctl` with `pactl` fallback for media keys; the bar's widget shows what it
can find), `nmcli` (NetworkManager), `bluetoothctl` (BlueZ) and `powerprofilesctl`
(power-profiles-daemon) for the panel's Wi-Fi/Bluetooth/power-mode toggle cards, and
`loginctl`/`systemctl` for power actions. The panel spawns those three only when the
quick-settings panel opens, after a click, or every 30 s while it stays open; each run
uses `env LC_ALL=C` without a shell and a hard timeout, and a missing tool just shows
`Unavailable`. Brightness uses
`/sys/class/backlight` for reading and logind `Session.SetBrightness` over sd-bus for
writing without root (sysfs fallback only when writable). No new dependency was added for
Phase C3, and the audio tools are optional runtime helpers: a missing tool or device is
reported as a clean error.

The clipboard history window (`polaris-clip`, Phase C4) adds no dependency either: it is
another cairo + pango + wl_shm xdg-shell helper client drawn from `src/ui`, and the
compositor-owned selection source uses only wlroots/wayland-server already linked into
`polaris`.

Default applications (Phase C8) add no dependency: `src/common/apps.c` is pure C
(extension/name tables, a bounded `fread` sniff and `stat`), and spawning reuses the
existing `fork`/`execvp` command-line splitter in the compositor. No MIME database
library or `xdg-mime` call is required; `xdg-open` stays the fallback.

Wallpaper decoding (Phase F) adds `gdk-pixbuf-2.0`, already installed as part of the
GTK/desktop stack. It is linked only into `polaris` (for configured or Mira images) and
`polaris-wallpaper` (thumbnails); every other client stays free of it. It decodes an
image to a premultiplied ARGB32 surface with the long side capped at 4096 px (no
upscaling); PNG also works through cairo alone as a fallback. The built-in default
wallpaper is drawn procedurally with cairo, so a default startup decodes no image and
gdk-pixbuf's image loaders are only pulled in on demand; the compositor's PSS with the
built-in wallpaper is about 18.8 MB (total with bar/desktop/launcher 38.6 MB). The
picker is an ordinary on-demand xdg-shell client that exits when closed (no daemon);
it decodes thumbnails at ≤ 256 px and keeps at most 36 cached under
`$XDG_CACHE_HOME/polaris/`. No image is written into Mira's directories; Mira's cache,
config and library are only read.

Night light (Phase C7) adds no dependency and no runtime helper: it is a
`wlr_scene_rect` in the existing scene graph, uses the already linked `libm` for its
blackbody fit and a wlroots event-loop timer for the `auto` schedule. No external tool,
daemon or configuration service is involved.

**SceneFX 0.5 (merged to `main`)** adds `scenefx-0.5` (MIT, already packaged as
`scenefx`; replaces wlroots's scene graph with a drop-in superset and depends on
wlroots0.20, libdrm, Mesa/EGL, pixman, lcms2, libglvnd, libxkbcommon). Only `polaris`
links it; helper clients are unchanged and still speak plain
Wayland/xdg-shell/wl_shm. It is justified because real GPU backdrop blur, rounded
window corners and shadows cannot be done by the stock wlroots 0.20 scene graph
without a per-frame CPU mask; SceneFX adds them as native scene nodes that only shade
the damaged region and do no rendering at idle. The compositor uses
`fx_renderer_create()` (GLES2/EGL), requires EGL to initialize (there is no pixman
renderer fallback) and sets `POLARIS_GPU_GLASS=1` for its children so UI clients draw
translucent tints instead of the CPU-blurred wallpaper cache. Because both libscenefx
and libwlroots export the same `wlr_scene_*` symbols with different struct layouts,
`SCENEFX_LIBS` must precede `WLROOTS_LIBS` and `fx_init_scene()` uses `dladdr` to
reject a mismatched binding with a clear startup error instead of crashing. Merged to
`main` after the matched real-i915 nested drag benchmark on the HD 3000 passed
(p95 frame gap within ~0.5 ms of Mango blur-on, ~61 fps, no gaps >25 ms); it is still
not installed system-wide and real DRM/login remains unverified.
