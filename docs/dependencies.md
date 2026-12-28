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
| wayland-server | `polaris` | Wayland server core |
| wayland-client | clients | Wayland client core |
| xkbcommon | `polaris`, `polaris-launcher` | keymaps and key translation |
| pixman | `polaris` | software rendering path |
| cairo, pango, pangocairo | bar, launcher, settings, title bars, screenshot | 2D drawing and text |
| libinput, libdrm | `polaris` (wlroots) | input and DRM backends |
| wayland-scanner | build only | generates xdg-shell client glue |
| libsystemd (`sd-bus`, `libsystemd`) | `polaris` | standard D-Bus client/server for the optional `org.freedesktop.Notifications` session service and logind `Session.SetBrightness` (system bus, best effort) |

Build-time tools: `wayland-scanner` generates client glue for xdg-shell, foreign-toplevel
and screencopy, and the layer-shell server glue.

Round 2 policy: every new library must be justified here before use; prefer existing
dependencies and plain POSIX/libc. Missing packages are listed in `MORNING.md`.

`libsystemd` is already installed on the primary system (`systemd-libs`, part of the base
desktop stack) and is linked only into `polaris` for its small `sd-bus` client API. It
replaces what would otherwise be either a separate notification daemon process or a
from-scratch D-Bus authentication/marshalling stack; it adds no daemon, no polling and is
optional at runtime (a missing session bus or owned bus name is ignored).

Runtime helpers (optional, detected): `foot` (default terminal), `Xwayland` (X11 apps),
an audio tool (`wpctl` with `pactl` fallback for media keys; the bar's widget shows what it
can find) and `loginctl`/`systemctl` for power actions. Brightness uses
`/sys/class/backlight` for reading and logind `Session.SetBrightness` over sd-bus for
writing without root (sysfs fallback only when writable). No new dependency was added for
Phase C3, and the audio tools are optional runtime helpers: a missing tool or device is
reported as a clean error.
