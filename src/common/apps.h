#ifndef POLARIS_APPS_H
#define POLARIS_APPS_H

#include <stdbool.h>
#include <stddef.h>

/* File classes used to pick a configured default application.
 * UNKNOWN only comes from the name-only check: the caller may sniff content. */
enum {
	PAPPS_KIND_OTHER = 0,
	PAPPS_KIND_DIRECTORY,
	PAPPS_KIND_BROWSER,
	PAPPS_KIND_EDITOR,
	PAPPS_KIND_UNKNOWN,
};

/* Classifies by name alone (extension table and a few well-known file names).
 * Directories are DIRECTORY; known binary/media types are OTHER; unrecognised
 * names are UNKNOWN so the caller can sniff content. */
int papps_kind_from_name(const char *name, bool is_dir);

/* Sniffs the first bytes of a regular file: text-like content is EDITOR,
 * anything with NUL/control bytes or a known binary magic is OTHER. */
int papps_kind_from_bytes(const unsigned char *data, size_t len);

/* Full classification: stat() + name table + a bounded 512-byte sniff for
 * regular files whose name is not conclusive. Never fails hard; missing or
 * unreadable paths are OTHER. */
int papps_kind_for_path(const char *path);

/* Stable human name ("other", "directory", "browser", "editor", "unknown"). */
const char *papps_kind_name(int kind);

#endif
