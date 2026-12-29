#include "server.h"
#include "util.h"
#include "log.h"

#include <stdlib.h>

char *server_state_path(void) {
	char *dir = polaris_cache_dir();
	char *p = path_join(dir, "state.json");
	free(dir);
	return p;
}

bool server_state_write(struct polaris_server *s, const char *json) {
	(void)s;
	if (!json)
		return false;
	char *dir = polaris_cache_dir();
	if (!mkdir_p(dir, 0700)) {
		LOG_WARN("state: cannot create %s", dir);
		free(dir);
		return false;
	}
	free(dir);
	char *path = server_state_path();
	bool ok = write_file_atomic_nosync_str(path, json);
	if (!ok)
		LOG_WARN("state: cannot write %s", path);
	free(path);
	return ok;
}
