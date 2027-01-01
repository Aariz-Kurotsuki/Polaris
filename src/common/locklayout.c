#include "locklayout.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define LOCKLAYOUT_MAX_DEPTH 32u
#define LOCKLAYOUT_JSON_MAX 32768u
#define LOCKLAYOUT_EPS 1e-9

static const char *const k_card_ids[LOCKLAYOUT_CARD_COUNT] = {
	"monitor", "session", "quote", "media"
};

static const struct locklayout_card k_default_cards[LOCKLAYOUT_CARD_COUNT] = {
	{ "monitor", true,  0.02, 0.28, 0.18, 0.20 },
	{ "session", true,  0.80, 0.80, 0.18, 0.15 },
	{ "quote",   true,  0.02, 0.85, 0.18, 0.11 },
	{ "media",   false, 0.80, 0.60, 0.18, 0.18 },
};

static const struct locklayout_style k_default_style = {
	"", "", "",
	0.86, 18.0, 1.0, 0.01,
	false, true, true
};

static double clamp_double(double v, double lo, double hi, double fallback) {
	if (!isfinite(v))
		return fallback;
	if (v < lo)
		return lo;
	if (v > hi)
		return hi;
	return v;
}

/* Normalizes a bool's object representation (defensive against structs copied
 * from untrusted or uninitialized storage) without reading an invalid _Bool. */
static void normalize_bool(bool *b) {
	unsigned char raw[sizeof(bool)];
	memcpy(raw, b, sizeof(raw));
	bool v = false;
	for (size_t i = 0; i < sizeof(raw); i++)
		if (raw[i] != 0)
			v = true;
	*b = v;
}

/* Validates "#rrggbb" from a fixed 7-byte prefix without requiring a NUL at
 * byte 7 of the source. Writes a lowercase, NUL-terminated result or fallback. */
static void normalize_color(const char *in, char *out, const char *fallback) {
	char tmp[LOCKLAYOUT_COLOR_MAX];
	bool ok = in && in[0] == '#';
	if (ok) {
		for (int i = 1; i <= 6; i++) {
			char c = in[i];
			if (c >= 'A' && c <= 'F')
				c = (char)(c - 'A' + 'a');
			if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
				ok = false;
				break;
			}
			tmp[i] = c;
		}
	}
	if (ok) {
		tmp[0] = '#';
		tmp[7] = 0;
		memcpy(out, tmp, LOCKLAYOUT_COLOR_MAX);
	} else if (fallback) {
		memcpy(out, fallback, LOCKLAYOUT_COLOR_MAX);
	} else {
		memset(out, 0, LOCKLAYOUT_COLOR_MAX);
	}
}

static void normalize_card(struct locklayout_card *c,
		const struct locklayout_card *def) {
	c->w = clamp_double(c->w, LOCKLAYOUT_CARD_MIN_SIZE,
		LOCKLAYOUT_CARD_MAX_SIZE, def->w);
	c->h = clamp_double(c->h, LOCKLAYOUT_CARD_MIN_SIZE,
		LOCKLAYOUT_CARD_MAX_SIZE, def->h);
	double max_x = LOCKLAYOUT_CARD_MAX_SIZE - c->w;
	double max_y = LOCKLAYOUT_CARD_MAX_SIZE - c->h;
	if (max_x < 0.0)
		max_x = 0.0;
	if (max_y < 0.0)
		max_y = 0.0;
	double def_x = def->x > max_x ? max_x : def->x;
	double def_y = def->y > max_y ? max_y : def->y;
	c->x = clamp_double(c->x, 0.0, max_x, def_x);
	c->y = clamp_double(c->y, 0.0, max_y, def_y);
}

/* Restores every structural invariant. Used on parsed and serialized copies so
 * callers can never emit out-of-range data. */
static const char *const k_custom_types[] = {
	"text", "quote", "notes", "image", "clock", "stat",
	"countdown", "weather", "notifications"
};

static bool custom_type_known(const char *t) {
	if (!t)
		return false;
	for (size_t i = 0; i < sizeof(k_custom_types) / sizeof(k_custom_types[0]); i++)
		if (strcmp(t, k_custom_types[i]) == 0)
			return true;
	return false;
}

static void normalize_text(char *s, size_t cap) {
	if (!s || cap == 0)
		return;
	s[cap - 1] = 0;
	for (size_t i = 0; s[i]; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c < 0x20 && c != '\n' && c != '\t')
			s[i] = ' ';
	}
}

static void normalize_custom(struct locklayout_custom_card *c, int idx) {
	struct locklayout_custom_card def;
	memset(&def, 0, sizeof(def));
	snprintf(def.id, sizeof(def.id), "custom-%d", idx + 1);
	memcpy(def.type, "text", 5);
	snprintf(def.title, sizeof(def.title), "Note");
	def.visible = true;
	def.x = 0.02; def.y = 0.02; def.w = 0.20; def.h = 0.12;
	def.opacity = 0.86; def.blur = false; def.radius = 18.0; def.font_scale = 1.0;
	normalize_text(c->id, sizeof(c->id));
	if (!c->id[0])
		snprintf(c->id, sizeof(c->id), "%s", def.id);
	normalize_text(c->type, sizeof(c->type));
	for (char *q = c->type; *q; q++)
		if (*q >= 'A' && *q <= 'Z') *q = (char)(*q - 'A' + 'a');
	if (!custom_type_known(c->type))
		snprintf(c->type, sizeof(c->type), "text");
	normalize_text(c->title, sizeof(c->title));
	normalize_text(c->content, sizeof(c->content));
	normalize_bool(&c->visible);
	c->w = clamp_double(c->w, LOCKLAYOUT_CARD_MIN_SIZE,
		LOCKLAYOUT_CARD_MAX_SIZE, def.w);
	c->h = clamp_double(c->h, LOCKLAYOUT_CUSTOM_CARD_MIN_H,
		LOCKLAYOUT_CARD_MAX_SIZE, def.h);
	double max_x = LOCKLAYOUT_CARD_MAX_SIZE - c->w;
	double max_y = LOCKLAYOUT_CARD_MAX_SIZE - c->h;
	if (max_x < 0.0) max_x = 0.0;
	if (max_y < 0.0) max_y = 0.0;
	c->x = clamp_double(c->x, 0.0, max_x, def.x > max_x ? max_x : def.x);
	c->y = clamp_double(c->y, 0.0, max_y, def.y > max_y ? max_y : def.y);
	char col[LOCKLAYOUT_COLOR_MAX];
	col[0] = 0;
	if (c->color[0])
		normalize_color(c->color, col, NULL);
	memcpy(c->color, col, LOCKLAYOUT_COLOR_MAX);
	c->opacity = clamp_double(c->opacity, LOCKLAYOUT_OPACITY_MIN,
		LOCKLAYOUT_OPACITY_MAX, def.opacity);
	normalize_bool(&c->blur);
	c->radius = clamp_double(c->radius, LOCKLAYOUT_RADIUS_MIN,
		LOCKLAYOUT_RADIUS_MAX, def.radius);
	c->font_scale = clamp_double(c->font_scale, LOCKLAYOUT_FONT_SCALE_MIN,
		LOCKLAYOUT_FONT_SCALE_MAX, def.font_scale);
}

static void normalize_layout(struct locklayout *l) {
	l->version = LOCKLAYOUT_VERSION;
	l->dirty = false;
	for (int i = 0; i < LOCKLAYOUT_CARD_COUNT; i++) {
		memcpy(l->cards[i].id, k_card_ids[i], strlen(k_card_ids[i]) + 1);
		normalize_bool(&l->cards[i].visible);
		normalize_card(&l->cards[i], &k_default_cards[i]);
	}
	if (l->custom_count < 0)
		l->custom_count = 0;
	if (l->custom_count > LOCKLAYOUT_MAX_CUSTOM)
		l->custom_count = LOCKLAYOUT_MAX_CUSTOM;
	for (int i = 0; i < l->custom_count; i++)
		normalize_custom(&l->custom[i], i);
	for (int i = l->custom_count; i < LOCKLAYOUT_MAX_CUSTOM; i++)
		memset(&l->custom[i], 0, sizeof(l->custom[i]));
	normalize_bool(&l->style.show_media);
	normalize_bool(&l->style.show_caps);
	normalize_bool(&l->style.show_stats);
	/* Empty = follow the shell theme (set by the lock app). Invalid input
	 * becomes empty rather than a baked-in colour. The former defaults
	 * (#0b0f17/#eef2f8/#e8b86d) are treated as unset so files saved by older
	 * versions stop overriding the user's shell colours. */
	if (strcmp(l->style.bg_color, "#0b0f17") == 0) l->style.bg_color[0] = 0;
	else normalize_color(l->style.bg_color, l->style.bg_color, "");
	if (strcmp(l->style.fg_color, "#eef2f8") == 0) l->style.fg_color[0] = 0;
	else normalize_color(l->style.fg_color, l->style.fg_color, "");
	if (strcmp(l->style.accent_color, "#e8b86d") == 0) l->style.accent_color[0] = 0;
	else normalize_color(l->style.accent_color, l->style.accent_color, "");
	l->style.opacity = clamp_double(l->style.opacity,
		LOCKLAYOUT_OPACITY_MIN, LOCKLAYOUT_OPACITY_MAX,
		k_default_style.opacity);
	l->style.radius = clamp_double(l->style.radius,
		LOCKLAYOUT_RADIUS_MIN, LOCKLAYOUT_RADIUS_MAX, k_default_style.radius);
	l->style.font_scale = clamp_double(l->style.font_scale,
		LOCKLAYOUT_FONT_SCALE_MIN, LOCKLAYOUT_FONT_SCALE_MAX,
		k_default_style.font_scale);
	l->style.grid_snap = clamp_double(l->style.grid_snap,
		LOCKLAYOUT_GRID_SNAP_MIN, LOCKLAYOUT_GRID_SNAP_MAX,
		k_default_style.grid_snap);
}

void locklayout_defaults(struct locklayout *out) {
	if (!out)
		return;
	memset(out, 0, sizeof(*out));
	out->version = LOCKLAYOUT_VERSION;
	memcpy(out->cards, k_default_cards, sizeof(k_default_cards));
	out->style = k_default_style;
	out->dirty = false;
}

int locklayout_card_index(const char *id) {
	if (!id)
		return -1;
	for (int i = 0; i < LOCKLAYOUT_CARD_COUNT; i++)
		if (strcmp(id, k_card_ids[i]) == 0)
			return i;
	return -1;
}

bool locklayout_card_set(struct locklayout *l, const char *id, bool visible,
		double x, double y, double w, double h) {
	if (!l)
		return false;
	int idx = locklayout_card_index(id);
	if (idx < 0)
		return false;
	if (!isfinite(x) || !isfinite(y) || !isfinite(w) || !isfinite(h))
		return false;
	if (x < 0.0 || x > 1.0 || y < 0.0 || y > 1.0)
		return false;
	if (w < LOCKLAYOUT_CARD_MIN_SIZE || w > LOCKLAYOUT_CARD_MAX_SIZE ||
			h < LOCKLAYOUT_CARD_MIN_SIZE || h > LOCKLAYOUT_CARD_MAX_SIZE)
		return false;
	if (x > (LOCKLAYOUT_CARD_MAX_SIZE - w) + LOCKLAYOUT_EPS ||
			y > (LOCKLAYOUT_CARD_MAX_SIZE - h) + LOCKLAYOUT_EPS)
		return false;
	struct locklayout_card *c = &l->cards[idx];
	double max_x = LOCKLAYOUT_CARD_MAX_SIZE - w;
	double max_y = LOCKLAYOUT_CARD_MAX_SIZE - h;
	c->visible = visible;
	c->x = x > max_x ? max_x : x;
	c->y = y > max_y ? max_y : y;
	c->w = w;
	c->h = h;
	l->dirty = true;
	return true;
}

/* ------------------------------------------------------------------ JSON input */

struct jparse {
	const char *s;
	size_t len;
	size_t pos;
};

static void j_ws(struct jparse *p) {
	while (p->pos < p->len) {
		char c = p->s[p->pos];
		if (c != ' ' && c != '\t' && c != '\n' && c != '\r')
			break;
		p->pos++;
	}
}

static bool j_peek(struct jparse *p, char *out) {
	j_ws(p);
	if (p->pos >= p->len)
		return false;
	*out = p->s[p->pos];
	return true;
}

static bool j_take(struct jparse *p, char want) {
	char c;
	if (!j_peek(p, &c) || c != want)
		return false;
	p->pos++;
	return true;
}

static bool j_literal(struct jparse *p, const char *lit) {
	j_ws(p);
	size_t n = strlen(lit);
	if (n > p->len - p->pos || memcmp(p->s + p->pos, lit, n) != 0)
		return false;
	p->pos += n;
	return true;
}

static int j_hex(char c) {
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static bool j_hex4(struct jparse *p, unsigned *out) {
	if (p->len - p->pos < 4)
		return false;
	unsigned v = 0;
	for (int i = 0; i < 4; i++) {
		int h = j_hex(p->s[p->pos + (size_t)i]);
		if (h < 0)
			return false;
		v = (v << 4) | (unsigned)h;
	}
	p->pos += 4;
	*out = v;
	return true;
}

static void j_append(char *out, size_t cap, size_t *len, unsigned char byte) {
	if (out && *len + 1 < cap)
		out[*len] = (char)byte;
	(*len)++;
}

/* Parses a JSON string, decoding escapes. out may be NULL (discard). The
 * decoded byte count (including embedded NULs and bytes beyond cap) is stored
 * in out_len. out is NUL-terminated whenever cap > 0. */
static bool j_string(struct jparse *p, char *out, size_t cap, size_t *out_len) {
	if (out && cap)
		out[0] = 0;
	if (out_len)
		*out_len = 0;
	if (!j_take(p, '"'))
		return false;
	size_t n = 0;
	bool closed = false;
	while (p->pos < p->len) {
		unsigned char c = (unsigned char)p->s[p->pos++];
		if (c == '"') {
			closed = true;
			break;
		}
		if (c < 0x20)
			return false;
		if (c != '\\') {
			j_append(out, cap, &n, c);
			continue;
		}
		if (p->pos >= p->len)
			return false;
		char e = p->s[p->pos++];
		unsigned char dec;
		switch (e) {
		case '"': dec = '"'; break;
		case '\\': dec = '\\'; break;
		case '/': dec = '/'; break;
		case 'b': dec = '\b'; break;
		case 'f': dec = '\f'; break;
		case 'n': dec = '\n'; break;
		case 'r': dec = '\r'; break;
		case 't': dec = '\t'; break;
		case 'u': {
			unsigned cp;
			if (!j_hex4(p, &cp))
				return false;
			if (cp >= 0xd800 && cp <= 0xdbff) {
				if (p->len - p->pos < 2 || p->s[p->pos] != '\\' ||
						p->s[p->pos + 1] != 'u')
					return false;
				p->pos += 2;
				unsigned lo;
				if (!j_hex4(p, &lo) || lo < 0xdc00 || lo > 0xdfff)
					return false;
				cp = 0x10000u + ((cp - 0xd800u) << 10) + (lo - 0xdc00u);
			} else if (cp >= 0xdc00 && cp <= 0xdfff) {
				return false;
			}
			if (cp <= 0x7f) {
				j_append(out, cap, &n, (unsigned char)cp);
			} else if (cp <= 0x7ff) {
				j_append(out, cap, &n, (unsigned char)(0xc0 | (cp >> 6)));
				j_append(out, cap, &n, (unsigned char)(0x80 | (cp & 0x3f)));
			} else if (cp <= 0xffff) {
				j_append(out, cap, &n, (unsigned char)(0xe0 | (cp >> 12)));
				j_append(out, cap, &n, (unsigned char)(0x80 | ((cp >> 6) & 0x3f)));
				j_append(out, cap, &n, (unsigned char)(0x80 | (cp & 0x3f)));
			} else {
				j_append(out, cap, &n, (unsigned char)(0xf0 | (cp >> 18)));
				j_append(out, cap, &n, (unsigned char)(0x80 | ((cp >> 12) & 0x3f)));
				j_append(out, cap, &n, (unsigned char)(0x80 | ((cp >>6) & 0x3f)));
				j_append(out, cap, &n, (unsigned char)(0x80 | (cp & 0x3f)));
			}
			continue;
		}
		default:
			return false;
		}
		j_append(out, cap, &n, dec);
	}
	if (!closed)
		return false;
	if (out && cap)
		out[n < cap ? n : cap - 1] = 0;
	if (out_len)
		*out_len = n;
	return true;
}

/* Strict JSON number grammar plus a locale-independent conversion. Returns
 * false only when the grammar is invalid; *finite reports whether the value
 * fits a double (huge exponents yield non-finite and are ignored by callers). */
static bool j_number(struct jparse *p, double *val, bool *finite) {
	j_ws(p);
	size_t start = p->pos;
	size_t i = p->pos;
	if (i < p->len && p->s[i] == '-')
		i++;
	if (i >= p->len)
		return false;
	if (p->s[i] == '0') {
		i++;
		if (i < p->len && p->s[i] >= '0' && p->s[i] <= '9')
			return false;
	} else if (p->s[i] >= '1' && p->s[i] <= '9') {
		while (i < p->len && p->s[i] >= '0' && p->s[i] <= '9')
			i++;
	} else {
		return false;
	}
	if (i < p->len && p->s[i] == '.') {
		i++;
		if (i >= p->len || p->s[i] < '0' || p->s[i] > '9')
			return false;
		while (i < p->len && p->s[i] >= '0' && p->s[i] <= '9')
			i++;
	}
	if (i < p->len && (p->s[i] == 'e' || p->s[i] == 'E')) {
		i++;
		if (i < p->len && (p->s[i] == '+' || p->s[i] == '-'))
			i++;
		if (i >= p->len || p->s[i] < '0' || p->s[i] > '9')
			return false;
		while (i < p->len && p->s[i] >= '0' && p->s[i] <= '9')
			i++;
	}

	bool neg = p->s[start] == '-';
	size_t k = start + (neg ? 1u : 0u);
	unsigned long long mant = 0;
	int sig = 0;
	long exp10 = 0;
	bool seen = false;
	while (k < i && p->s[k] >= '0' && p->s[k] <= '9') {
		int d = p->s[k++] - '0';
		if (!seen && d == 0)
			continue;
		seen = true;
		if (sig < 19) {
			mant = mant * 10u + (unsigned long long)d;
			sig++;
		} else {
			exp10++;
		}
	}
	if (k < i && p->s[k] == '.') {
		k++;
		while (k < i && p->s[k] >= '0' && p->s[k] <= '9') {
			int d = p->s[k++] - '0';
			if (!seen && d == 0) {
				exp10--;
				continue;
			}
			seen = true;
			if (sig < 19) {
				mant = mant * 10u + (unsigned long long)d;
				sig++;
				exp10--;
			}
		}
	}
	if (k < i && (p->s[k] == 'e' || p->s[k] == 'E')) {
		k++;
		bool eneg = false;
		if (p->s[k] == '+' || p->s[k] == '-') {
			eneg = p->s[k] == '-';
			k++;
		}
		long e = 0;
		while (k < i) {
			int d = p->s[k++] - '0';
			if (e < 100000)
				e = e * 10 + d;
		}
		exp10 += eneg ? -e : e;
	}

	double v = 0.0;
	if (seen && mant != 0) {
		if (exp10 > 308) {
			v = HUGE_VAL;
		} else if (exp10 < -400) {
			v = 0.0;
		} else {
			v = (double)mant;
			for (long e = 0; e < exp10; e++)
				v *= 10.0;
			for (long e = 0; e > exp10; e--)
				v /= 10.0;
		}
	}
	if (neg)
		v = -v;
	if (val)
		*val = v;
	if (finite)
		*finite = isfinite(v);
	p->pos = i;
	return true;
}

static bool j_skip_value(struct jparse *p, unsigned depth);

static bool j_skip_object(struct jparse *p, unsigned depth) {
	p->pos++; /* '{' */
	char c;
	if (j_peek(p, &c) && c == '}') {
		p->pos++;
		return true;
	}
	for (;;) {
		if (!j_string(p, NULL, 0, NULL))
			return false;
		if (!j_take(p, ':'))
			return false;
		if (!j_skip_value(p, depth + 1))
			return false;
		if (!j_peek(p, &c))
			return false;
		if (c == ',') {
			p->pos++;
			continue;
		}
		if (c == '}') {
			p->pos++;
			return true;
		}
		return false;
	}
}

static bool j_skip_array(struct jparse *p, unsigned depth) {
	p->pos++; /* '[' */
	char c;
	if (j_peek(p, &c) && c == ']') {
		p->pos++;
		return true;
	}
	for (;;) {
		if (!j_skip_value(p, depth + 1))
			return false;
		if (!j_peek(p, &c))
			return false;
		if (c == ',') {
			p->pos++;
			continue;
		}
		if (c == ']') {
			p->pos++;
			return true;
		}
		return false;
	}
}

static bool j_skip_value(struct jparse *p, unsigned depth) {
	if (depth > LOCKLAYOUT_MAX_DEPTH)
		return false;
	char c;
	if (!j_peek(p, &c))
		return false;
	if (c == '{')
		return j_skip_object(p, depth);
	if (c == '[')
		return j_skip_array(p, depth);
	if (c == '"')
		return j_string(p, NULL, 0, NULL);
	if (c == '-' || (c >= '0' && c <= '9'))
		return j_number(p, NULL, NULL);
	if (j_literal(p, "true") || j_literal(p, "false") || j_literal(p, "null"))
		return true;
	return false;
}

static bool j_key_eq(const char *buf, size_t len, const char *lit) {
	size_t n = strlen(lit);
	return len == n && memcmp(buf, lit, n) == 0;
}

/* Consumes one value of an unknown type while reporting whether it was the
 * expected JSON type. Syntax errors always propagate as false. */
static bool j_any_bool(struct jparse *p, unsigned depth, bool *out, bool *ok) {
	char c;
	*ok = false;
	if (j_peek(p, &c) && (c == 't' || c == 'f')) {
		if (c == 't' && j_literal(p, "true")) {
			*out = true;
			*ok = true;
			return true;
		}
		if (c == 'f' && j_literal(p, "false")) {
			*out = false;
			*ok = true;
			return true;
		}
		return false;
	}
	return j_skip_value(p, depth);
}

static bool j_any_number(struct jparse *p, unsigned depth, double *out,
		bool *ok) {
	char c;
	*ok = false;
	if (j_peek(p, &c) && (c == '-' || (c >= '0' && c <= '9'))) {
		bool finite = false;
		double v = 0.0;
		if (!j_number(p, &v, &finite))
			return false;
		if (finite) {
			*out = v;
			*ok = true;
		}
		return true;
	}
	return j_skip_value(p, depth);
}

static bool j_any_string(struct jparse *p, unsigned depth, char *out, size_t cap,
		size_t *len_out, bool *ok) {
	char c;
	*ok = false;
	if (len_out)
		*len_out = 0;
	if (j_peek(p, &c) && c == '"') {
		if (!j_string(p, out, cap, len_out))
			return false;
		*ok = true;
		return true;
	}
	return j_skip_value(p, depth);
}

static bool parse_cards(struct jparse *p, struct locklayout *l, unsigned depth);

static bool parse_card(struct jparse *p, struct locklayout *l, unsigned depth) {
	char id[LOCKLAYOUT_CARD_ID_MAX];
	size_t id_len = 0;
	bool has_id = false, has_visible = false, has_x = false, has_y = false;
	bool has_w = false, has_h = false, visible = false;
	double x = 0.0, y = 0.0, w = 0.0, h = 0.0;
	p->pos++; /* '{' */
	char c;
	if (j_peek(p, &c) && c == '}') {
		p->pos++;
		return true; /* card without an id is ignored */
	}
	for (;;) {
		char key[32];
		size_t klen = 0;
		if (!j_string(p, key, sizeof(key), &klen))
			return false;
		if (!j_take(p, ':'))
			return false;
		bool ok = false;
		if (j_key_eq(key, klen, "id")) {
			size_t n = 0;
			if (!j_any_string(p, depth, id, sizeof(id), &n, &ok))
				return false;
			if (ok && n < sizeof(id) && locklayout_card_index(id) >= 0) {
				id_len = n;
				id[id_len] = 0;
				has_id = true;
			} else {
				has_id = false; /* unknown or malformed id: ignore card */
			}
		} else if (j_key_eq(key, klen, "visible")) {
			bool v = false;
			if (!j_any_bool(p, depth, &v, &ok))
				return false;
			if (ok) {
				visible = v;
				has_visible = true;
			}
		} else if (j_key_eq(key, klen, "x")) {
			double v = 0.0;
			if (!j_any_number(p, depth, &v, &ok))
				return false;
			if (ok) { x = v; has_x = true; }
		} else if (j_key_eq(key, klen, "y")) {
			double v = 0.0;
			if (!j_any_number(p, depth, &v, &ok))
				return false;
			if (ok) { y = v; has_y = true; }
		} else if (j_key_eq(key, klen, "w")) {
			double v = 0.0;
			if (!j_any_number(p, depth, &v, &ok))
				return false;
			if (ok) { w = v; has_w = true; }
		} else if (j_key_eq(key, klen, "h")) {
			double v = 0.0;
			if (!j_any_number(p, depth, &v, &ok))
				return false;
			if (ok) { h = v; has_h = true; }
		} else {
			if (!j_skip_value(p, depth + 1))
				return false;
		}
		if (!j_peek(p, &c))
			return false;
		if (c == ',') {
			p->pos++;
			continue;
		}
		if (c == '}') {
			p->pos++;
			break;
		}
		return false;
	}
	if (!has_id)
		return true;
	int idx = locklayout_card_index(id);
	if (idx < 0)
		return true;
	struct locklayout_card *card = &l->cards[idx];
	if (has_visible)
		card->visible = visible;
	if (has_x)
		card->x = x;
	if (has_y)
		card->y = y;
	if (has_w)
		card->w = w;
	if (has_h)
		card->h = h;
	return true;
}

static bool parse_cards(struct jparse *p, struct locklayout *l, unsigned depth) {
	p->pos++; /* '[' */
	char c;
	if (j_peek(p, &c) && c == ']') {
		p->pos++;
		return true;
	}
	for (;;) {
		if (!j_peek(p, &c))
			return false;
		if (c == '{') {
			if (!parse_card(p, l, depth))
				return false;
		} else if (!j_skip_value(p, depth + 1)) {
			return false;
		}
		if (!j_peek(p, &c))
			return false;
		if (c == ',') {
			p->pos++;
			continue;
		}
		if (c == ']') {
			p->pos++;
			return true;
		}
		return false;
	}
}

static bool parse_custom_card(struct jparse *p, struct locklayout *l,
		unsigned depth) {
	if (l->custom_count >= LOCKLAYOUT_MAX_CUSTOM)
		return j_skip_value(p, depth + 1);
	struct locklayout_custom_card c;
	memset(&c, 0, sizeof(c));
	c.w = 0.20; c.h = 0.12; c.visible = true; c.opacity = 0.86;
	c.radius = 18.0; c.font_scale = 1.0;
	memcpy(c.type, "text", 5);
	p->pos++; /* '{' */
	char ch;
	if (j_peek(p, &ch) && ch == '}') {
		p->pos++;
		l->custom[l->custom_count++] = c;
		return true;
	}
	for (;;) {
		char key[32];
		size_t klen = 0;
		if (!j_string(p, key, sizeof(key), &klen))
			return false;
		if (!j_take(p, ':'))
			return false;
		bool ok = false;
		if (j_key_eq(key, klen, "id") || j_key_eq(key, klen, "type") ||
				j_key_eq(key, klen, "title") || j_key_eq(key, klen, "content") ||
				j_key_eq(key, klen, "color")) {
			char *dst = NULL;
			size_t cap = 0;
			if (j_key_eq(key, klen, "id")) { dst = c.id; cap = sizeof(c.id); }
			else if (j_key_eq(key, klen, "type")) { dst = c.type; cap = sizeof(c.type); }
			else if (j_key_eq(key, klen, "title")) { dst = c.title; cap = sizeof(c.title); }
			else if (j_key_eq(key, klen, "content")) { dst = c.content; cap = sizeof(c.content); }
			else { dst = c.color; cap = sizeof(c.color); }
			size_t n = 0;
			if (!j_any_string(p, depth, dst, cap, &n, &ok))
				return false;
		} else if (j_key_eq(key, klen, "visible") ||
				j_key_eq(key, klen, "blur")) {
			bool v = false;
			if (!j_any_bool(p, depth, &v, &ok))
				return false;
			if (ok) {
				if (j_key_eq(key, klen, "visible")) c.visible = v;
				else c.blur = v;
			}
		} else if (j_key_eq(key, klen, "x") || j_key_eq(key, klen, "y") ||
				j_key_eq(key, klen, "w") || j_key_eq(key, klen, "h") ||
				j_key_eq(key, klen, "opacity") || j_key_eq(key, klen, "radius") ||
				j_key_eq(key, klen, "font_scale")) {
			double v = 0.0;
			if (!j_any_number(p, depth, &v, &ok))
				return false;
			if (ok) {
				if (j_key_eq(key, klen, "x")) c.x = v;
				else if (j_key_eq(key, klen, "y")) c.y = v;
				else if (j_key_eq(key, klen, "w")) c.w = v;
				else if (j_key_eq(key, klen, "h")) c.h = v;
				else if (j_key_eq(key, klen, "opacity")) c.opacity = v;
				else if (j_key_eq(key, klen, "radius")) c.radius = v;
				else c.font_scale = v;
			}
		} else if (!j_skip_value(p, depth + 1)) {
			return false;
		}
		if (!j_peek(p, &ch))
			return false;
		if (ch == ',') { p->pos++; continue; }
		if (ch == '}') { p->pos++; break; }
		return false;
	}
	if (l->custom_count < LOCKLAYOUT_MAX_CUSTOM)
		l->custom[l->custom_count++] = c;
	return true;
}

static bool parse_custom_cards(struct jparse *p, struct locklayout *l,
		unsigned depth) {
	p->pos++; /* '[' */
	char ch;
	if (j_peek(p, &ch) && ch == ']') {
		p->pos++;
		return true;
	}
	for (;;) {
		if (!j_peek(p, &ch))
			return false;
		if (ch == '{') {
			if (!parse_custom_card(p, l, depth))
				return false;
		} else if (!j_skip_value(p, depth + 1)) {
			return false;
		}
		if (!j_peek(p, &ch))
			return false;
		if (ch == ',') { p->pos++; continue; }
		if (ch == ']') { p->pos++; return true; }
		return false;
	}
}

static bool parse_style(struct jparse *p, struct locklayout *l, unsigned depth) {
	p->pos++; /* '{' */
	char c;
	if (j_peek(p, &c) && c == '}') {
		p->pos++;
		return true;
	}
	for (;;) {
		char key[32];
		size_t klen = 0;
		if (!j_string(p, key, sizeof(key), &klen))
			return false;
		if (!j_take(p, ':'))
			return false;
		bool ok = false;
		if (j_key_eq(key, klen, "bg_color") ||
				j_key_eq(key, klen, "fg_color") ||
				j_key_eq(key, klen, "accent_color")) {
			char color[16];
			size_t n = 0;
			if (!j_any_string(p, depth, color, sizeof(color), &n, &ok))
				return false;
			if (ok && n == 0) {
				if (j_key_eq(key, klen, "bg_color")) l->style.bg_color[0] = 0;
				else if (j_key_eq(key, klen, "fg_color")) l->style.fg_color[0] = 0;
				else l->style.accent_color[0] = 0;
			} else if (ok && n == 7) {
				char norm[LOCKLAYOUT_COLOR_MAX];
				normalize_color(color, norm, NULL);
				if (norm[0] == '#') {
					if (j_key_eq(key, klen, "bg_color"))
						memcpy(l->style.bg_color, norm, sizeof(norm));
					else if (j_key_eq(key, klen, "fg_color"))
						memcpy(l->style.fg_color, norm, sizeof(norm));
					else
						memcpy(l->style.accent_color, norm, sizeof(norm));
				}
			}
		} else if (j_key_eq(key, klen, "opacity")) {
			double v = 0.0;
			if (!j_any_number(p, depth, &v, &ok))
				return false;
			if (ok)
				l->style.opacity = v;
		} else if (j_key_eq(key, klen, "radius")) {
			double v = 0.0;
			if (!j_any_number(p, depth, &v, &ok))
				return false;
			if (ok)
				l->style.radius = v;
		} else if (j_key_eq(key, klen, "font_scale")) {
			double v = 0.0;
			if (!j_any_number(p, depth, &v, &ok))
				return false;
			if (ok)
				l->style.font_scale = v;
		} else if (j_key_eq(key, klen, "grid_snap")) {
			double v = 0.0;
			if (!j_any_number(p, depth, &v, &ok))
				return false;
			if (ok)
				l->style.grid_snap = v;
		} else if (j_key_eq(key, klen, "show_media") ||
				j_key_eq(key, klen, "show_caps") ||
				j_key_eq(key, klen, "show_stats")) {
			bool v = false;
			if (!j_any_bool(p, depth, &v, &ok))
				return false;
			if (ok) {
				if (j_key_eq(key, klen, "show_media"))
					l->style.show_media = v;
				else if (j_key_eq(key, klen, "show_caps"))
					l->style.show_caps = v;
				else
					l->style.show_stats = v;
			}
		} else {
			if (!j_skip_value(p, depth + 1))
				return false;
		}
		if (!j_peek(p, &c))
			return false;
		if (c == ',') {
			p->pos++;
			continue;
		}
		if (c == '}') {
			p->pos++;
			return true;
		}
		return false;
	}
}

bool locklayout_parse(const char *json, struct locklayout *out) {
	if (!out)
		return false;
	locklayout_defaults(out);
	if (!json)
		return false;
	size_t len = strlen(json);
	if (len > LOCKLAYOUT_MAX_FILE)
		return false;
	struct locklayout tmp;
	locklayout_defaults(&tmp);
	struct jparse p = { json, len, 0 };
	char c;
	if (!j_take(&p, '{'))
		return false;
	if (j_peek(&p, &c) && c == '}') {
		p.pos++;
	} else {
		for (;;) {
			char key[32];
			size_t klen = 0;
			if (!j_string(&p, key, sizeof(key), &klen))
				return false;
			if (!j_take(&p, ':'))
				return false;
			if (j_key_eq(key, klen, "version")) {
				if (!j_peek(&p, &c) || !(c == '-' || (c >= '0' && c <= '9')))
					return false;
				bool finite = false;
				double v = 0.0;
				if (!j_number(&p, &v, &finite) || !finite ||
						v != (double)LOCKLAYOUT_VERSION)
					return false;
			} else if (j_key_eq(key, klen, "cards")) {
				if (j_peek(&p, &c) && c == '[') {
					if (!parse_cards(&p, &tmp, 2))
						return false;
				} else if (!j_skip_value(&p, 1)) {
					return false;
				}
			} else if (j_key_eq(key, klen, "custom_cards")) {
				if (j_peek(&p, &c) && c == '[') {
					if (!parse_custom_cards(&p, &tmp, 2))
						return false;
				} else if (!j_skip_value(&p, 1)) {
					return false;
				}
			} else if (j_key_eq(key, klen, "style")) {
				if (j_peek(&p, &c) && c == '{') {
					if (!parse_style(&p, &tmp, 2))
						return false;
				} else if (!j_skip_value(&p, 1)) {
					return false;
				}
			} else if (!j_skip_value(&p, 1)) {
				return false;
			}
			if (!j_peek(&p, &c))
				return false;
			if (c == ',') {
				p.pos++;
				continue;
			}
			if (c == '}') {
				p.pos++;
				break;
			}
			return false;
		}
	}
	j_ws(&p);
	if (p.pos != p.len)
		return false;
	normalize_layout(&tmp);
	*out = tmp;
	return true;
}

/* ----------------------------------------------------------------- JSON output */

struct jout {
	char *buf;
	size_t cap;
	size_t len;
	bool ok;
};

static void jo_appendf(struct jout *o, const char *fmt, ...) {
	if (!o->ok)
		return;
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(o->buf + o->len, o->cap - o->len, fmt, ap);
	va_end(ap);
	if (n < 0 || (size_t)n >= o->cap - o->len)
		o->ok = false;
	else
		o->len += (size_t)n;
}

static void jo_append_json_str(struct jout *o, const char *str) {
	if (!o->ok)
		return;
	for (const unsigned char *p = (const unsigned char *)(str ? str : ""); *p; p++) {
		if (*p == '"' || *p == '\\')
			jo_appendf(o, "\\%c", *p);
		else if (*p == '\n')
			jo_appendf(o, "\\n");
		else if (*p == '\r')
			jo_appendf(o, "\\r");
		else if (*p == '\t')
			jo_appendf(o, "\\t");
		else if (*p < 0x20)
			jo_appendf(o, "\\u%04x", (unsigned)*p);
		else
			jo_appendf(o, "%c", *p);
		if (!o->ok)
			return;
	}
}

char *locklayout_to_json(const struct locklayout *l) {
	if (!l)
		return NULL;
	struct locklayout tmp = *l;
	normalize_layout(&tmp);
	char *buf = malloc(LOCKLAYOUT_JSON_MAX);
	if (!buf)
		return NULL;
	struct jout o = { buf, LOCKLAYOUT_JSON_MAX, 0, true };
	jo_appendf(&o, "{\n  \"version\": %d,\n  \"cards\": [\n",
		LOCKLAYOUT_VERSION);
	for (int i = 0; i < LOCKLAYOUT_CARD_COUNT; i++) {
		const struct locklayout_card *c = &tmp.cards[i];
		jo_appendf(&o,
			"    {\"id\": \"%s\", \"visible\": %s, "
			"\"x\": %.6f, \"y\": %.6f, \"w\": %.6f, \"h\": %.6f}%s\n",
			c->id, c->visible ? "true" : "false",
			c->x, c->y, c->w, c->h,
			i + 1 < LOCKLAYOUT_CARD_COUNT ? "," : "");
	}
	jo_appendf(&o, "  ],\n  \"custom_cards\": [");
	for (int i = 0; i < tmp.custom_count; i++) {
		const struct locklayout_custom_card *cc = &tmp.custom[i];
		jo_appendf(&o, "%s\n    {\"id\": \"", i ? "," : "");
		jo_append_json_str(&o, cc->id);
		jo_appendf(&o, "\", \"type\": \"");
		jo_append_json_str(&o, cc->type);
		jo_appendf(&o, "\", \"title\": \"");
		jo_append_json_str(&o, cc->title);
		jo_appendf(&o, "\", \"content\": \"");
		jo_append_json_str(&o, cc->content);
		jo_appendf(&o, "\", \"color\": \"");
		jo_append_json_str(&o, cc->color);
		jo_appendf(&o,
			"\", \"visible\": %s, \"x\": %.6f, \"y\": %.6f, "
			"\"w\": %.6f, \"h\": %.6f, \"opacity\": %.6f, "
			"\"blur\": %s, \"radius\": %.6f, \"font_scale\": %.6f}",
			cc->visible ? "true" : "false", cc->x, cc->y, cc->w, cc->h,
			cc->opacity, cc->blur ? "true" : "false", cc->radius,
			cc->font_scale);
	}
	jo_appendf(&o, "%s],\n", tmp.custom_count ? "\n  " : "");
	const struct locklayout_style *s = &tmp.style;
	jo_appendf(&o,
		"  \"style\": {\n"
		"    \"bg_color\": \"%s\",\n"
		"    \"fg_color\": \"%s\",\n"
		"    \"accent_color\": \"%s\",\n"
		"    \"opacity\": %.6f,\n"
		"    \"radius\": %.6f,\n"
		"    \"font_scale\": %.6f,\n"
		"    \"grid_snap\": %.6f,\n"
		"    \"show_media\": %s,\n"
		"    \"show_caps\": %s,\n"
		"    \"show_stats\": %s\n"
		"  }\n}\n",
		s->bg_color, s->fg_color, s->accent_color,
		s->opacity, s->radius, s->font_scale, s->grid_snap,
		s->show_media ? "true" : "false",
		s->show_caps ? "true" : "false",
		s->show_stats ? "true" : "false");
	if (!o.ok) {
		free(buf);
		return NULL;
	}
	return buf;
}

/* --------------------------------------------------------------- filesystem */

const char *locklayout_path(char *buf, size_t cap) {
	if (!buf || cap == 0)
		return NULL;
	buf[0] = 0;
	const char *xdg = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	int n;
	if (xdg && xdg[0] == '/') {
		n = snprintf(buf, cap, "%s/polaris/lock-layout.json", xdg);
	} else if (home && home[0] == '/') {
		n = snprintf(buf, cap, "%s/.config/polaris/lock-layout.json", home);
	} else {
		return NULL;
	}
	if (n < 0 || (size_t)n >= cap) {
		buf[0] = 0;
		return NULL;
	}
	return buf;
}

static bool read_fd_bounded(int fd, size_t max, char **out, size_t *len_out) {
	*out = NULL;
	*len_out = 0;
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 ||
			(uintmax_t)st.st_size > (uintmax_t)max)
		return false;
	char *buf = malloc(max + 2);
	if (!buf)
		return false;
	size_t len = 0;
	while (len <= max) {
		ssize_t n = read(fd, buf + len, (max + 1) - len);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			free(buf);
			return false;
		}
		if (n == 0)
			break;
		len += (size_t)n;
	}
	if (len > max) {
		free(buf);
		return false;
	}
	buf[len] = 0;
	*out = buf;
	*len_out = len;
	return true;
}

bool locklayout_load(struct locklayout *out) {
	if (!out)
		return false;
	locklayout_defaults(out);
	char path[LOCKLAYOUT_PATH_MAX];
	if (!locklayout_path(path, sizeof(path)))
		return false;
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0)
		return false;
	char *data = NULL;
	size_t len = 0;
	bool ok = read_fd_bounded(fd, LOCKLAYOUT_MAX_FILE, &data, &len);
	(void)close(fd);
	if (!ok)
		return false;
	if (memchr(data, 0, len) != NULL) {
		free(data);
		return false; /* embedded NUL: truncated/corrupt file */
	}
	struct locklayout parsed;
	bool valid = locklayout_parse(data, &parsed);
	free(data);
	if (!valid)
		return false; /* out already holds defaults */
	*out = parsed;
	return true;
}

/* mkdir -p for absolute directory paths. Existing components (including
 * symlinked parent directories chosen by the user) are left alone; the final
 * config directory is re-opened with O_NOFOLLOW by the caller. */
static bool ensure_dir(const char *path) {
	size_t len = strlen(path);
	if (len == 0 || len >= LOCKLAYOUT_PATH_MAX || path[0] != '/')
		return false;
	char tmp[LOCKLAYOUT_PATH_MAX];
	memcpy(tmp, path, len + 1);
	for (char *q = tmp + 1; *q; q++) {
		if (*q != '/')
			continue;
		*q = 0;
		if (mkdir(tmp, 0700) != 0 && errno != EEXIST)
			return false;
		*q = '/';
	}
	if (mkdir(tmp, 0700) != 0 && errno != EEXIST)
		return false;
	return true;
}

static bool path_parent(const char *path, char *dir, size_t cap) {
	const char *slash = strrchr(path, '/');
	if (!slash || slash == path)
		return false;
	size_t n = (size_t)(slash - path);
	if (n >= cap)
		return false;
	memcpy(dir, path, n);
	dir[n] = 0;
	return true;
}

static bool write_all(int fd, const char *data, size_t len) {
	size_t off = 0;
	while (off < len) {
		ssize_t n = write(fd, data + off, len - off);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			return false;
		}
		if (n == 0)
			return false;
		off += (size_t)n;
	}
	return true;
}

bool locklayout_save(const struct locklayout *l) {
	if (!l)
		return false;
	char *json = locklayout_to_json(l);
	if (!json)
		return false;
	size_t len = strlen(json);
	if (len == 0 || len > LOCKLAYOUT_MAX_FILE) {
		free(json);
		return false;
	}
	char path[LOCKLAYOUT_PATH_MAX];
	char dir[LOCKLAYOUT_PATH_MAX];
	if (!locklayout_path(path, sizeof(path)) ||
			!path_parent(path, dir, sizeof(dir))) {
		free(json);
		return false;
	}
	const char *base = strrchr(path, '/');
	base = base ? base + 1 : NULL;
	if (!base || !*base || strcmp(base, ".") == 0 || strcmp(base, "..") == 0) {
		free(json);
		return false;
	}
	if (!ensure_dir(dir)) {
		free(json);
		return false;
	}
	int dfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
	if (dfd < 0) {
		free(json);
		return false;
	}
	struct stat dst;
	if (fstat(dfd, &dst) != 0 || !S_ISDIR(dst.st_mode) ||
			dst.st_uid != geteuid() || (dst.st_mode & 0022) != 0) {
		(void)close(dfd);
		free(json);
		return false;
	}

	int fd = -1;
	char tmp[128];
	tmp[0] = 0;
	for (unsigned attempt = 0; attempt < 128; attempt++) {
		int n = snprintf(tmp, sizeof(tmp), ".lock-layout.json.tmp.%ld.%u",
			(long)getpid(), attempt);
		if (n < 0 || (size_t)n >= sizeof(tmp)) {
			tmp[0] = 0;
			break;
		}
		fd = openat(dfd, tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC |
			O_NOFOLLOW, 0600);
		if (fd >= 0 || errno != EEXIST)
			break;
	}
	if (fd < 0) {
		/* O_EXCL guarantees tmp was not created by us in this case. */
		(void)close(dfd);
		free(json);
		return false;
	}

	bool ok = write_all(fd, json, len);
	if (ok && fsync(fd) != 0)
		ok = false;
	if (close(fd) != 0)
		ok = false;
	if (ok && renameat(dfd, tmp, dfd, base) != 0)
		ok = false;
	if (!ok) {
		(void)unlinkat(dfd, tmp, 0);
		(void)close(dfd);
		free(json);
		return false;
	}
	/* The rename is committed; still fsync the directory so a crash cannot
	 * lose the directory entry. Report failure if that durability step fails. */
	if (fsync(dfd) != 0)
		ok = false;
	(void)close(dfd);
	free(json);
	return ok;
}
