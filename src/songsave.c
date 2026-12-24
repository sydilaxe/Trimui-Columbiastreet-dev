/* Songs written to the SD card on a thread of their own (songsave.h): the card is waited on until it really has the
 * file, which can take it a second, and neither the screen nor the buttons stop for that. */
#define _GNU_SOURCE /* syncfs */
#include "songsave.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "engine.h"

/* the folder path is in: its entries (the files' names) onto the card; a file system that can't do a folder: all of it */
static int sync_folder_of(const char *path)
{
    char dir[512];
    snprintf(dir, sizeof dir, "%s", path);
    char *e = strrchr(dir, '/');
    if (e)
        e[e == dir] = 0;
    int fd = open(e ? dir : ".", O_RDONLY | O_DIRECTORY);
    if (fd < 0)
        return 0;
    int ok = fsync(fd) == 0 || syncfs(fd) == 0, err = errno;
    close(fd);
    errno = err;
    return ok;
}

/* The new file goes to path.tmp and is on the card before it takes path's place, and the one that was there stays as
 * path.bak: switched off at any moment, one of the two is whole. Without the syncs the file would sit in memory for
 * half a minute, and its name could reach the card before it */
int file_keep(const char *path, const void *data, size_t n, int (*whole)(const char *path))
{
    char tmp[520], bak[520];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    snprintf(bak, sizeof bak, "%s.bak", path);
    FILE *f = fopen(tmp, "wb");
    if (!f)
        return errno ? errno : EIO;
    errno = 0;
    int ok = fwrite(data, n, 1, f) == 1 && fflush(f) == 0 && fsync(fileno(f)) == 0, err = errno;
    if (fclose(f) != 0 && ok)
        ok = 0, err = errno;
    if (ok && whole(path) && rename(path, bak) != 0) /* (a damaged one doesn't push out the good one before it) */
        ok = 0, err = errno;
    if (ok && rename(tmp, path) != 0)
        ok = 0, err = errno;
    if (!ok) {
        remove(tmp);
        return err ? err : EIO;
    }
    return sync_folder_of(path) ? 0 : errno ? errno : EIO;
}

typedef struct Job {
    struct Job *next;
    SongFile *song;
    char path[512];
    int tag, err;
} Job;

static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t idle = PTHREAD_COND_INITIALIZER;
static Job *todo, *done; /* oldest first */
static int running;      /* the thread is there, and has the one it is writing */

static void put_last(Job **l, Job *j)
{
    while (*l)
        l = &(*l)->next;
    j->next = NULL;
    *l = j;
}

static void *writer(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&m);
    while (todo) {
        Job *j = todo;
        todo = j->next;
        pthread_mutex_unlock(&m);
        j->err = song_file_put(j->song, j->path);
        free(j->song);
        j->song = NULL;
        pthread_mutex_lock(&m);
        put_last(&done, j);
    }
    running = 0;
    pthread_cond_broadcast(&idle);
    pthread_mutex_unlock(&m);
    return NULL;
}

int songsave_start(const char *path, int tag)
{
    Job *j = calloc(1, sizeof *j);
    if (!j || !(j->song = song_save_copy())) {
        free(j);
        return 0;
    }
    snprintf(j->path, sizeof j->path, "%s", path);
    j->tag = tag;
    pthread_mutex_lock(&m);
    put_last(&todo, j);
    if (!running) {
        pthread_t t;
        running = 1;
        if (pthread_create(&t, NULL, writer, NULL) == 0)
            pthread_detach(t);
        else { /* no thread: here, then */
            pthread_mutex_unlock(&m);
            writer(NULL);
            return 1;
        }
    }
    pthread_mutex_unlock(&m);
    return 1;
}

int songsave_done(int *tag, char *path, int n, int *err)
{
    pthread_mutex_lock(&m);
    Job *j = done;
    if (j)
        done = j->next;
    pthread_mutex_unlock(&m);
    if (!j)
        return 0;
    *tag = j->tag, *err = j->err;
    snprintf(path, (size_t)n, "%s", j->path);
    free(j);
    return 1;
}

int songsave_busy(void)
{
    pthread_mutex_lock(&m);
    int b = running;
    pthread_mutex_unlock(&m);
    return b;
}

void songsave_wait(void)
{
    pthread_mutex_lock(&m);
    while (running)
        pthread_cond_wait(&idle, &m);
    pthread_mutex_unlock(&m);
}
