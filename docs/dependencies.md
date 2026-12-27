# Dependencies

Polaris uses only libraries already present in the distribution; nothing is vendored except
the `xdg-shell` protocol XML from `wayland-protocols` (MIT, copyright header kept).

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

Runtime helpers (optional, detected): `foot` (default terminal), `Xwayland` (X11 apps),
an audio tool (`wpctl`, `pamixer`, `amixer` or `pactl`) for the volume widget,
`loginctl`/`systemctl` for power actions.
