#ifndef POLARIS_COMPOSITOR_MEDIA_H
#define POLARIS_COMPOSITOR_MEDIA_H

#include <stdbool.h>

struct polaris_server;

/* Bounded snapshot fields exposed to the bar/IPC without extra copies. */
#define POLARIS_MEDIA_TITLE_MAX 256
#define POLARIS_MEDIA_ARTIST_MAX 256
#define POLARIS_MEDIA_ALBUM_MAX 256
#define POLARIS_MEDIA_ART_MAX 1024
#define POLARIS_MEDIA_ARTFILE_MAX 512
#define POLARIS_MEDIA_PLAYER_MAX 256

/* Current MPRIS snapshot. active is true only while a Playing or Paused player
 * is selected; when inactive every string field is empty and status is
 * "Stopped". status is always one of Playing, Paused or Stopped. player is the
 * selected org.mpris.MediaPlayer2.* well-known bus name. */
struct polaris_media {
	bool active;
	char title[POLARIS_MEDIA_TITLE_MAX];
	char artist[POLARIS_MEDIA_ARTIST_MAX];
	char album[POLARIS_MEDIA_ALBUM_MAX];
	char status[16];
	char art[POLARIS_MEDIA_ART_MAX]; /* only file://, http:// or https:// URLs */
	char art_file[POLARIS_MEDIA_ARTFILE_MAX]; /* cached local PNG for file:// art; empty otherwise */
	char player[POLARIS_MEDIA_PLAYER_MAX];
	bool can_control;
	bool can_play;
	bool can_pause;
	bool can_next;
	bool can_prev;
};

/* Session-bus MPRIS client. init/fini/sync/cmd are safe before init and with a
 * missing session bus. Commands are queued asynchronously and return true when
 * handed to the bus for the selected player. */
void media_dbus_init(struct polaris_server *s);
void media_dbus_fini(struct polaris_server *s);
void media_dbus_sync(struct polaris_server *s);
bool media_cmd(struct polaris_server *s, const char *cmd);

/* Heap-allocated JSON object with active,title,artist,album,status,art,player.
 * NULL only on allocation failure. */
char *media_state_json(struct polaris_server *s);

/* Snapshot access. media_dbus_get returns NULL only for a NULL server or when
 * another server owns the singleton; getters never return NULL for strings. */
struct polaris_media *media_dbus_get(struct polaris_server *s);
bool media_active(struct polaris_server *s);
const char *media_title(struct polaris_server *s);
const char *media_artist(struct polaris_server *s);
const char *media_album(struct polaris_server *s);
const char *media_status(struct polaris_server *s);
const char *media_art(struct polaris_server *s);
const char *media_player(struct polaris_server *s);

#endif
