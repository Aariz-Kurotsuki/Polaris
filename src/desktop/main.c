#include "ui.h"
#include "util.h"
#include "log.h"
#include "config.h"
#include "theme.h"
#include "ipc.h"
#include "icons.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon.h>

#define MAX_ICONS 4096
#define MAX_CLIP 128
#define MAX_MENU_ITEMS 16

enum {
	A_NONE = 0,
	A_OPEN,
	A_RENAME,
	A_COPY,
	A_CUT,
	A_PASTE,
	A_TRASH,
	A_DELETE,
	A_NEW_FOLDER,
	A_NEW_FILE,
	A_SELECT_ALL,
	A_SORT,
	A_OPEN_TERMINAL,
	A_SETTINGS,
};

struct dicon {
	char *name;
	char *path;
	bool is_dir;
	bool is_desktop;
	bool is_exec;
	int col, row;
	bool selected;
	bool on_desktop; /* always true; kept for clarity */
};

struct saved_pos {
	char *name;
	int col, row;
};

struct dmenu_item {
	const char *label;
	int action;
	bool sep;
	bool enabled;
	bool danger;
};

struct dmenu {
	bool open;
	double x, y;
	struct dmenu_item items[MAX_MENU_ITEMS];
	int nitems;
	int hover;
};

struct desktop_state {
	struct pui_app *app;
	struct pui_icon_cache *icon_cache;
	struct pconfig config;
	struct ptheme theme;
	char *config_path;
	char *desktop_dir;
	char *config_dir;
	char *state_file;
	time_t config_mtime;
	int64_t next_config_check;

	int win_w, win_h;

	struct dicon *icons;
	int nicons;

	/* Saved grid positions loaded from state. */
	struct saved_pos *saved;
	int nsaved;

	/* Pointer / keyboard state. */
	double px, py;
	int hover;
	uint32_t mods;
	bool mouse_down;
	double press_x, press_y;
	int drag_mode;      /* 0 none, 1 icon press, 2 icon drag, 3 rubberband */
	int press_icon;
	int anchor;
	bool drag_active;
	double drag_dx, drag_dy;
	struct dicon **rubber_base; /* selection snapshot during rubberband */
	bool rubber_base_ok;
	double rubber_x0, rubber_y0, rubber_x1, rubber_y1;

	int64_t last_click_ms;
	int last_click_idx;

	/* Inline rename. */
	int editing_idx;
	char edit_buf[256];
	bool edit_replace;
	char edit_orig[256];

	/* Context menu. */
	struct dmenu menu;

	/* Confirmation dialog. */
	bool confirm_open;
	int confirm_action;
	char **confirm_paths;
	int nconfirm;
	int confirm_hover; /* 0 cancel, 1 confirm */

	/* Internal clipboard. */
	char *clip[MAX_CLIP];
	int nclip;
	bool clip_cut;

	/* Transient message toast. */
	char msg[160];
	int64_t msg_until;

	/* Filesystem watch. */
	int inotify_fd;
	int wd;
	bool fs_dirty;

	char **selected_after; /* heap names to select after reload */
	int nselected_after;
};

static int64_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static double ui_scale_of(const struct desktop_state *st) {
	double sc = st->config.ui_scale;
	if (sc < 0.75)
		sc = 0.75;
	if (sc > 2.0)
		sc = 2.0;
	return sc;
}

static const char *font_of(const struct desktop_state *st) {
	return st->config.font[0] ? st->config.font : "Sans 10";
}

static void set_msg(struct desktop_state *st, const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(st->msg, sizeof(st->msg), fmt, ap);
	va_end(ap);
	st->msg_until = now_ms() + 3500;
}

static bool ipc_cmd(const char *line) {
	if (!line || !*line)
		return false;
	int fd = ipc_connect();
	if (fd < 0)
		return false;
	bool ok = ipc_send_line(fd, "%s", line);
	close(fd);
	return ok;
}

/* ------------------------------------------------------------------ small helpers */

static bool has_suffix(const char *s, const char *suffix) {
	if (!s || !suffix)
		return false;
	size_t sl = strlen(s), su = strlen(suffix);
	return sl >= su && strcmp(s + sl - su, suffix) == 0;
}

static char *base_name(const char *path) {
	const char *slash = path ? strrchr(path, '/') : NULL;
	return xstrdup(slash ? slash + 1 : (path ? path : ""));
}

static void set_selected_after(struct desktop_state *st, char **names, int n) {
	for (int i = 0; i < st->nselected_after; i++)
		free(st->selected_after[i]);
	free(st->selected_after);
	st->selected_after = names;
	st->nselected_after = n;
}

/* ------------------------------------------------------------------ layout state */

/* Icon tile edge in output pixels: desktop_icon_size (24..128 logical, default
 * 48) scaled by ui_scale. Grid cells grow with the tile while label space stays
 * constant; at the default 48 the grid is 96x104 logical pixels as before. */
static double icon_tile_px(const struct desktop_state *st) {
	double sc = ui_scale_of(st);
	int size = st->config.desktop_icon_size;
	if (size < 24)
		size = 24;
	if (size > 128)
		size = 128;
	return (double)size * sc;
}

static void grid_metrics(const struct desktop_state *st, int *cols, int *rows,
		double *cell_w, double *cell_h) {
	double sc = ui_scale_of(st);
	double cw = icon_tile_px(st) + 48.0 * sc;
	double ch = icon_tile_px(st) + 56.0 * sc;
	if (cw < 80.0 * sc)
		cw = 80.0 * sc;
	if (ch < 84.0 * sc)
		ch = 84.0 * sc;
	int w = st->win_w > 0 ? st->win_w : 1024;
	int h = st->win_h > 0 ? st->win_h : 600;
	int c = (int)(w / cw);
	int r = (int)(h / ch);
	if (c < 1)
		c = 1;
	if (r < 1)
		r = 1;
	if (cell_w)
		*cell_w = cw;
	if (cell_h)
		*cell_h = ch;
	if (cols)
		*cols = c;
	if (rows)
		*rows = r;
}

static void icon_origin(const struct desktop_state *st, int idx, double *x, double *y) {
	int cols = 1, rows = 1;
	double cw = 96, ch = 104;
	grid_metrics(st, &cols, &rows, &cw, &ch);
	if (!st->icons || idx < 0 || idx >= st->nicons) {
		*x = 0;
		*y = 0;
		return;
	}
	int col = st->icons[idx].col;
	int row = st->icons[idx].row;
	if (col < 0)
		col = 0;
	if (row < 0)
		row = 0;
	if (col >= cols)
		col = cols - 1;
	if (row >= rows)
		row = rows - 1;
	*x = col * cw;
	*y = row * ch;
}

static int icon_at(struct desktop_state *st, double px, double py) {
	if (!st->config.desktop_icons)
		return -1;
	double cw = 96, ch = 104;
	grid_metrics(st, NULL, NULL, &cw, &ch);
	double sc = ui_scale_of(st);
	/* Use the cell bounds (with drag offsets applied to visual positions). */
	for (int i = st->nicons - 1; i >= 0; i--) {
		double x, y;
		icon_origin(st, i, &x, &y);
		if (st->drag_mode == 2 && st->drag_active && st->icons[i].selected) {
			x += st->drag_dx;
			y += st->drag_dy;
		}
		if (px >= x && px < x + cw && py >= y && py < y + ch)
			return i;
		(void)sc;
	}
	return -1;
}

static void clear_selection(struct desktop_state *st) {
	for (int i = 0; i < st->nicons; i++)
		st->icons[i].selected = false;
}

static int selected_count(const struct desktop_state *st) {
	int n = 0;
	for (int i = 0; i < st->nicons; i++)
		if (st->icons[i].selected)
			n++;
	return n;
}

static char **collect_selected(struct desktop_state *st, int *n_out) {
	int n = selected_count(st);
	char **out = n > 0 ? xcalloc((size_t)n, sizeof(char *)) : NULL;
	int k = 0;
	for (int i = 0; i < st->nicons; i++) {
		if (!st->icons[i].selected)
			continue;
		out[k++] = xstrdup(st->icons[i].name);
	}
	*n_out = k;
	return out;
}

/* ------------------------------------------------------------------ saved positions */

static void saved_pos_free(struct desktop_state *st) {
	for (int i = 0; i < st->nsaved; i++)
		free(st->saved[i].name);
	free(st->saved);
	st->saved = NULL;
	st->nsaved = 0;
}

static int saved_cost(const void *a, const void *b) {
	const struct saved_pos *pa = a, *pb = b;
	return strcmp(pa->name, pb->name);
}

static void load_saved_positions(struct desktop_state *st) {
	saved_pos_free(st);
	if (!st->state_file)
		return;
	char *data = read_file(st->state_file, 512 * 1024, NULL);
	if (!data)
		return;
	char *save = NULL;
	int cap = 0;
	for (char *line = strtok_r(data, "\n", &save); line;
			line = strtok_r(NULL, "\n", &save)) {
		char *t1 = strchr(line, '\t');
		if (!t1)
			continue;
		*t1 = 0;
		char *t2 = strchr(t1 + 1, '\t');
		if (!t2)
			continue;
		*t2 = 0;
		int col = atoi(line);
		int row = atoi(t1 + 1);
		const char *name = t2 + 1;
		if (!*name || col < 0 || row < 0 || col > 1000 || row > 1000)
			continue;
		if (st->nsaved == cap) {
			cap = cap ? cap * 2 : 32;
			st->saved = xrealloc(st->saved, (size_t)cap * sizeof(*st->saved));
		}
		st->saved[st->nsaved].name = xstrdup(name);
		st->saved[st->nsaved].col = col;
		st->saved[st->nsaved].row = row;
		st->nsaved++;
	}
	qsort(st->saved, (size_t)st->nsaved, sizeof(*st->saved), saved_cost);
	free(data);
}

static const struct saved_pos *saved_find(const struct desktop_state *st, const char *name) {
	int lo = 0, hi = st->nsaved - 1;
	while (lo <= hi) {
		int mid = lo + (hi - lo) / 2;
		int c = strcmp(st->saved[mid].name, name);
		if (c == 0)
			return &st->saved[mid];
		if (c < 0)
			lo = mid + 1;
		else
			hi = mid - 1;
	}
	return NULL;
}

/* Mirror the current manual icon cells into the in-memory saved table so a
 * later relayout (resize, auto-arrange toggle, reload) keeps them. */
static void sync_saved_from_icons(struct desktop_state *st) {
	saved_pos_free(st);
	if (st->nicons <= 0)
		return;
	st->saved = xcalloc((size_t)st->nicons, sizeof(*st->saved));
	int n = 0;
	for (int i = 0; i < st->nicons; i++) {
		const char *name = st->icons[i].name;
		if (!name || !*name || st->icons[i].col < 0 || st->icons[i].row < 0)
			continue;
		st->saved[n].name = xstrdup(name);
		st->saved[n].col = st->icons[i].col;
		st->saved[n].row = st->icons[i].row;
		n++;
	}
	st->nsaved = n;
	if (n > 1)
		qsort(st->saved, (size_t)n, sizeof(*st->saved), saved_cost);
}

static void save_layout(struct desktop_state *st) {
	/* Auto-arranged icons are never persisted as manual positions. */
	if (!st->state_file || st->config.desktop_auto_arrange)
		return;
	struct strbuf sb;
	strbuf_init(&sb);
	for (int i = 0; i < st->nicons; i++) {
		const char *name = st->icons[i].name;
		if (!name || !*name || strpbrk(name, "\t\n\r"))
			continue;
		strbuf_appendf(&sb, "%d\t%d\t%s\n", st->icons[i].col, st->icons[i].row, name);
	}
	if (sb.data)
		(void)write_file_atomic(st->state_file, sb.data, sb.len);
	strbuf_free(&sb);
}

/* ------------------------------------------------------------------ icon loading */

static void free_icons(struct desktop_state *st) {
	for (int i = 0; i < st->nicons; i++) {
		free(st->icons[i].name);
		free(st->icons[i].path);
	}
	free(st->icons);
	st->icons = NULL;
	st->nicons = 0;
}

static int icon_cmp(const void *a, const void *b) {
	const struct dicon *ia = a, *ib = b;
	if (ia->is_dir != ib->is_dir)
		return ia->is_dir ? -1 : 1;
	int c = strcasecmp(ia->name, ib->name);
	if (c != 0)
		return c;
	return strcmp(ia->name, ib->name);
}

static void resolve_layout(struct desktop_state *st) {
	if (st->nicons <= 0)
		return;
	int cols = 1, rows = 1;
	grid_metrics(st, &cols, &rows, NULL, NULL);
	size_t ncells = (size_t)cols * (size_t)rows;
	if (ncells < 1)
		ncells = 1;
	unsigned char *used = xcalloc(ncells, 1);
	/* First pass: honour saved positions that still fit without collision.
	 * Auto-arrange skips saved positions so icons stay in sorted order. */
	bool auto_arrange = st->config.desktop_auto_arrange;
	for (int i = 0; i < st->nicons; i++) {
		struct dicon *ic = &st->icons[i];
		ic->col = -1;
		ic->row = -1;
		const struct saved_pos *sp = auto_arrange ? NULL : saved_find(st, ic->name);
		if (!sp)
			continue;
		int c = sp->col, r = sp->row;
		if (c < 0 || r < 0 || c >= cols || r >= rows)
			continue;
		size_t idx = (size_t)r * (size_t)cols + (size_t)c;
		if (used[idx])
			continue;
		used[idx] = 1;
		ic->col = c;
		ic->row = r;
	}
	/* Second pass: first free cell, column-major (top to bottom, then next column). */
	for (int i = 0; i < st->nicons; i++) {
		struct dicon *ic = &st->icons[i];
		if (ic->col >= 0 && ic->row >= 0)
			continue;
		bool placed = false;
		for (int c = 0; c < cols && !placed; c++) {
			for (int r = 0; r < rows; r++) {
				size_t idx = (size_t)r * (size_t)cols + (size_t)c;
				if (!used[idx]) {
					used[idx] = 1;
					ic->col = c;
					ic->row = r;
					placed = true;
					break;
				}
			}
		}
		if (!placed) {
			ic->col = i % cols;
			ic->row = (i / cols) % rows;
		}
	}
	free(used);
}

static void reload_icons(struct desktop_state *st, bool save_after) {
	/* Preserve selection by name. */
	int nold_sel = selected_count(st);
	char **old_sel = nold_sel > 0 ? xcalloc((size_t)nold_sel, sizeof(char *)) : NULL;
	int k = 0;
	for (int i = 0; i < st->nicons && old_sel; i++)
		if (st->icons[i].selected)
			old_sel[k++] = xstrdup(st->icons[i].name);

	/* Snapshot current positions so existing icons keep their cells when the
	 * directory changes (new files land in the first free cell instead of
	 * reshuffling everything). */
	int nprev = 0;
	struct saved_pos *prev = st->nicons > 0
		? xcalloc((size_t)st->nicons, sizeof(*prev)) : NULL;
	for (int i = 0; i < st->nicons; i++) {
		if (!st->icons[i].name || st->icons[i].col < 0 || st->icons[i].row < 0)
			continue;
		prev[nprev].name = xstrdup(st->icons[i].name);
		prev[nprev].col = st->icons[i].col;
		prev[nprev].row = st->icons[i].row;
		nprev++;
	}

	/* Preserve an active rename by name. */
	char *edit_name = NULL;
	bool was_editing = st->editing_idx >= 0 && st->editing_idx < st->nicons;
	if (was_editing)
		edit_name = xstrdup(st->icons[st->editing_idx].name);
	char edit_buf_copy[sizeof(st->edit_buf)];
	char edit_orig_copy[sizeof(st->edit_orig)];
	bool edit_replace_copy = st->edit_replace;
	memcpy(edit_buf_copy, st->edit_buf, sizeof(edit_buf_copy));
	memcpy(edit_orig_copy, st->edit_orig, sizeof(edit_orig_copy));

	free_icons(st);
	load_saved_positions(st);

	/* Merge the previous positions for names that are not already pinned by
	 * saved positions. Both arrays are sorted by name. */
	if (nprev > 0) {
		qsort(prev, (size_t)nprev, sizeof(*prev), saved_cost);
		int cap = st->nsaved + nprev;
		struct saved_pos *merged = xcalloc((size_t)cap, sizeof(*merged));
		int mi = 0, ai = 0, bi = 0;
		while (ai < st->nsaved || bi < nprev) {
			if (ai < st->nsaved && bi < nprev) {
				int c = strcmp(st->saved[ai].name, prev[bi].name);
				if (c < 0) {
					merged[mi++] = st->saved[ai++];
				} else if (c > 0) {
					merged[mi++] = prev[bi];
					prev[bi++].name = NULL;
				} else {
					merged[mi++] = st->saved[ai++];
					free(prev[bi].name);
					prev[bi++].name = NULL;
				}
			} else if (ai < st->nsaved) {
				merged[mi++] = st->saved[ai++];
			} else {
				merged[mi++] = prev[bi];
				prev[bi++].name = NULL;
			}
		}
		free(st->saved);
		st->saved = merged;
		st->nsaved = mi;
	}
	for (int i = 0; i < nprev; i++)
		free(prev[i].name);
	free(prev);

	/* Remember names selected after an operation. */
	int want_n = st->nselected_after;
	char **want = NULL;
	if (want_n > 0) {
		want = xcalloc((size_t)want_n, sizeof(char *));
		for (int i = 0; i < want_n; i++)
			want[i] = xstrdup(st->selected_after[i]);
	}

	if (st->desktop_dir) {
		DIR *d = opendir(st->desktop_dir);
		if (d) {
			struct dirent *de;
			int cap = 0;
			while ((de = readdir(d)) != NULL) {
				if (st->nicons >= MAX_ICONS)
					break;
				const char *n = de->d_name;
				if (!n || !*n || n[0] == '.')
					continue;
				char *full = path_join(st->desktop_dir, n);
				struct stat sb;
				if (lstat(full, &sb) != 0) {
					free(full);
					continue;
				}
				if (st->nicons == cap) {
					cap = cap ? cap * 2 : 64;
					st->icons = xrealloc(st->icons,
						(size_t)cap * sizeof(*st->icons));
				}
				struct dicon *ic = &st->icons[st->nicons];
				memset(ic, 0, sizeof(*ic));
				ic->name = xstrdup(n);
				ic->path = full;
				ic->is_dir = S_ISDIR(sb.st_mode);
				ic->is_desktop = S_ISREG(sb.st_mode) && has_suffix(n, ".desktop");
				ic->is_exec = S_ISREG(sb.st_mode) && (sb.st_mode & 0111) != 0;
				ic->col = -1;
				ic->row = -1;
				ic->on_desktop = true;
				st->nicons++;
			}
			closedir(d);
			qsort(st->icons, (size_t)st->nicons, sizeof(*st->icons), icon_cmp);
		}
	}
	resolve_layout(st);

	/* Restore selection: explicit post-op names win, otherwise previous selection. */
	bool used_want = false;
	if (want && want_n > 0) {
		for (int i = 0; i < st->nicons; i++) {
			for (int j = 0; j < want_n; j++) {
				if (want[j] && strcmp(st->icons[i].name, want[j]) == 0) {
					st->icons[i].selected = true;
					used_want = true;
					break;
				}
			}
		}
		if (!used_want && old_sel) {
			for (int i = 0; i < st->nicons; i++)
				for (int j = 0; j < nold_sel; j++)
					if (old_sel[j] && strcmp(st->icons[i].name, old_sel[j]) == 0) {
						st->icons[i].selected = true;
						break;
					}
		}
	} else if (old_sel) {
		for (int i = 0; i < st->nicons; i++)
			for (int j = 0; j < nold_sel; j++)
				if (old_sel[j] && strcmp(st->icons[i].name, old_sel[j]) == 0) {
					st->icons[i].selected = true;
					break;
				}
	}
	for (int i = 0; i < nold_sel; i++)
		free(old_sel[i]);
	free(old_sel);
	if (want) {
		for (int i = 0; i < want_n; i++)
			free(want[i]);
		free(want);
		set_selected_after(st, NULL, 0);
	}

	/* Restore editing index if the icon still exists. */
	st->editing_idx = -1;
	if (was_editing && edit_name) {
		for (int i = 0; i < st->nicons; i++) {
			if (strcmp(st->icons[i].name, edit_name) == 0) {
				st->editing_idx = i;
				memcpy(st->edit_buf, edit_buf_copy, sizeof(st->edit_buf));
				memcpy(st->edit_orig, edit_orig_copy, sizeof(st->edit_orig));
				st->edit_replace = edit_replace_copy;
				break;
			}
		}
	}
	free(edit_name);

	if (st->anchor >= st->nicons)
		st->anchor = -1;
	if (st->hover >= st->nicons)
		st->hover = -1;
	if (save_after)
		save_layout(st);
}

/* ------------------------------------------------------------------ messages / clipboard */

static void clipboard_clear(struct desktop_state *st) {
	for (int i = 0; i < st->nclip; i++)
		free(st->clip[i]);
	st->nclip = 0;
	st->clip_cut = false;
}

static void clipboard_set(struct desktop_state *st, bool cut) {
	char **names = NULL;
	int n = 0;
	names = collect_selected(st, &n);
	if (n <= 0) {
		free(names);
		return;
	}
	clipboard_clear(st);
	int k = 0;
	for (int i = 0; i < n && k < MAX_CLIP; i++) {
		char *full = path_join(st->desktop_dir, names[i]);
		st->clip[k++] = full;
	}
	st->nclip = k;
	st->clip_cut = cut;
	for (int i = 0; i < n; i++)
		free(names[i]);
	free(names);
	set_msg(st, cut ? "Cut %d item%s" : "Copied %d item%s", k, k == 1 ? "" : "s");
}

/* ------------------------------------------------------------------ filesystem ops */

static bool copy_path(const char *src, const char *dst, int depth) {
	if (!src || !dst || depth > 32)
		return false;
	struct stat sb;
	if (lstat(src, &sb) != 0)
		return false;
	if (S_ISLNK(sb.st_mode)) {
		char target[PATH_MAX];
		ssize_t n = readlink(src, target, sizeof(target) - 1);
		if (n < 0)
			return false;
		target[n] = 0;
		return symlink(target, dst) == 0;
	}
	if (S_ISDIR(sb.st_mode)) {
		if (mkdir(dst, 0700) != 0)
			return false;
		DIR *d = opendir(src);
		if (!d)
			return false;
		bool ok = true;
		struct dirent *de;
		while ((de = readdir(d)) != NULL && ok) {
			if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0)
				continue;
			char *s = path_join(src, de->d_name);
			char *t = path_join(dst, de->d_name);
			if (!copy_path(s, t, depth + 1))
				ok = false;
			free(s);
			free(t);
		}
		closedir(d);
		(void)chmod(dst, sb.st_mode & 0777);
		return ok;
	}
	if (!S_ISREG(sb.st_mode))
		return false;
	int in = open(src, O_RDONLY | O_CLOEXEC);
	if (in < 0)
		return false;
	int out = open(dst, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (out < 0) {
		close(in);
		return false;
	}
	bool ok = true;
	char buf[65536];
	for (;;) {
		ssize_t n = read(in, buf, sizeof(buf));
		if (n < 0) {
			if (errno == EINTR)
				continue;
			ok = false;
			break;
		}
		if (n == 0)
			break;
		ssize_t off = 0;
		while (off < n) {
			ssize_t w = write(out, buf + off, (size_t)(n - off));
			if (w < 0) {
				if (errno == EINTR)
					continue;
				ok = false;
				break;
			}
			off += w;
		}
		if (!ok)
			break;
	}
	(void)fchmod(out, sb.st_mode & 0777);
	if (close(out) != 0)
		ok = false;
	close(in);
	if (ok)
		(void)chmod(dst, sb.st_mode & 0777);
	else
		unlink(dst);
	return ok;
}

static bool remove_tree(const char *path, int depth) {
	if (!path || depth > 32)
		return false;
	struct stat sb;
	if (lstat(path, &sb) != 0)
		return false;
	if (S_ISDIR(sb.st_mode)) {
		DIR *d = opendir(path);
		if (!d)
			return false;
		bool ok = true;
		struct dirent *de;
		while ((de = readdir(d)) != NULL) {
			if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0)
				continue;
			char *child = path_join(path, de->d_name);
			if (!remove_tree(child, depth + 1))
				ok = false;
			free(child);
		}
		closedir(d);
		if (rmdir(path) != 0)
			ok = false;
		return ok;
	}
	return unlink(path) == 0;
}

static bool exists_path(const char *path) {
	struct stat sb;
	return lstat(path, &sb) == 0;
}

/* Builds a unique destination path inside dir. copy_style adds " (copy)" before
 * the extension; move_style adds " (2)". */
static char *unique_dest(const char *dir, const char *name, bool copy_style) {
	if (!dir || !name || !*name)
		return NULL;
	char *cand = path_join(dir, name);
	if (!exists_path(cand))
		return cand;
	free(cand);
	const char *dot = strrchr(name, '.');
	if (dot == name || !dot)
		dot = NULL;
	size_t stem_len = dot ? (size_t)(dot - name) : strlen(name);
	const char *ext = dot ? dot : "";
	char *stem = xstrndup(name, stem_len);
	for (int i = 1; i < 10000; i++) {
		char suffix[48];
		if (copy_style) {
			if (i == 1)
				snprintf(suffix, sizeof(suffix), " (copy)");
			else
				snprintf(suffix, sizeof(suffix), " (copy %d)", i);
		} else {
			if (i == 1)
				snprintf(suffix, sizeof(suffix), " (copy)");
			else
				snprintf(suffix, sizeof(suffix), " (%d)", i + 1);
		}
		char *outname = xasprintf("%s%s%s", stem, suffix, ext);
		char *out = path_join(dir, outname);
		free(outname);
		if (!exists_path(out)) {
			free(stem);
			return out;
		}
		free(out);
	}
	free(stem);
	return NULL;
}

/* ------------------------------------------------------------------ trash */

static char *trash_root(void) {
	const char *xdg = getenv("XDG_DATA_HOME");
	char *root;
	if (xdg && xdg[0] == '/')
		root = path_join(xdg, "Trash");
	else {
		const char *home = getenv("HOME");
		if (!home || !*home)
			home = "/tmp";
		char *base = path_join(home, ".local/share");
		root = path_join(base, "Trash");
		free(base);
	}
	return root;
}

static void url_encode_path(const char *s, struct strbuf *sb) {
	if (!s)
		return;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		unsigned char c = *p;
		if (isalnum(c) || c == '/' || c == '-' || c == '_' || c == '.' || c == '~')
			strbuf_append_ch(sb, (char)c);
		else
			strbuf_appendf(sb, "%%%02X", c);
	}
}

static char *make_trash_info(const char *orig_path) {
	struct strbuf sb;
	strbuf_init(&sb);
	strbuf_append(&sb, "[Trash Info]\nPath=");
	url_encode_path(orig_path, &sb);
	time_t now = time(NULL);
	struct tm tmv;
	localtime_r(&now, &tmv);
	char date[32];
	strftime(date, sizeof(date), "%Y-%m-%dT%H:%M:%S", &tmv);
	strbuf_appendf(&sb, "\nDeletionDate=%s\n", date);
	return sb.data ? sb.data : xstrdup("");
}

static bool trash_one(const char *path) {
	if (!path || !*path)
		return false;
	char *root = trash_root();
	char *files = path_join(root, "files");
	char *info = path_join(root, "info");
	if (!mkdir_p(files, 0700) || !mkdir_p(info, 0700)) {
		free(root);
		free(files);
		free(info);
		return false;
	}
	char *name = base_name(path);
	char *trash_name = NULL;
	char *dest = NULL;
	char *info_path = NULL;
	for (int i = 1; i < 10000; i++) {
		char *cand_name = (i == 1) ? xstrdup(name) : xasprintf("%s.%d", name, i);
		char *cand_dest = path_join(files, cand_name);
		char *cand_info_name = xasprintf("%s.trashinfo", cand_name);
		char *cand_info = path_join(info, cand_info_name);
		free(cand_info_name);
		if (!exists_path(cand_dest) && !exists_path(cand_info)) {
			trash_name = cand_name;
			dest = cand_dest;
			info_path = cand_info;
			break;
		}
		free(cand_name);
		free(cand_dest);
		free(cand_info);
	}
	if (!trash_name || !dest || !info_path) {
		free(root);
		free(files);
		free(info);
		free(name);
		return false;
	}
	(void)trash_name;
	char *data = make_trash_info(path);
	int fd = open(info_path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	bool ok = false;
	if (fd >= 0) {
		size_t len = strlen(data), off = 0;
		bool wr_ok = true;
		while (off < len) {
			ssize_t n = write(fd, data + off, len - off);
			if (n < 0) {
				if (errno == EINTR)
					continue;
				wr_ok = false;
				break;
			}
			off += (size_t)n;
		}
		if (close(fd) != 0)
			wr_ok = false;
		if (wr_ok) {
			if (rename(path, dest) == 0) {
				ok = true;
			} else if (errno == EXDEV) {
				if (copy_path(path, dest, 0) && remove_tree(path, 0))
					ok = true;
			}
		}
		if (!ok)
			unlink(info_path);
	}
	free(data);
	free(root);
	free(files);
	free(info);
	free(name);
	free(dest);
	free(info_path);
	return ok;
}

static void trash_or_delete(struct desktop_state *st, bool permanent) {
	int ok = 0, total = st->nconfirm;
	for (int i = 0; i < st->nconfirm; i++) {
		const char *p = st->confirm_paths[i];
		if (!p)
			continue;
		if (permanent) {
			if (remove_tree(p, 0))
				ok++;
		} else {
			if (trash_one(p))
				ok++;
		}
	}
	for (int i = 0; i < st->nconfirm; i++)
		free(st->confirm_paths[i]);
	free(st->confirm_paths);
	st->confirm_paths = NULL;
	st->nconfirm = 0;
	st->confirm_open = false;
	if (!permanent && ok > 0)
		clipboard_clear(st);
	if (ok == total && total > 0)
		set_msg(st, permanent ? "Deleted %d item%s" : "Moved %d item%s to Trash",
			ok, ok == 1 ? "" : "s");
	else if (ok > 0)
		set_msg(st, "%s %d of %d items", permanent ? "Deleted" : "Moved to Trash", ok, total);
	else
		set_msg(st, permanent ? "Could not delete item" : "Could not move to Trash");
	reload_icons(st, true);
}

/* ------------------------------------------------------------------ confirm dialog */

static void confirm_close(struct desktop_state *st) {
	for (int i = 0; i < st->nconfirm; i++)
		free(st->confirm_paths[i]);
	free(st->confirm_paths);
	st->confirm_paths = NULL;
	st->nconfirm = 0;
	st->confirm_open = false;
	st->confirm_hover = 0;
}

static void confirm_open_for(struct desktop_state *st, int action) {
	char **names = NULL;
	int n = 0;
	names = collect_selected(st, &n);
	if (n <= 0) {
		free(names);
		return;
	}
	confirm_close(st);
	st->confirm_action = action;
	st->confirm_paths = xcalloc((size_t)n, sizeof(char *));
	for (int i = 0; i < n; i++) {
		st->confirm_paths[i] = path_join(st->desktop_dir, names[i]);
		free(names[i]);
	}
	free(names);
	st->nconfirm = n;
	st->confirm_open = true;
	st->confirm_hover = 0;
	st->menu.open = false;
}

static void confirm_geom(const struct desktop_state *st, double *bx, double *by,
		double *bw, double *bh, double *cancel_x, double *ok_x,
		double *btn_y, double *btn_w, double *btn_h) {
	double sc = ui_scale_of(st);
	double w = 380.0 * sc, h = 160.0 * sc;
	int win_w = st->win_w > 0 ? st->win_w : 1024;
	int win_h = st->win_h > 0 ? st->win_h : 600;
	double x = (win_w - w) / 2.0;
	double y = (win_h - h) / 2.0;
	if (x < 8)
		x = 8;
	if (y < 8)
		y = 8;
	double btw = 118.0 * sc, bth = 32.0 * sc;
	double byy = y + h - bth - 16.0 * sc;
	double okx = x + w - btw - 16.0 * sc;
	double cx = okx - btw - 10.0 * sc;
	if (bx) *bx = x;
	if (by) *by = y;
	if (bw) *bw = w;
	if (bh) *bh = h;
	if (cancel_x) *cancel_x = cx;
	if (ok_x) *ok_x = okx;
	if (btn_y) *btn_y = byy;
	if (btn_w) *btn_w = btw;
	if (btn_h) *btn_h = bth;
}

/* ------------------------------------------------------------------ context menu */

static void menu_add(struct dmenu *m, const char *label, int action, bool enabled, bool danger) {
	if (m->nitems >= MAX_MENU_ITEMS)
		return;
	struct dmenu_item *it = &m->items[m->nitems++];
	it->label = label;
	it->action = action;
	it->sep = false;
	it->enabled = enabled;
	it->danger = danger;
}

static void menu_add_sep(struct dmenu *m) {
	if (m->nitems >= MAX_MENU_ITEMS)
		return;
	struct dmenu_item *it = &m->items[m->nitems++];
	it->label = NULL;
	it->action = A_NONE;
	it->sep = true;
	it->enabled = false;
	it->danger = false;
}

static void menu_place(struct desktop_state *st) {
	double sc = ui_scale_of(st);
	double rowh = 30.0 * sc;
	int rows = 0;
	for (int i = 0; i < st->menu.nitems; i++)
		rows += st->menu.items[i].sep ? 1 : 1;
	double mw = 210.0 * sc;
	double mh = (double)rows * rowh + 10.0 * sc;
	int win_w = st->win_w > 0 ? st->win_w : 1024;
	int win_h = st->win_h > 0 ? st->win_h : 600;
	double x = st->menu.x, y = st->menu.y;
	if (x + mw > win_w - 4)
		x = win_w - mw - 4;
	if (y + mh > win_h - 4)
		y = win_h - mh - 4;
	if (x < 4)
		x = 4;
	if (y < 4)
		y = 4;
	st->menu.x = x;
	st->menu.y = y;
}

static void menu_open_desktop(struct desktop_state *st, double x, double y) {
	struct dmenu *m = &st->menu;
	m->open = true;
	m->nitems = 0;
	m->hover = -1;
	m->x = x;
	m->y = y;
	menu_add(m, "New Folder", A_NEW_FOLDER, true, false);
	menu_add(m, "New File", A_NEW_FILE, true, false);
	menu_add(m, "Paste", A_PASTE, st->nclip > 0, false);
	menu_add_sep(m);
	menu_add(m, "Select All", A_SELECT_ALL, st->nicons > 0, false);
	menu_add(m, "Sort Icons", A_SORT, st->nicons > 0, false);
	menu_add_sep(m);
	menu_add(m, "Open Terminal", A_OPEN_TERMINAL, true, false);
	menu_add(m, "Settings", A_SETTINGS, true, false);
	menu_place(st);
}

static void menu_open_icon(struct desktop_state *st, double x, double y) {
	struct dmenu *m = &st->menu;
	m->open = true;
	m->nitems = 0;
	m->hover = -1;
	m->x = x;
	m->y = y;
	bool multi = selected_count(st) > 1;
	menu_add(m, "Open", A_OPEN, true, false);
	menu_add(m, multi ? "Rename…" : "Rename", A_RENAME, !multi, false);
	menu_add(m, "Copy", A_COPY, true, false);
	menu_add(m, multi ? "Cut" : "Cut", A_CUT, true, false);
	menu_add_sep(m);
	menu_add(m, multi ? "Move to Trash" : "Move to Trash", A_TRASH, true, false);
	menu_add(m, "Delete Permanently…", A_DELETE, true, true);
	menu_place(st);
}

static void menu_row_rect(const struct desktop_state *st, int idx, double *rx,
		double *ry, double *rw, double *rh) {
	double sc = ui_scale_of(st);
	double rowh = 30.0 * sc;
	double pad = 4.0 * sc;
	double mw = 210.0 * sc;
	*rx = st->menu.x + pad;
	*ry = st->menu.y + pad + (double)idx * rowh;
	*rw = mw - 2 * pad;
	*rh = rowh - 2.0 * sc;
}

static int menu_at(struct desktop_state *st, double px, double py) {
	if (!st->menu.open)
		return -1;
	for (int i = 0; i < st->menu.nitems; i++) {
		double rx, ry, rw, rh;
		menu_row_rect(st, i, &rx, &ry, &rw, &rh);
		if (px >= rx && px < rx + rw && py >= ry && py < ry + rh)
			return i;
	}
	return -1;
}

static void begin_rename(struct desktop_state *st, int idx) {
	if (idx < 0 || idx >= st->nicons || st->icons[idx].is_dir == false) {
		/* Renaming folders and files is allowed alike. */
	}
	if (idx < 0 || idx >= st->nicons)
		return;
	st->editing_idx = idx;
	snprintf(st->edit_buf, sizeof(st->edit_buf), "%s", st->icons[idx].name);
	snprintf(st->edit_orig, sizeof(st->edit_orig), "%s", st->icons[idx].name);
	st->edit_replace = true;
	st->menu.open = false;
}

static void commit_rename(struct desktop_state *st, bool keep_on_error) {
	if (st->editing_idx < 0 || st->editing_idx >= st->nicons) {
		st->editing_idx = -1;
		return;
	}
	int idx = st->editing_idx;
	if (st->edit_replace) {
		/* Selected-all, nothing typed: no change. */
		st->editing_idx = -1;
		return;
	}
	char *trimmed = trim_inplace(st->edit_buf);
	if (!trimmed || !*trimmed) {
		if (keep_on_error) {
			set_msg(st, "Name cannot be empty");
			return;
		}
		st->editing_idx = -1;
		return;
	}
	if (strcmp(trimmed, ".") == 0 || strcmp(trimmed, "..") == 0 ||
			strchr(trimmed, '/') || strlen(trimmed) > 255) {
		set_msg(st, "Invalid name");
		if (keep_on_error)
			return;
		st->editing_idx = -1;
		return;
	}
	if (strcmp(trimmed, st->icons[idx].name) == 0) {
		st->editing_idx = -1;
		return;
	}
	char *old_path = path_join(st->desktop_dir, st->icons[idx].name);
	char *new_path = path_join(st->desktop_dir, trimmed);
	if (exists_path(new_path)) {
		set_msg(st, "A file named \"%s\" already exists", trimmed);
		free(old_path);
		free(new_path);
		if (keep_on_error)
			return;
		st->editing_idx = -1;
		return;
	}
	if (rename(old_path, new_path) != 0) {
		set_msg(st, "Rename failed: %s", strerror(errno));
		free(old_path);
		free(new_path);
		if (keep_on_error)
			return;
		st->editing_idx = -1;
		return;
	}
	char *newname = xstrdup(trimmed);
	free(old_path);
	/* Update the in-memory entry now so the reload keeps this icon in its
	 * original grid cell under the new name. */
	free(st->icons[idx].name);
	free(st->icons[idx].path);
	st->icons[idx].name = xstrdup(trimmed);
	st->icons[idx].path = new_path;
	new_path = NULL;
	st->editing_idx = -1;
	char **names = xcalloc(1, sizeof(char *));
	names[0] = newname;
	set_selected_after(st, names, 1);
	reload_icons(st, true);
}

static void cancel_rename(struct desktop_state *st) {
	st->editing_idx = -1;
	st->edit_replace = false;
}

static void perform_action(struct desktop_state *st, int action) {
	st->menu.open = false;
	switch (action) {
	case A_OPEN: {
		bool any = false;
		for (int i = 0; i < st->nicons; i++) {
			if (!st->icons[i].selected)
				continue;
			any = true;
			const char *path = st->icons[i].path;
			if (!path || strchr(path, '\n')) {
				set_msg(st, "Cannot open this path");
				continue;
			}
			char *line = xasprintf("open-path %s", path);
			if (!ipc_cmd(line))
				set_msg(st, "Could not reach the compositor");
			free(line);
		}
		if (!any && st->anchor >= 0 && st->anchor < st->nicons) {
			const char *path = st->icons[st->anchor].path;
			if (!path || strchr(path, '\n')) {
				set_msg(st, "Cannot open this path");
				return;
			}
			char *line = xasprintf("open-path %s", path);
			if (!ipc_cmd(line))
				set_msg(st, "Could not reach the compositor");
			free(line);
		}
		break;
	}
	case A_RENAME: {
		int idx = -1;
		for (int i = 0; i < st->nicons; i++)
			if (st->icons[i].selected) {
				idx = i;
				break;
			}
		if (idx < 0)
			idx = st->anchor;
		begin_rename(st, idx);
		break;
	}
	case A_COPY:
		clipboard_set(st, false);
		break;
	case A_CUT:
		clipboard_set(st, true);
		break;
	case A_PASTE: {
		if (st->nclip <= 0)
			return;
		int want_cap = st->nclip + 4, want_n = 0;
		char **want = xcalloc((size_t)want_cap, sizeof(char *));
		bool cut_all_ok = st->clip_cut;
		int moved_or_copied = 0;
		for (int i = 0; i < st->nclip; i++) {
			const char *src = st->clip[i];
			if (!src || !exists_path(src)) {
				if (st->clip_cut)
					cut_all_ok = false;
				continue;
			}
			char *name = base_name(src);
			char *parent = path_dirname(src);
			bool same_dir = parent && st->desktop_dir &&
				strcmp(parent, st->desktop_dir) == 0;
			free(parent);
			if (st->clip_cut && same_dir) {
				/* Cutting and pasting inside the same folder is a no-op; keep the item. */
				if (want_n < want_cap)
					want[want_n++] = name;
				else
					free(name);
				moved_or_copied++;
				continue;
			}
			char *dest = unique_dest(st->desktop_dir, name, !st->clip_cut);
			bool ok = false;
			if (dest) {
				if (st->clip_cut) {
					if (rename(src, dest) == 0)
						ok = true;
					else if (errno == EXDEV && copy_path(src, dest, 0) &&
							remove_tree(src, 0))
						ok = true;
				} else {
					ok = copy_path(src, dest, 0);
				}
			}
			if (ok && dest) {
				char *dname = base_name(dest);
				if (want_n < want_cap)
					want[want_n++] = dname;
				else
					free(dname);
				moved_or_copied++;
			} else {
				if (dest)
					set_msg(st, "Could not paste \"%s\"", name);
				if (st->clip_cut)
					cut_all_ok = false;
				free(dest);
			}
			free(name);
		}
		if (st->clip_cut && (cut_all_ok || moved_or_copied > 0)) {
			/* Clear the clipboard once the cut items have been pasted successfully
			 * (or were a no-op in the same folder). */
			if (cut_all_ok)
				clipboard_clear(st);
		}
		char **wtrim = want_n > 0 ? xcalloc((size_t)want_n, sizeof(char *)) : NULL;
		for (int i = 0; i < want_n; i++)
			wtrim[i] = want[i];
		free(want);
		if (want_n > 0)
			set_selected_after(st, wtrim, want_n);
		reload_icons(st, true);
		break;
	}
	case A_TRASH:
		confirm_open_for(st, A_TRASH);
		break;
	case A_DELETE:
		confirm_open_for(st, A_DELETE);
		break;
	case A_NEW_FOLDER: {
		char *dest = unique_dest(st->desktop_dir, "New Folder", false);
		if (!dest) {
			set_msg(st, "Could not create folder");
			return;
		}
		if (mkdir(dest, 0755) != 0) {
			set_msg(st, "Could not create folder: %s", strerror(errno));
			free(dest);
			return;
		}
		char *name = base_name(dest);
		free(dest);
		char **names = xcalloc(1, sizeof(char *));
		names[0] = name;
		set_selected_after(st, names, 1);
		reload_icons(st, true);
		set_msg(st, "Created folder");
		break;
	}
	case A_NEW_FILE: {
		char *dest = unique_dest(st->desktop_dir, "New File", false);
		if (!dest) {
			set_msg(st, "Could not create file");
			return;
		}
		int fd = open(dest, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
		if (fd < 0) {
			set_msg(st, "Could not create file: %s", strerror(errno));
			free(dest);
			return;
		}
		close(fd);
		char *name = base_name(dest);
		free(dest);
		char **names = xcalloc(1, sizeof(char *));
		names[0] = name;
		set_selected_after(st, names, 1);
		reload_icons(st, true);
		set_msg(st, "Created file");
		break;
	}
	case A_SELECT_ALL:
		for (int i = 0; i < st->nicons; i++)
			st->icons[i].selected = true;
		st->anchor = st->nicons > 0 ? 0 : -1;
		break;
	case A_SORT:
		if (st->state_file)
			unlink(st->state_file);
		saved_pos_free(st);
		resolve_layout(st);
		save_layout(st);
		set_msg(st, "Icons sorted");
		break;
	case A_OPEN_TERMINAL:
		if (!ipc_cmd("terminal"))
			set_msg(st, "Could not open terminal");
		break;
	case A_SETTINGS:
		ipc_cmd("spawn polaris-settings");
		break;
	default:
		break;
	}
}

/* ------------------------------------------------------------------ drawing */

static void set_source_hex(cairo_t *cr, uint32_t color, double alpha_mul) {
	double r, g, b, a;
	ptheme_rgba(color, &r, &g, &b, &a);
	cairo_set_source_rgba(cr, r, g, b, a * alpha_mul);
}

static void draw_folder_glyph(cairo_t *cr, double x, double y, double s, uint32_t color) {
	set_source_hex(cr, color, 1.0);
	/* Back tab. */
	pui_rrect(cr, x + 0.12 * s, y + 0.20 * s, 0.36 * s, 0.20 * s, 0.05 * s);
	cairo_fill(cr);
	/* Front body. */
	pui_rrect(cr, x + 0.06 * s, y + 0.30 * s, 0.88 * s, 0.52 * s, 0.09 * s);
	cairo_fill(cr);
	/* Subtle inner highlight. */
	set_source_hex(cr, 0xffffffff, 0.10);
	pui_rrect(cr, x + 0.14 * s, y + 0.38 * s, 0.72 * s, 0.14 * s, 0.05 * s);
	cairo_fill(cr);
}

static void draw_file_glyph(cairo_t *cr, double x, double y, double s, uint32_t color) {
	set_source_hex(cr, color, 1.0);
	double lw = 2.0 * (s / 44.0);
	if (lw < 1)
		lw = 1;
	cairo_set_line_width(cr, lw);
	/* Sheet outline with folded top-right corner. */
	double x0 = x + 0.24 * s, y0 = y + 0.14 * s;
	double w = 0.52 * s, h = 0.72 * s;
	double fold = 0.18 * s;
	cairo_move_to(cr, x0, y0);
	cairo_line_to(cr, x0 + w - fold, y0);
	cairo_line_to(cr, x0 + w, y0 + fold);
	cairo_line_to(cr, x0 + w, y0 + h);
	cairo_line_to(cr, x0, y0 + h);
	cairo_close_path(cr);
	cairo_stroke(cr);
	cairo_move_to(cr, x0 + w - fold, y0);
	cairo_line_to(cr, x0 + w - fold, y0 + fold);
	cairo_line_to(cr, x0 + w, y0 + fold);
	cairo_stroke(cr);
	/* Text lines. */
	for (int i = 0; i < 3; i++) {
		double ly = y0 + 0.32 * s + (double)i * 0.13 * s;
		cairo_move_to(cr, x0 + 0.10 * s, ly);
		cairo_line_to(cr, x0 + w - 0.10 * s, ly);
	}
	cairo_stroke(cr);
}

static void draw_app_glyph(cairo_t *cr, double x, double y, double s, uint32_t accent) {
	set_source_hex(cr, accent, 1.0);
	pui_rrect(cr, x + 0.14 * s, y + 0.14 * s, 0.72 * s, 0.72 * s, 0.16 * s);
	cairo_fill(cr);
	set_source_hex(cr, 0xffffffff, 0.92);
	/* Play triangle. */
	double cx = x + 0.5 * s, cy = y + 0.5 * s;
	cairo_move_to(cr, cx - 0.10 * s, cy - 0.17 * s);
	cairo_line_to(cr, cx + 0.17 * s, cy);
	cairo_line_to(cr, cx - 0.10 * s, cy + 0.17 * s);
	cairo_close_path(cr);
	cairo_fill(cr);
}

/* Bundled Fluent UI icon for a desktop entry, centred in the tile; returns
 * false when the bundled set is unavailable so the vector fallback draws. */
static bool draw_desktop_fluent(struct desktop_state *st, cairo_t *cr,
		const char *name, double cx, double cy, double s, uint32_t color) {
	if (!st->icon_cache || !name || s <= 0.0)
		return false;
	double sc = ui_scale_of(st);
	int px = (int)ceil(s * sc);
	if (px < 8)
		px = 8;
	cairo_surface_t *ic = pui_icon_cache_get_builtin(st->icon_cache, name, px, color);
	if (!ic)
		return false;
	int iw = cairo_image_surface_get_width(ic);
	int ih = cairo_image_surface_get_height(ic);
	if (iw <= 0 || ih <= 0)
		return false;
	double k = s / (double)(iw > ih ? iw : ih);
	double dw = iw * k, dh = ih * k;
	cairo_save(cr);
	cairo_translate(cr, cx - dw / 2.0, cy - dh / 2.0);
	cairo_scale(cr, k, k);
	cairo_set_source_surface(cr, ic, 0, 0);
	cairo_paint(cr);
	cairo_restore(cr);
	return true;
}

static void draw_desktop_icons(struct desktop_state *st, cairo_t *cr) {
	if (!st->config.desktop_icons)
		return;
	double sc = ui_scale_of(st);
	const char *font = font_of(st);
	double cw = 96.0 * sc, ch = 104.0 * sc;
	grid_metrics(st, NULL, NULL, &cw, &ch);
	double tile = icon_tile_px(st);
	for (int i = 0; i < st->nicons; i++) {
		struct dicon *ic = &st->icons[i];
		double x, y;
		icon_origin(st, i, &x, &y);
		if (st->drag_mode == 2 && st->drag_active && ic->selected) {
			x += st->drag_dx;
			y += st->drag_dy;
		}
		bool selected = ic->selected;
		bool hovered = (st->hover == i) && !st->menu.open;
		if (selected || hovered) {
			set_source_hex(cr, selected ? st->theme.selection : st->theme.bg_alt,
				selected ? 0.92 : 0.45);
			pui_rrect(cr, x + 4.0 * sc, y + 4.0 * sc, cw - 8.0 * sc, ch - 8.0 * sc,
				10.0 * sc);
			cairo_fill(cr);
			if (selected) {
				set_source_hex(cr, st->theme.accent, 0.55);
				cairo_set_line_width(cr, 1.2 * sc);
				pui_rrect(cr, x + 4.5 * sc, y + 4.5 * sc, cw - 9.0 * sc,
					ch - 9.0 * sc, 9.5 * sc);
				cairo_stroke(cr);
			}
		}
		double tx = x + (cw - tile) / 2.0;
		double ty = y + 10.0 * sc;
		/* Tile background plate for legibility over any wallpaper. */
		set_source_hex(cr, st->theme.bg, 0.55);
		pui_rrect(cr, tx - 3.0 * sc, ty - 3.0 * sc, tile + 6.0 * sc, tile + 6.0 * sc,
			11.0 * sc);
		cairo_fill(cr);
		double gs = tile * 0.72;
		double gx = tx + tile / 2.0, gy = ty + tile / 2.0;
		if (ic->is_dir) {
			if (!draw_desktop_fluent(st, cr, "folder", gx, gy, gs, st->theme.accent))
				draw_folder_glyph(cr, tx, ty, tile, st->theme.accent);
		} else if (ic->is_desktop || ic->is_exec) {
			if (!draw_desktop_fluent(st, cr, "apps", gx, gy, gs, st->theme.accent))
				draw_app_glyph(cr, tx, ty, tile, st->theme.accent);
		} else {
			if (!draw_desktop_fluent(st, cr, "document", gx, gy, gs, st->theme.fg_dim))
				draw_file_glyph(cr, tx, ty, tile, st->theme.fg_dim);
		}
		double label_y = ty + tile + 4.0 * sc;
		double label_h = ch - (label_y - y) - 4.0 * sc;
		if (label_h < 12)
			label_h = 12;
		uint32_t col = selected ? st->theme.fg : st->theme.fg_dim;
		char disp[256];
		pui_ellipsize(cr, font, sc, ic->name, cw - 12.0 * sc, disp, sizeof(disp));
		pui_draw_text(cr, font, sc, disp, x + 6.0 * sc, label_y, cw - 12.0 * sc,
			label_h, col, 1, false);
		if (st->editing_idx == i) {
			double box_w = cw - 10.0 * sc;
			double bx = x + 5.0 * sc;
			double by = label_y - 2.0 * sc;
			double bh = label_h + 4.0 * sc;
			set_source_hex(cr, st->theme.bg, 0.97);
			pui_rrect(cr, bx, by, box_w, bh, 5.0 * sc);
			cairo_fill_preserve(cr);
			set_source_hex(cr, st->theme.accent, 1.0);
			cairo_set_line_width(cr, 1.5 * sc);
			cairo_stroke(cr);
			pui_draw_text(cr, font, sc, st->edit_buf, bx + 4.0 * sc, by, box_w - 8.0 * sc,
				bh, st->theme.fg, 1, true);
			/* Caret. */
			double tw = pui_text_width(cr, font, sc, st->edit_buf);
			double cx = bx + box_w / 2.0 + tw / 2.0 + 2.0 * sc;
			if (cx > bx + box_w - 4.0 * sc)
				cx = bx + box_w - 4.0 * sc;
			set_source_hex(cr, st->theme.accent, 1.0);
			cairo_rectangle(cr, cx, by + 3.0 * sc, 1.5 * sc, bh - 6.0 * sc);
			cairo_fill(cr);
		}
	}
}

static void draw_rubberband(struct desktop_state *st, cairo_t *cr) {
	if (st->drag_mode != 3 || !st->drag_active)
		return;
	double x0 = st->rubber_x0, y0 = st->rubber_y0;
	double x1 = st->rubber_x1, y1 = st->rubber_y1;
	double x = x0 < x1 ? x0 : x1;
	double y = y0 < y1 ? y0 : y1;
	double w = fabs(x1 - x0), h = fabs(y1 - y0);
	set_source_hex(cr, st->theme.accent, 0.16);
	cairo_rectangle(cr, x, y, w, h);
	cairo_fill(cr);
	set_source_hex(cr, st->theme.accent, 0.85);
	cairo_set_line_width(cr, 1.2);
	cairo_rectangle(cr, x, y, w, h);
	cairo_stroke(cr);
}

static void draw_menu(struct desktop_state *st, cairo_t *cr) {
	if (!st->menu.open)
		return;
	double sc = ui_scale_of(st);
	const char *font = font_of(st);
	double rowh = 30.0 * sc;
	double pad = 4.0 * sc;
	double mw = 210.0 * sc;
	double mh = (double)st->menu.nitems * rowh + 2 * pad;
	set_source_hex(cr, st->theme.bg_alt, 0.98);
	pui_rrect(cr, st->menu.x, st->menu.y, mw, mh, 8.0 * sc);
	cairo_fill_preserve(cr);
	set_source_hex(cr, st->theme.border, 1.0);
	cairo_set_line_width(cr, 1.0 * sc);
	cairo_stroke(cr);
	for (int i = 0; i < st->menu.nitems; i++) {
		struct dmenu_item *it = &st->menu.items[i];
		double rx, ry, rw, rh;
		menu_row_rect(st, i, &rx, &ry, &rw, &rh);
		if (it->sep) {
			set_source_hex(cr, st->theme.border, 1.0);
			cairo_rectangle(cr, rx + 6.0 * sc, ry + rh / 2.0, rw - 12.0 * sc, 1.0 * sc);
			cairo_fill(cr);
			continue;
		}
		if (st->menu.hover == i && it->enabled) {
			set_source_hex(cr, it->danger ? st->theme.urgent : st->theme.selection, 0.95);
			pui_rrect(cr, rx, ry, rw, rh, 5.0 * sc);
			cairo_fill(cr);
		}
		uint32_t col = !it->enabled ? st->theme.fg_dim : (it->danger ? st->theme.urgent : st->theme.fg);
		if (!it->enabled)
			set_source_hex(cr, col, 0.55);
		pui_draw_text(cr, font, sc, it->label, rx + 10.0 * sc, ry, rw - 20.0 * sc, rh,
			col, 0, true);
	}
}

/* Word-wrapped text for dialog bodies (up to max_lines ellipsized if needed). */
static void draw_wrapped_text(cairo_t *cr, const char *font, double sc, const char *text,
		double x, double y, double w, double h, uint32_t color, int max_lines) {
	if (!cr || !text)
		return;
	PangoLayout *layout = pango_cairo_create_layout(cr);
	char family[96] = "Sans";
	double size = 10;
	pconfig_parse_font(font && *font ? font : "Sans 10", family, sizeof(family), &size);
	PangoFontDescription *desc = pango_font_description_from_string(family);
	if (desc) {
		double sz = size * (sc > 0 ? sc : 1.0);
		if (sz < 4)
			sz = 4;
		pango_font_description_set_size(desc, (int)lround(sz * PANGO_SCALE));
		pango_layout_set_font_description(layout, desc);
		pango_font_description_free(desc);
	}
	const char *safe = text;
	char *fixed = NULL;
	if (!g_utf8_validate(safe, -1, NULL)) {
		fixed = g_utf8_make_valid(safe, -1);
		safe = fixed ? fixed : "";
	}
	pango_layout_set_text(layout, safe, -1);
	g_free(fixed);
	pango_layout_set_width(layout, (int)(w * PANGO_SCALE));
	pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
	if (max_lines > 0) {
		pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
		pango_layout_set_height(layout, -max_lines);
	}
	int tw = 0, th = 0;
	pango_layout_get_pixel_size(layout, &tw, &th);
	(void)tw;
	set_source_hex(cr, color, 1.0);
	cairo_move_to(cr, x, y + (h - (double)th) / 2.0);
	pango_cairo_show_layout(cr, layout);
	g_object_unref(layout);
}

static void draw_confirm(struct desktop_state *st, cairo_t *cr) {
	if (!st->confirm_open)
		return;
	double sc = ui_scale_of(st);
	const char *font = font_of(st);
	double bx, by, bw, bh, cx, ox, byy, btw, bth;
	confirm_geom(st, &bx, &by, &bw, &bh, &cx, &ox, &byy, &btw, &bth);
	/* Dim backdrop. */
	set_source_hex(cr, 0x000000ff, 0.42);
	cairo_rectangle(cr, 0, 0, st->win_w > 0 ? st->win_w : 1024, st->win_h > 0 ? st->win_h : 600);
	cairo_fill(cr);
	set_source_hex(cr, st->theme.bg_alt, 0.99);
	pui_rrect(cr, bx, by, bw, bh, 12.0 * sc);
	cairo_fill_preserve(cr);
	set_source_hex(cr, st->theme.border, 1.0);
	cairo_set_line_width(cr, 1.0 * sc);
	cairo_stroke(cr);
	bool perm = st->confirm_action == A_DELETE;
	pui_draw_text(cr, font, sc * 1.15, perm ? "Delete Permanently?" : "Move to Trash?",
		bx + 18.0 * sc, by + 14.0 * sc, bw - 36.0 * sc, 28.0 * sc,
		perm ? st->theme.urgent : st->theme.fg, 0, true);
	char body[320];
	if (st->nconfirm == 1) {
		char *nm = base_name(st->confirm_paths[0] ? st->confirm_paths[0] : "");
		if (perm)
			snprintf(body, sizeof(body), "\"%s\" will be permanently deleted. This cannot be undone.", nm);
		else
			snprintf(body, sizeof(body), "Move \"%s\" to the Trash?", nm);
		free(nm);
	} else {
		if (perm)
			snprintf(body, sizeof(body), "%d items will be permanently deleted. This cannot be undone.",
				st->nconfirm);
		else
			snprintf(body, sizeof(body), "Move %d items to the Trash?", st->nconfirm);
	}
	draw_wrapped_text(cr, font, sc, body, bx + 18.0 * sc, by + 48.0 * sc,
		bw - 36.0 * sc, 52.0 * sc, st->theme.fg_dim, 2);
	/* Cancel button. */
	set_source_hex(cr, st->confirm_hover == 0 ? st->theme.selection : st->theme.bg,
		st->confirm_hover == 0 ? 1.0 : 0.9);
	pui_rrect(cr, cx, byy, btw, bth, 6.0 * sc);
	cairo_fill_preserve(cr);
	set_source_hex(cr, st->theme.border, 1.0);
	cairo_set_line_width(cr, 1.0 * sc);
	cairo_stroke(cr);
	pui_draw_text(cr, font, sc, "Cancel", cx, byy, btw, bth, st->theme.fg, 1, false);
	/* Confirm button. */
	set_source_hex(cr, perm ? st->theme.urgent : st->theme.accent,
		st->confirm_hover == 1 ? 1.0 : 0.85);
	pui_rrect(cr, ox, byy, btw, bth, 6.0 * sc);
	cairo_fill(cr);
	pui_draw_text(cr, font, sc, perm ? "Delete" : "Move to Trash", ox, byy, btw, bth,
		st->theme.bg, 1, false);
}

static void draw_toast(struct desktop_state *st, cairo_t *cr) {
	if (!st->msg[0] || now_ms() >= st->msg_until)
		return;
	double sc = ui_scale_of(st);
	const char *font = font_of(st);
	double w = 420.0 * sc, h = 34.0 * sc;
	int win_w = st->win_w > 0 ? st->win_w : 1024;
	int win_h = st->win_h > 0 ? st->win_h : 600;
	double x = (win_w - w) / 2.0;
	double y = win_h - h - 18.0 * sc;
	set_source_hex(cr, st->theme.bg_alt, 0.96);
	pui_rrect(cr, x, y, w, h, 8.0 * sc);
	cairo_fill_preserve(cr);
	set_source_hex(cr, st->theme.border, 1.0);
	cairo_set_line_width(cr, 1.0 * sc);
	cairo_stroke(cr);
	pui_draw_text(cr, font, sc, st->msg, x + 12.0 * sc, y, w - 24.0 * sc, h,
		st->theme.fg, 1, true);
}

static void draw_desktop(struct pui_app *app, cairo_t *cr, int width, int height,
		void *user) {
	(void)app;
	struct desktop_state *st = user;
	st->win_w = width;
	st->win_h = height;
	draw_desktop_icons(st, cr);
	draw_rubberband(st, cr);
	draw_menu(st, cr);
	draw_confirm(st, cr);
	draw_toast(st, cr);
}

/* ------------------------------------------------------------------ pointer */

static void select_range(struct desktop_state *st, int from, int to) {
	if (from > to) {
		int t = from;
		from = to;
		to = t;
	}
	for (int i = 0; i < st->nicons; i++)
		st->icons[i].selected = (i >= from && i <= to);
}

static bool rubber_intersect(const struct desktop_state *st, int idx,
		double rx0, double ry0, double rx1, double ry1) {
	double x, y;
	icon_origin(st, idx, &x, &y);
	double cw = 96, ch = 104;
	grid_metrics(st, NULL, NULL, &cw, &ch);
	/* Use the tile+label region so empty cell gaps do not select. */
	double ix0 = x + 6.0, iy0 = y + 6.0;
	double ix1 = x + cw - 6.0, iy1 = y + ch - 6.0;
	double ax = rx0 < rx1 ? rx0 : rx1;
	double ay = ry0 < ry1 ? ry0 : ry1;
	double bx = rx0 > rx1 ? rx0 : rx1;
	double by = ry0 > ry1 ? ry0 : ry1;
	return !(ix1 < ax || ix0 > bx || iy1 < ay || iy0 > by);
}

static void desktop_pointer_motion(struct pui_app *app, double x, double y, void *user) {
	(void)app;
	struct desktop_state *st = user;
	st->px = x;
	st->py = y;
	if (st->confirm_open) {
		double bx, by, bw, bh, cx, ox, byy, btw, bth;
		confirm_geom(st, &bx, &by, &bw, &bh, &cx, &ox, &byy, &btw, &bth);
		int h = 0;
		if (x >= ox && x < ox + btw && y >= byy && y < byy + bth)
			h = 1;
		if (h != st->confirm_hover) {
			st->confirm_hover = h;
			pui_app_request_redraw(st->app);
		}
		return;
	}
	if (st->menu.open) {
		int ni = menu_at(st, x, y);
		if (ni >= 0 && st->menu.items[ni].sep)
			ni = -1;
		if (ni >= 0 && !st->menu.items[ni].enabled)
			ni = -1;
		if (ni != st->menu.hover) {
			st->menu.hover = ni;
			pui_app_request_redraw(st->app);
		}
		return;
	}
	if (st->drag_mode == 1) {
		double sc = ui_scale_of(st);
		if (hypot(x - st->press_x, y - st->press_y) > 4.0 * sc) {
			st->drag_mode = 2;
			st->drag_active = true;
			st->drag_dx = x - st->press_x;
			st->drag_dy = y - st->press_y;
			pui_app_request_redraw(st->app);
		}
		return;
	}
	if (st->drag_mode == 2) {
		st->drag_active = true;
		st->drag_dx = x - st->press_x;
		st->drag_dy = y - st->press_y;
		pui_app_request_redraw(st->app);
		return;
	}
	if (st->drag_mode == 3) {
		st->rubber_x1 = x;
		st->rubber_y1 = y;
		double sc = ui_scale_of(st);
		if (fabs(x - st->press_x) > 3.0 * sc || fabs(y - st->press_y) > 3.0 * sc)
			st->drag_active = true;
		if (st->drag_active) {
			for (int i = 0; i < st->nicons; i++) {
				bool base = st->rubber_base_ok && st->rubber_base &&
					st->rubber_base[i] && st->rubber_base[i]->selected;
				st->icons[i].selected = base ||
					rubber_intersect(st, i, st->press_x, st->press_y, x, y);
			}
		}
		pui_app_request_redraw(st->app);
		return;
	}
	int h = icon_at(st, x, y);
	if (h != st->hover) {
		st->hover = h;
		pui_app_request_redraw(st->app);
	}
}

static void desktop_pointer_leave(struct pui_app *app, void *user) {
	struct desktop_state *st = user;
	if (st->drag_mode == 3) {
		st->drag_mode = 0;
		st->drag_active = false;
		if (st->rubber_base) {
			free(st->rubber_base);
			st->rubber_base = NULL;
			st->rubber_base_ok = false;
		}
		pui_app_request_redraw(app);
	}
}

static bool is_ctrl(uint32_t mods) {
	return (mods & (1u << 2)) != 0;
}

static bool is_shift(uint32_t mods) {
	return (mods & (1u << 0)) != 0;
}

static void finish_icon_drag(struct desktop_state *st) {
	if (st->config.desktop_auto_arrange) {
		/* Auto-arrange owns the grid: snap back to sorted cells. */
		st->drag_mode = 0;
		st->drag_active = false;
		st->drag_dx = st->drag_dy = 0;
		resolve_layout(st);
		return;
	}
	int cols = 1, rows = 1;
	double cw = 96, ch = 104;
	grid_metrics(st, &cols, &rows, &cw, &ch);
	size_t ncells = (size_t)cols * (size_t)rows;
	if (ncells < 1)
		ncells = 1;
	unsigned char *used = xcalloc(ncells, 1);
	/* Reserve cells of non-selected icons. */
	for (int i = 0; i < st->nicons; i++) {
		if (st->icons[i].selected)
			continue;
		int c = st->icons[i].col, r = st->icons[i].row;
		if (c >= 0 && c < cols && r >= 0 && r < rows)
			used[(size_t)r * (size_t)cols + (size_t)c] = 1;
	}
	/* Compute desired cell for each selected icon from its dragged visual origin. */
	for (int i = 0; i < st->nicons; i++) {
		struct dicon *ic = &st->icons[i];
		if (!ic->selected)
			continue;
		double x, y;
		icon_origin(st, i, &x, &y);
		x += st->drag_dx;
		y += st->drag_dy;
		int dc = (int)llround(x / cw);
		int dr = (int)llround(y / ch);
		if (dc < 0)
			dc = 0;
		if (dr < 0)
			dr = 0;
		if (dc >= cols)
			dc = cols - 1;
		if (dr >= rows)
			dr = rows - 1;
		size_t best_idx = 0;
		int best_c = dc, best_r = dr;
		double best_d = 1e30;
		for (int c = 0; c < cols; c++) {
			for (int r = 0; r < rows; r++) {
				size_t idx = (size_t)r * (size_t)cols + (size_t)c;
				if (used[idx])
					continue;
				double ddx = (double)(c - dc) * cw;
				double ddy = (double)(r - dr) * ch;
				double d = ddx * ddx + ddy * ddy;
				if (d < best_d) {
					best_d = d;
					best_idx = idx;
					best_c = c;
					best_r = r;
				}
			}
		}
		used[best_idx] = 1;
		ic->col = best_c;
		ic->row = best_r;
	}
	free(used);
	st->drag_mode = 0;
	st->drag_active = false;
	st->drag_dx = st->drag_dy = 0;
	sync_saved_from_icons(st);
	save_layout(st);
}

static void desktop_pointer_button(struct pui_app *app, double x, double y,
		uint32_t button, bool pressed, void *user) {
	struct desktop_state *st = user;
	st->px = x;
	st->py = y;
	if (!pressed) {
		if (st->drag_mode == 1) {
			/* Click without drag. */
			st->drag_mode = 0;
			int idx = st->press_icon;
			if (idx >= 0 && idx < st->nicons) {
				int64_t now = now_ms();
				if (button == BTN_LEFT && st->last_click_idx == idx &&
						now - st->last_click_ms <= 480) {
					st->last_click_idx = -1;
					st->last_click_ms = 0;
					clear_selection(st);
					st->icons[idx].selected = true;
					st->anchor = idx;
					perform_action(st, A_OPEN);
				} else {
					st->last_click_idx = idx;
					st->last_click_ms = now;
				}
			}
			pui_app_request_redraw(app);
		} else if (st->drag_mode == 2) {
			if (button == BTN_LEFT) {
				st->last_click_idx = -1;
				st->last_click_ms = 0;
				finish_icon_drag(st);
			}
			else {
				st->drag_mode = 0;
				st->drag_active = false;
				st->drag_dx = st->drag_dy = 0;
			}
			pui_app_request_redraw(app);
		} else if (st->drag_mode == 3) {
			st->drag_mode = 0;
			st->drag_active = false;
			if (st->rubber_base) {
				free(st->rubber_base);
				st->rubber_base = NULL;
				st->rubber_base_ok = false;
			}
			pui_app_request_redraw(app);
		}
		return;
	}
	/* Button press. */
	if (st->confirm_open) {
		if (button != BTN_LEFT)
			return;
		double bx, by, bw, bh, cx, ox, byy, btw, bth;
		confirm_geom(st, &bx, &by, &bw, &bh, &cx, &ox, &byy, &btw, &bth);
		if (x >= ox && x < ox + btw && y >= byy && y < byy + bth) {
			trash_or_delete(st, st->confirm_action == A_DELETE);
			pui_app_request_redraw(app);
		} else if (x >= cx && x < cx + btw && y >= byy && y < byy + bth) {
			confirm_close(st);
			pui_app_request_redraw(app);
		} else if (x < bx || x >= bx + bw || y < by || y >= by + bh) {
			confirm_close(st);
			pui_app_request_redraw(app);
		}
		return;
	}
	if (st->menu.open) {
		if (button == BTN_LEFT) {
			int idx = menu_at(st, x, y);
			if (idx >= 0 && !st->menu.items[idx].sep && st->menu.items[idx].enabled) {
				perform_action(st, st->menu.items[idx].action);
			} else {
				st->menu.open = false;
			}
			pui_app_request_redraw(app);
			return;
		}
		if (button == BTN_RIGHT) {
			st->menu.open = false;
			/* fall through to open a fresh menu on the new target */
		} else {
			return;
		}
	}
	if (st->editing_idx >= 0) {
		commit_rename(st, false);
		pui_app_request_redraw(app);
	}
	int idx = icon_at(st, x, y);
	if (button == BTN_RIGHT) {
		st->last_click_idx = -1;
		st->last_click_ms = 0;
		if (idx >= 0) {
			if (!st->icons[idx].selected) {
				clear_selection(st);
				st->icons[idx].selected = true;
				st->anchor = idx;
			}
			menu_open_icon(st, x, y);
		} else {
			clear_selection(st);
			st->anchor = -1;
			menu_open_desktop(st, x, y);
		}
		pui_app_request_redraw(app);
		return;
	}
	if (button != BTN_LEFT)
		return;
	if (!st->config.desktop_icons) {
		/* Icons hidden: no selection or rubberband on the bare desktop. */
		if (!is_ctrl(st->mods) && !is_shift(st->mods))
			clear_selection(st);
		st->anchor = -1;
		st->press_icon = -1;
		st->drag_mode = 0;
		st->drag_active = false;
		pui_app_request_redraw(app);
		return;
	}
	if (idx < 0) {
		st->last_click_idx = -1;
		st->last_click_ms = 0;
	}
	if (idx >= 0) {
		if (is_shift(st->mods) && st->anchor >= 0 && st->anchor < st->nicons) {
			select_range(st, st->anchor, idx);
		} else if (is_ctrl(st->mods)) {
			st->icons[idx].selected = !st->icons[idx].selected;
			st->anchor = idx;
		} else {
			if (!st->icons[idx].selected) {
				clear_selection(st);
				st->icons[idx].selected = true;
			}
			st->anchor = idx;
		}
		st->press_icon = idx;
		st->drag_mode = 1;
		st->press_x = x;
		st->press_y = y;
		st->drag_active = false;
		st->drag_dx = st->drag_dy = 0;
	} else {
		if (!is_ctrl(st->mods) && !is_shift(st->mods)) {
			clear_selection(st);
			st->anchor = -1;
		}
		st->press_icon = -1;
		st->drag_mode = 3;
		st->press_x = x;
		st->press_y = y;
		st->rubber_x0 = x;
		st->rubber_y0 = y;
		st->rubber_x1 = x;
		st->rubber_y1 = y;
		st->drag_active = false;
		free(st->rubber_base);
		st->rubber_base = NULL;
		st->rubber_base_ok = false;
		if (is_ctrl(st->mods) && st->nicons > 0) {
			st->rubber_base = xcalloc((size_t)st->nicons, sizeof(struct dicon *));
			for (int i = 0; i < st->nicons; i++)
				st->rubber_base[i] = st->icons[i].selected ? &st->icons[i] : NULL;
			st->rubber_base_ok = true;
		}
	}
	pui_app_request_redraw(app);
}

/* ------------------------------------------------------------------ keyboard */

static void edit_cursor_utf8_pop(char *buf) {
	size_t len = strlen(buf);
	if (len == 0)
		return;
	len--;
	while (len > 0 && ((unsigned char)buf[len] & 0xc0) == 0x80)
		len--;
	buf[len] = 0;
}

static void append_utf8(char *buf, size_t cap, const char *text) {
	if (!buf || !text || !*text || cap == 0)
		return;
	size_t len = strlen(buf);
	for (const unsigned char *p = (const unsigned char *)text; *p && len + 1 < cap; p++) {
		if (*p == '\t' || *p == '\n' || *p == '\r' || *p < 0x20)
			continue;
		buf[len++] = (char)*p;
	}
	buf[len] = 0;
}

static void menu_key_move(struct desktop_state *st, int dir) {
	if (!st->menu.open)
		return;
	int n = st->menu.nitems;
	if (n <= 0)
		return;
	int i = st->menu.hover;
	for (int k = 0; k < n; k++) {
		i = (i + dir + n) % n;
		struct dmenu_item *it = &st->menu.items[i];
		if (!it->sep && it->enabled) {
			st->menu.hover = i;
			pui_app_request_redraw(st->app);
			return;
		}
	}
}

static void desktop_key(struct pui_app *app, xkb_keysym_t sym, const char *text,
		uint32_t mods, bool pressed, void *user) {
	struct desktop_state *st = user;
	st->mods = mods;
	if (!pressed)
		return;
	if (st->confirm_open) {
		if (sym == XKB_KEY_Escape) {
			confirm_close(st);
			pui_app_request_redraw(app);
		} else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
			trash_or_delete(st, st->confirm_action == A_DELETE);
			pui_app_request_redraw(app);
		}
		return;
	}
	if (st->menu.open) {
		if (sym == XKB_KEY_Escape) {
			st->menu.open = false;
			pui_app_request_redraw(app);
			return;
		}
		if (sym == XKB_KEY_Down) {
			menu_key_move(st, 1);
			return;
		}
		if (sym == XKB_KEY_Up) {
			menu_key_move(st, -1);
			return;
		}
		if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
			int i = st->menu.hover;
			if (i >= 0 && i < st->menu.nitems && !st->menu.items[i].sep &&
					st->menu.items[i].enabled)
				perform_action(st, st->menu.items[i].action);
			else
				st->menu.open = false;
			pui_app_request_redraw(app);
			return;
		}
		/* Any other key closes the menu and continues as a normal shortcut. */
		st->menu.open = false;
	}
	if (st->editing_idx >= 0) {
		char *buf = st->edit_buf;
		if (sym == XKB_KEY_Escape) {
			cancel_rename(st);
			pui_app_request_redraw(app);
			return;
		}
		if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
			commit_rename(st, false);
			pui_app_request_redraw(app);
			return;
		}
		if (is_ctrl(mods)) {
			if (sym == XKB_KEY_a || sym == XKB_KEY_A) {
				st->edit_replace = true;
				pui_app_request_redraw(app);
			}
			return;
		}
		if (sym == XKB_KEY_BackSpace) {
			if (st->edit_replace) {
				buf[0] = 0;
				st->edit_replace = false;
			} else {
				edit_cursor_utf8_pop(buf);
			}
			pui_app_request_redraw(app);
			return;
		}
		if (text && *text && (unsigned char)text[0] >= 0x20) {
			if (st->edit_replace) {
				buf[0] = 0;
				st->edit_replace = false;
			}
			append_utf8(buf, sizeof(st->edit_buf), text);
			pui_app_request_redraw(app);
		}
		return;
	}
	/* Global shortcuts. */
	if (is_ctrl(mods)) {
		if (sym == XKB_KEY_a || sym == XKB_KEY_A) {
			for (int i = 0; i < st->nicons; i++)
				st->icons[i].selected = true;
			st->anchor = st->nicons > 0 ? 0 : -1;
			pui_app_request_redraw(app);
		} else if (sym == XKB_KEY_c || sym == XKB_KEY_C) {
			clipboard_set(st, false);
			pui_app_request_redraw(app);
		} else if (sym == XKB_KEY_x || sym == XKB_KEY_X) {
			clipboard_set(st, true);
			pui_app_request_redraw(app);
		} else if (sym == XKB_KEY_v || sym == XKB_KEY_V) {
			perform_action(st, A_PASTE);
			pui_app_request_redraw(app);
		}
		return;
	}
	if (sym == XKB_KEY_F2) {
		int idx = -1;
		for (int i = 0; i < st->nicons; i++)
			if (st->icons[i].selected) {
				idx = i;
				break;
			}
		if (idx < 0)
			idx = st->anchor;
		if (idx >= 0 && selected_count(st) <= 1) {
			clear_selection(st);
			st->icons[idx].selected = true;
			begin_rename(st, idx);
			pui_app_request_redraw(app);
		}
		return;
	}
	if (sym == XKB_KEY_Delete) {
		if (selected_count(st) > 0) {
			confirm_open_for(st, is_shift(mods) ? A_DELETE : A_TRASH);
			pui_app_request_redraw(app);
		}
		return;
	}
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
		if (selected_count(st) > 0)
			perform_action(st, A_OPEN);
		pui_app_request_redraw(app);
		return;
	}
	if (sym == XKB_KEY_Escape) {
		clear_selection(st);
		st->anchor = -1;
		pui_app_request_redraw(app);
		return;
	}
	/* Type-ahead selection. */
	if (text && *text && (unsigned char)text[0] >= 0x20) {
		int cur = -1;
		for (int i = 0; i < st->nicons; i++)
			if (st->icons[i].selected) {
				cur = i;
				break;
			}
		for (int k = 1; k <= st->nicons; k++) {
			int i = (cur >= 0 ? cur + k : k - 1) % st->nicons;
			if (strncasecmp(st->icons[i].name, text, strlen(text)) == 0) {
				clear_selection(st);
				st->icons[i].selected = true;
				st->anchor = i;
				pui_app_request_redraw(app);
				break;
			}
		}
	}
}

/* ------------------------------------------------------------------ config / fs watch */

static time_t mtime_of(const char *path) {
	if (!path)
		return 0;
	struct stat sb;
	if (stat(path, &sb) != 0)
		return 0;
	return sb.st_mtime;
}

static void load_config(struct desktop_state *st) {
	pconfig_defaults(&st->config);
	if (st->config_path)
		pconfig_load(&st->config, st->config_path);
	ptheme_load_config(&st->theme, &st->config);
	st->config_mtime = mtime_of(st->config_path);
	if (!st->config.desktop_icons) {
		/* Hiding icons cancels any in-flight interaction with them. */
		st->hover = -1;
		st->editing_idx = -1;
		st->drag_mode = 0;
		st->drag_active = false;
	}
}

static void ensure_watch(struct desktop_state *st) {
	if (st->inotify_fd < 0 || !st->desktop_dir)
		return;
	if (st->wd >= 0)
		return;
	st->wd = inotify_add_watch(st->inotify_fd, st->desktop_dir,
		IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_ATTRIB |
		IN_CLOSE_WRITE | IN_DELETE_SELF | IN_MOVE_SELF);
}

static void fs_event_cb(void *user) {
	struct desktop_state *st = user;
	if (!st || st->inotify_fd < 0)
		return;
	char buf[8192];
	bool got = false;
	for (;;) {
		ssize_t n = read(st->inotify_fd, buf, sizeof(buf));
		if (n <= 0) {
			if (n < 0 && errno == EINTR)
				continue;
			break;
		}
		got = true;
		for (ssize_t off = 0; off + (ssize_t)sizeof(struct inotify_event) <= n;) {
			struct inotify_event *ev = (struct inotify_event *)(buf + off);
			if (ev->mask & (IN_DELETE_SELF | IN_MOVE_SELF | IN_IGNORED))
				st->wd = -1;
			off += (ssize_t)sizeof(struct inotify_event) + ev->len;
		}
	}
	if (!got)
		return;
	/* Coalesce bursts: reload now and once more on next loop tick if events pile up. */
	st->fs_dirty = false;
	reload_icons(st, false);
	ensure_watch(st);
	pui_app_request_redraw(st->app);
}

static void desktop_configure(struct pui_app *app, int width, int height, void *user) {
	(void)app;
	struct desktop_state *st = user;
	st->win_w = width;
	st->win_h = height;
	resolve_layout(st);
	pui_app_request_redraw(st->app);
}

static void desktop_closed(struct pui_app *app, void *user) {
	(void)app;
	(void)user;
}

static const struct pui_callbacks desktop_callbacks = {
	.draw = draw_desktop,
	.pointer_motion = desktop_pointer_motion,
	.pointer_button = desktop_pointer_button,
	.pointer_leave = desktop_pointer_leave,
	.key = desktop_key,
	.configure = desktop_configure,
	.closed = desktop_closed,
};

/* ------------------------------------------------------------------ main */

int main(int argc, char **argv) {
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--version") == 0) {
			printf("polaris-desktop %s\n", POLARIS_VERSION);
			return 0;
		} else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			printf("Usage: polaris-desktop [--version]\n");
			return 0;
		}
	}
	plog_set_prog("polaris-desktop");
	plog_set_level_from_env();
	signal(SIGPIPE, SIG_IGN);

	struct desktop_state *st = xcalloc(1, sizeof(*st));
	st->icon_cache = pui_icon_cache_create();
	st->hover = -1;
	st->anchor = -1;
	st->editing_idx = -1;
	st->last_click_idx = -1;
	st->inotify_fd = -1;
	st->wd = -1;
	st->confirm_hover = 0;

	st->config_dir = polaris_config_dir();
	st->config_path = st->config_dir ? path_join(st->config_dir, "config") : NULL;
	load_config(st);
	st->desktop_dir = user_desktop_dir();
	char *sdir = polaris_state_dir();
	st->state_file = sdir ? path_join(sdir, "desktop-icons.tsv") : NULL;
	free(sdir);

	st->inotify_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	ensure_watch(st);

	double sc = ui_scale_of(st);
	st->win_w = (int)lround(1024.0 * sc);
	st->win_h = (int)lround(600.0 * sc);
	reload_icons(st, false);

	st->app = pui_app_create("polaris-desktop", "Polaris Desktop", st->win_w,
		st->win_h, &desktop_callbacks, st);
	if (!st->app) {
		LOG_ERR("polaris-desktop: cannot create Wayland window");
		pui_icon_cache_destroy(st->icon_cache);
		free_icons(st);
		if (st->inotify_fd >= 0)
			close(st->inotify_fd);
		free(st->desktop_dir);
		free(st->config_path);
		free(st->config_dir);
		free(st->state_file);
		free(st);
		return 1;
	}
	if (st->inotify_fd >= 0)
		pui_app_set_extra_fd(st->app, st->inotify_fd, fs_event_cb, st);
	pui_app_request_redraw(st->app);
	st->next_config_check = now_ms() + 1500;

	while (!pui_app_should_quit(st->app)) {
		int64_t now = now_ms();
		bool redraw = false;
		if (st->msg[0] && now >= st->msg_until) {
			st->msg[0] = 0;
			redraw = true;
		}
		if (now >= st->next_config_check) {
			st->next_config_check = now + 1500;
			if (mtime_of(st->config_path) != st->config_mtime) {
				load_config(st);
				resolve_layout(st);
				redraw = true;
			}
		}
		if (redraw)
			pui_app_request_redraw(st->app);
		/* Sleep until the next real deadline instead of waking 2x/s just to
		 * re-check the clock. Wayland and inotify events still wake us early. */
		int64_t wait = st->next_config_check - now;
		if (wait < 1)
			wait = 1;
		if (st->msg[0]) {
			int64_t msg_in = st->msg_until - now;
			if (msg_in < 1)
				msg_in = 1;
			if (msg_in < wait)
				wait = msg_in;
		}
		if (wait > 60000)
			wait = 60000;
		if (pui_app_iterate(st->app, (int)wait) < 0)
			break;
	}

	pui_app_destroy(st->app);
	confirm_close(st);
	clipboard_clear(st);
	set_selected_after(st, NULL, 0);
	if (st->rubber_base)
		free(st->rubber_base);
	pui_icon_cache_destroy(st->icon_cache);
	free_icons(st);
	saved_pos_free(st);
	for (int i = 0; i < st->nselected_after; i++)
		free(st->selected_after[i]);
	free(st->selected_after);
	if (st->inotify_fd >= 0)
		close(st->inotify_fd);
	free(st->desktop_dir);
	free(st->config_path);
	free(st->config_dir);
	free(st->state_file);
	free(st);
	return 0;
}
