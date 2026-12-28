#ifndef POLARIS_MESH_H
#define POLARIS_MESH_H

#include "atlas_mesh.h"

#include <stdbool.h>

struct polaris_server;

struct polaris_mesh_state {
	struct atlas_mesh_list list;
	char *last_status_body;
};

void mesh_init(struct polaris_server *s);
void mesh_fini(struct polaris_server *s);
void mesh_refresh(struct polaris_server *s);
bool mesh_publish(struct polaris_server *s);
void mesh_append_state_json(struct polaris_server *s, struct strbuf *sb);
char *mesh_peers_json(struct polaris_server *s);
char *mesh_text(struct polaris_server *s);
void mesh_append_snapshot_line(struct polaris_server *s, struct strbuf *sb);
char *mesh_status_line(struct polaris_server *s);

#endif
