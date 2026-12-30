# Bundled icons

Polaris ships a small set of icons from the open-source
[Iconoir](https://iconoir.com) library (`iconoir/`), used for status glyphs,
notification/Quick Settings buttons, desktop entries, quick-settings toggles
and the Settings search box. The set uses Iconoir's modern rounded-stroke style.

- Source files are exact downloads from `https://iconoir.com/icons/<name>.svg`
  (for example `https://iconoir.com/icons/bell.svg`), each a 24x24 grid with
  a 1.5px stroke. The `stroke` is `currentColor`; Polaris renders each file as
  a monochrome alpha mask and tints it at paint time.
- Licence: MIT, Copyright (c) 2021 Luca Burgio. The upstream licence is kept
  verbatim in `iconoir/LICENSE`.
- Only the 33 icons actually referenced are included; real application icons
  still come from the user's icon theme (freedesktop lookup in
  `src/ui/icons.c`), with the bundled set as fallback.
- Semantic names used in code map to these files in `src/ui/icons.c`
  (for example `bell`, `bell-off`, `quick`, `settings`, `search`, `apps`,
  `folder`, `document`, `speaker-*`, `wifi`/`wifi-off`, `ethernet`,
  `battery-*`, `bluetooth`, `gauge`, `desktop`, `calendar`, `clock`,
  `logout`, `suspend`, `reboot`, `poweroff`, `user`, `trash`, `close`,
  `check`).
- At runtime the icons are looked up in `$POLARIS_ICON_DIR`, then relative to
  the executable (`../assets/icons/iconoir`, `../share/polaris/icons/iconoir`,
  `../share/polaris/icons`). `make install` copies them to
  `$(PREFIX)/share/polaris/icons/iconoir`.
- The Polaris four-point star brand mark is drawn in code, not taken from the
  icon set.
