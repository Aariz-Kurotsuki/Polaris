# Key bindings and configuration

Default modifier is `Super`; when Polaris runs nested it switches to `Alt` automatically
(`--nested`, `POLARIS_NESTED=1`, or the Wayland backend). The `modifier = super|alt` config
key overrides this.

| Keys | Action |
| --- | --- |
| `Super` (tap) | open the start menu (launcher in menu mode) |
| `Super+D` | toggle the launcher (type to find, Enter runs, Esc closes) |
| `Super+Enter` | open the terminal (`terminal` config key, default `foot`) |
| `Super+Q` | close the focused window |
| `Super+Left/Right` | snap left / right half |
| `Super+Up/Down` | maximize (or restore) / minimize |
| `Super+Shift+Arrows` | snap to quarters and halves |
| `Alt+Tab` | switch windows (Shift reverses) |
| `Super+T` | toggle tiling on the current workspace |
| `Super+1..9` | go to workspace 1..9 |
| `Super+Shift+1..9` | move focused window to workspace 1..9 |
| `Super+S` | take a screenshot (saved to the pictures directory) |
| `Super+Shift+S` | take an area screenshot (drag to select, Esc or right-click cancels) |
| `Super+F` | toggle fullscreen |
| `Super+Shift+R` | reload configuration, theme and pins |
| `Super+Shift+E` | exit Polaris |

`Ctrl+Alt+F1..F12` are left alone for VT switching.

## Config file

`~/.config/polaris/config`, plain `key = value`, `#` comments. Unknown keys are ignored.

| Key | Default | Meaning |
| --- | --- | --- |
| `keybinds` | defaults | override action keys: `action=key;...` (see below) |
| `modifier` | `super` (nested: `alt`) | modifier for key bindings |
| `terminal` | `foot` | terminal command for `Super+Enter` |
| `bar_height` | `32` | bar height in logical pixels before `ui_scale` |
| `font` | `Sans 10` | UI font family and size (pt) before `ui_scale` |
| `ui_scale` | `1.0` | global UI scale, clamped to 0.75–2.0 |
| `gaps` | `6` | tiling gap in logical pixels before `ui_scale` |
| `tiling` | `on` | start with tiling enabled |
| `theme` | `polestar` | theme file name in `~/.config/polaris/themes/` (or `polestar`) |
| `wallpaper` | (empty) | background image path |
| `pinned` | (empty) | comma-separated desktop ids pinned to the bar |
| `autostart` | (empty) | comma-separated desktop ids or commands started at login |
| `output_scale` | `1.0` | output scale factor (separate from `ui_scale`) |
| `mouse_natural_scroll` | `off` | invert mouse wheel |
| `touchpad_natural_scroll` | `off` | invert touchpad scroll |
| `touchpad_tap_to_click` | `on` | touchpad tap-to-click |
| `keyboard_layout` | `us` | xkb layout |
| `keyboard_repeat_rate` | `25` | key repeat rate (Hz) |
| `keyboard_repeat_delay` | `600` | key repeat delay (ms) |
| `xwayland` | `auto` | `auto` (lazy start) or `off` |
| `lock_enabled` | `off` | lock screen service (off unless explicitly enabled) |
| `idle_timeout` | `0` | idle seconds before `state.json` reports `"idle": true`; any input clears it (0 = off) |
| `lid_action` | `ignore` | `ignore`, `suspend` (systemctl) or `lock` (disabled, logged) when the lid closes |
| `notifications_dnd` | `off` | do not disturb: new notifications stay in history but show no popup; turning it on also hides open popups |


## Configurable actions

The `keybinds` key overrides the key for the configurable actions. Format:
`action=key;action=key` with an optional `Shift+` prefix on the key. Supported actions
are `terminal`, `launcher`, `close`, `tiling`, `fullscreen`, `reload`, `quit`,
`screenshot` and `screenshot-area` (defaults `Return`, `d`, `q`, `t`, `f`, `Shift+r`,
`Shift+e`, `s`, `Shift+s`). Example:

    keybinds = launcher=w;quit=Shift+x

The active modifier (`Super` or `Alt`) still applies. Unknown actions or keys fall back
to the default for that action. The Settings window (Keybinds section) captures keys
and writes this value through `set-config`.

Mouse and touchpad keys (`mouse_natural_scroll`, `touchpad_natural_scroll`,
`touchpad_tap_to_click`) and keyboard repeat keys are applied live on reload and via
`set-config` to existing libinput devices, and stored for devices connected later.
