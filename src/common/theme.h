#ifndef POLARIS_THEME_H
#define POLARIS_THEME_H

#include <stdbool.h>
#include <stdint.h>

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

void ptheme_defaults(struct ptheme *t);
bool ptheme_load(struct ptheme *t, const char *name);
bool ptheme_load_file(struct ptheme *t, const char *path);
bool ptheme_write_default_file(const char *path);
bool ptheme_parse_color(const char *s, uint32_t fallback, uint32_t *out);
void ptheme_rgba(uint32_t color, double *r, double *g, double *b, double *a);

/* Writes ~/.local/state/polaris/appearance.json announcing theme/font/ui_scale. */
bool appearance_write(const struct ptheme *t, const char *font, double ui_scale);
char *appearance_path(void);

#endif
