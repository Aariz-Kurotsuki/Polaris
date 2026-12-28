#ifndef POLARIS_ATLAS_MESH_H
#define POLARIS_ATLAS_MESH_H

#include "util.h"

#include <stdbool.h>
#include <stddef.h>

/* ATLAS constellation mesh: read-only view of sibling contract-v1 status files
 * under the shared cache root. No daemon, no polling; callers scan on demand. */

#define ATLAS_MESH_MAX 16
#define ATLAS_MESH_NODE_LEN 32
#define ATLAS_MESH_LABEL_LEN 24
#define ATLAS_MESH_VERSION_LEN 24
#define ATLAS_MESH_SUMMARY_LEN 160
#define ATLAS_MESH_CWD_LEN 256
#define ATLAS_MESH_BRANCH_LEN 96

struct atlas_mesh_peer {
	char node[ATLAS_MESH_NODE_LEN];
	char label[ATLAS_MESH_LABEL_LEN];
	char version[ATLAS_MESH_VERSION_LEN];
	char summary[ATLAS_MESH_SUMMARY_LEN];
	char cwd[ATLAS_MESH_CWD_LEN];
	char branch[ATLAS_MESH_BRANCH_LEN];
	long long updated;
	int pid;
	/* Stat identity of the source status.json, used to reuse unchanged peers. */
	unsigned long long inode;
	long long size;
	long long mtime_sec;
	long mtime_nsec;
};

struct atlas_mesh_list {
	struct atlas_mesh_peer peers[ATLAS_MESH_MAX];
	int count;
};

/* Human label for a known node id ("Terminal", "Mira", ...), or NULL. */
const char *atlas_mesh_node_label(const char *node);

/* Shared cache root: $ATLAS_CACHE_DIR, else $XDG_CACHE_HOME, else ~/.cache. */
char *atlas_mesh_cache_root(void);

/* Parse one contract-v1 status.json object. Validates the expected node id,
 * contract 1, present:true and (when a pid field is present) a live pid.
 * On success fills node/label/version/cwd/branch/summary/updated/pid. */
bool atlas_mesh_parse_status(const char *json, const char *expect_node,
	struct atlas_mesh_peer *out);

/* Refresh the list in place from the cache root. Unchanged files (same inode,
 * size and mtime) keep their previously parsed peer; missing, corrupt, stale or
 * dead-pid entries are dropped. */
void atlas_mesh_scan(struct atlas_mesh_list *list);

int atlas_mesh_find(const struct atlas_mesh_list *list, const char *node);

/* Appends the peers as a compact JSON array (no trailing newline). */
void atlas_mesh_append_array(const struct atlas_mesh_list *list, struct strbuf *sb);

/* Human-readable lines for IPC "mesh" (heap string, NUL-terminated). */
char *atlas_mesh_text(const struct atlas_mesh_list *list);

/* Appends peer labels joined by sep, or "none" when empty. */
void atlas_mesh_labels(const struct atlas_mesh_list *list, struct strbuf *sb,
	const char *sep);

#endif
