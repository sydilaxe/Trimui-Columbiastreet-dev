/* Songs saved in the background, safely on the card before they count as saved (songsave.c). All of it from the
 * thread that calls song_save_prepare. */
#ifndef CS_SONGSAVE_H
#define CS_SONGSAVE_H

#include <stddef.h>

#define SONGSAVE_AUTO -1 /* the tag of the song kept by itself; 0 and up: a song file's number */

/* the song as song_save_prepare left it, into path, after the ones already waiting; 0: no memory */
int songsave_start(const char *path, int tag);
/* one that has finished, the oldest first: 1, its tag and path, and err 0 or why not (errno); 0 if there is none */
int songsave_done(int *tag, char *path, int n, int *err);
int songsave_busy(void);
void songsave_wait(void); /* until all are written (or failed): before reading one, and before the app ends */

/* data as the file path, on the card when this returns 0 (or errno: path is as it was, or gone with path.bak in its
 * place); the file before it stays as path.bak, if whole() says it is one */
int file_keep(const char *path, const void *data, size_t n, int (*whole)(const char *path));

#endif
