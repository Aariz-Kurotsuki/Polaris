#ifndef POLARIS_DESKTOP_H
#define POLARIS_DESKTOP_H

#include <stdbool.h>

struct desktop_entry {
	char *id;
	char *path;
	char *name;
	char *exec;
	char *icon;
	char *categories;
	char *try_exec;
	char *only_show_in;
	char *not_show_in;
	bool application;
	bool terminal;
	bool no_display;
	bool hidden;
};

struct desktop_list {
	struct desktop_entry *items;
	int count;
};

bool desktop_parse_file(const char *path, const char *id, struct desktop_entry *out);
void desktop_entry_free(struct desktop_entry *e);
void desktop_list_free(struct desktop_list *l);
/* Scans XDG data dirs' applications/ folders in priority order (user dir first,
 * then XDG_DATA_DIRS). The first file found for an id shadows later ones even
 * when it is Hidden/NoDisplay or filtered out. Applies the Desktop Entry
 * visibility rules against XDG_CURRENT_DESKTOP and PATH (TryExec).
 * Returns number of entries loaded. */
int desktop_list_load(struct desktop_list *out);
struct desktop_entry *desktop_list_find(struct desktop_list *l, const char *id);
/* Appends a synthetic entry (sorted into the list) when no entry with the same
 * id exists yet. Returns false when id exists, input is invalid or the list is full. */
bool desktop_list_add(struct desktop_list *l, const char *id, const char *name,
	const char *exec, const char *icon, const char *categories);

/* Resolves a TryExec value: absolute/relative paths are checked directly, bare
 * names are searched in PATH. Returns true when an executable regular file exists. */
typedef bool (*desktop_exec_resolver_fn)(const char *name, void *user);
bool desktop_default_resolver(const char *name, void *user);
/* Freedesktop Desktop Entry visibility rules: Type=Application, not NoDisplay,
 * not Hidden, OnlyShowIn/NotShowIn against current_desktop (colon-separated,
 * case-insensitive; NULL/empty means unset: OnlyShowIn hides, NotShowIn keeps),
 * and TryExec resolvable (NULL resolver = desktop_default_resolver). */
bool desktop_entry_should_show(const struct desktop_entry *e, const char *current_desktop,
	desktop_exec_resolver_fn resolver, void *resolver_user);

/* Splits Exec into argv without a shell; strips field codes; handles quotes. */
bool desktop_build_argv(const struct desktop_entry *e, char ***argv_out, int *argc_out);
void desktop_argv_free(char **argv, int argc);
/* Case-insensitive fuzzy search over name/id/categories. Returns match count. */
int desktop_search(const struct desktop_list *l, const char *query, int *out_idx, int max_out);

#endif
