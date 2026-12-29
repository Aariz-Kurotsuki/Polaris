# Bundled icons

Polaris ships a small set of icons from the official
[Fluent UI System Icons](https://github.com/microsoft/fluentui-system-icons)
(`fluent/`), used for status glyphs, desktop entries, quick-settings toggles
and the Settings search box.

- Source paths are exact upstream files under
  `assets/<Name>/SVG/ic_fluent_<name>_24_regular.svg` (for example
  `assets/WiFi 4/SVG/ic_fluent_wifi_4_24_regular.svg`).
- Licence: MIT, Copyright (c) Microsoft Corporation. The upstream licence is
  kept verbatim in `fluent/LICENSE`.
- Only the 22 icons that are actually referenced are included; real
  application icons still come from the user's icon theme.
- Semantic names used in code (`settings`, `speaker-mute`, `speaker-0/1/2`,
  `wifi-1..4`, `wifi-off`, `ethernet`, `battery-2/5/8/10`, `battery-charge`,
  `bluetooth`, `gauge`, `folder`, `document`, `apps`, `search`) map to these
  files in `src/ui/icons.c`.
- At runtime the icons are looked up in `$POLARIS_ICON_DIR`, then relative to
  the executable (`../assets/icons/fluent`, `../share/polaris/icons/fluent`,
  `../share/polaris/icons`). `make install` copies them to
  `$(PREFIX)/share/polaris/icons/fluent`.
- The Polar's four-point star brand mark is drawn in code, not taken from the
  icon set.
