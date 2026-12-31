#ifndef POLARIS_THEME_H
#define POLARIS_THEME_H

#include <stdbool.h>
#include <stdint.h>

struct pconfig;

struct ptheme {
	char name[64];
	uint32_t bg;          /* #rrggbbaa */
	uint32_t bg_alt;
	uint32_t fg;
	uint32_t fg_dim;
	uint32_t accent;
	uint32_t urgent;
	uint32_t border;
	uint32_t selection;
};

void ptheme_defaults(struct ptheme *t); /* Black base */

/* Appearance bases: "white" (light) and "black" (dark). "system" resolves through
 * ptheme_system_base(): POLARIS_SYSTEM_APPEARANCE=light|dark, else the compositor's
 * system-appearance state hint, else Black. */
const char *ptheme_system_base(void);
bool ptheme_base(struct ptheme *t, const char *name);
/* True when cfg->theme resolves to the dark (Black) base. */
bool ptheme_config_dark(const struct pconfig *cfg);
/* Shell theme is independent of the system/window theme: white is light and
 * black (the default) is dark; "system" is never followed. */
bool ptheme_config_shell_dark(const struct pconfig *cfg);

/* Palettes ("pellets"): "default" plus built-in presets. Each preset has a light
 * and a dark colour set. */
int ptheme_palette_count(void);
const char *ptheme_palette_name(int idx);
const char *ptheme_palette_label(int idx);
bool ptheme_palette_apply(struct ptheme *t, const char *palette, bool dark);

/* Effective theme for cfg: resolves theme (system|white|black), then applies
 * palette (default, built-in preset, or a theme file in themes/<name>). Never
 * fails; unknown values fall back to the base theme. */
void ptheme_load_config(struct ptheme *t, const struct pconfig *cfg);

/* Effective shell theme for cfg: resolves shell_theme (white|black, never
 * system), shell_palette, shell_glass and shell_accent_color. */
void ptheme_load_shell_config(struct ptheme *t, const struct pconfig *cfg);

/* Low-level named loader: theme file in themes/<name>, base name, "system", or
 * a built-in palette (dark variant). Returns false when nothing matched. */
bool ptheme_load(struct ptheme *t, const char *name);
bool ptheme_load_file(struct ptheme *t, const char *path);
bool ptheme_write_file(const struct ptheme *t, const char *path);
bool ptheme_write_default_file(const char *path);
bool ptheme_parse_color(const char *s, uint32_t fallback, uint32_t *out);
void ptheme_rgba(uint32_t color, double *r, double *g, double *b, double *a);

/* Writes the system appearance hint ("light"|"dark") read by ptheme_system_base. */
bool ptheme_set_system_appearance(const char *scheme);

/* Writes ~/.local/state/polaris/appearance.json announcing theme/font/ui_scale. */
bool appearance_write(const struct ptheme *t, const char *font, double ui_scale);
char *appearance_path(void);

#endif
