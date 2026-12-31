#ifndef POLARIS_MEDIAMETA_H
#define POLARIS_MEDIAMETA_H

#include <stdbool.h>

/* Tiny key=value snapshot of the active media player, published by the
 * compositor to XDG_CACHE_HOME/polaris/media.state whenever the
 * MPRIS selection changes. The lock screen reads it without talking to D-Bus,
 * so media info stays available while the session is locked. */

#define MEDIAMETA_TITLE_MAX 256
#define MEDIAMETA_ARTIST_MAX 256
#define MEDIAMETA_STATUS_MAX 16

struct mediameta {
	bool active;
	char title[MEDIAMETA_TITLE_MAX];
	char artist[MEDIAMETA_ARTIST_MAX];
	char status[MEDIAMETA_STATUS_MAX];
};

/* Fills out. Missing, unreadable or corrupt files leave active=false. */
bool mediameta_read(struct mediameta *out);

/* Atomically writes the snapshot (no fsync; regenerable cache). */
bool mediameta_write(const struct mediameta *m);

#endif
