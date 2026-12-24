/* BOUNCE: the sound as heard, N bars or the chain once round, caught by the engine from a bar line
 * (engine_bounce) and written to bounce/BOUNCEnnn.wav on a thread of its own. The file has its name, and the
 * screen says BOUNCED, only once all of it is on the card: until then it is BOUNCEnnn.wav.tmp. With stems, each
 * source that sounded has a file as long in bounce/BOUNCEnnn/, written before the mix */
#define _GNU_SOURCE /* syncfs */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "engine.h"
#include "ui_int.h"

static const char *bnc_dir = "bounce";
static int16_t *buf;           /* the engine's while it catches */
static int16_t *stem_buf[NSTEM]; /* the same, a stem each ([0] NULL: without) */
static int bars_asked, chain_asked;
static volatile int writing;   /* a file being written */
static char last_name[64];     /* the last one written, for the screen */
static volatile int last_ok = -1;
static volatile int last_stems; /* how many it has */
static volatile int last_err;  /* why it wasn't written (errno) */

void bounce_set_dir(const char *d) { bnc_dir = d; }

static void put32(FILE *f, uint32_t v) { fwrite(&v, 4, 1, f); }
static void put16(FILE *f, uint16_t v) { fwrite(&v, 2, 1, f); }

typedef struct {
    int16_t *pcm, *stem[NSTEM];
    int frames, rate;
    char path[512];
} Job;

static const char *const stem_names[NSTEM] = {"BREAK1", "BREAK2", "BREAK3", "BREAK4", "BASS", "REVERB"};
#define STEMS_S 120 /* the longest with stems: six more of them have to fit in the memory */

/* why a bounce can't be written, for the screen */
static const char *why(int err)
{
    return err == EROFS                    ? "THE SD CARD IS READ-ONLY"
           : err == ENOSPC                 ? "THE SD CARD IS FULL"
           : err == EIO                    ? "THE SD CARD HAD AN ERROR"
           : err == EACCES || err == EPERM ? "NO PERMISSION"
                                           : "FILE ERROR";
}

/* the folder's own entries (a file's new name) onto the card; a file system that can't do a folder: all of it */
static int sync_dir(const char *dir)
{
    int fd = open(dir, O_RDONLY | O_DIRECTORY);
    if (fd < 0)
        return 0;
    int ok = fsync(fd) == 0 || syncfs(fd) == 0;
    int e = errno;
    close(fd);
    errno = e;
    return ok;
}

/* the whole file at path, on the card when this returns 1. Without the syncs it would sit in memory for half a
 * minute or so, and a Brick switched off in that time leaves an empty file */
static int write_file(const char *path, const char *dir, const int16_t *pcm, int frames, int rate)
{
    char tmp[600];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f)
        return 0;
    uint32_t bytes = (uint32_t)frames * 4u;
    fwrite("RIFF", 1, 4, f), put32(f, 36 + bytes), fwrite("WAVEfmt ", 1, 8, f);
    put32(f, 16), put16(f, 1), put16(f, 2), put32(f, (uint32_t)rate), put32(f, (uint32_t)rate * 4u);
    put16(f, 4), put16(f, 16), fwrite("data", 1, 4, f), put32(f, bytes);
    fwrite(pcm, 4, (size_t)frames, f);
    int ok = !ferror(f) && fflush(f) == 0 && fsync(fileno(f)) == 0;
    int e = errno;
    if (fclose(f) != 0 && ok)
        ok = 0, e = errno;
    if (ok && rename(tmp, path) != 0)
        ok = 0, e = errno;
    if (!ok) {
        unlink(tmp);
        errno = e;
        return 0;
    }
    return sync_dir(dir);
}

/* BOUNCEnnn/BASS.wav and so on, those that sounded; how many, or -1 */
static int write_stems(const Job *j)
{
    char dir[sizeof j->path], path[sizeof j->path + 16];
    snprintf(dir, sizeof dir, "%.*s", (int)strlen(j->path) - 4, j->path);
    int n = 0;
    for (int v = 0; v < NSTEM; v++) {
        size_t i = 0, len = (size_t)j->frames * 2;
        while (i < len && !j->stem[v][i])
            i++;
        if (i == len)
            continue;
        if (!n && mkdir(dir, 0755) != 0 && errno != EEXIST)
            return -1;
        snprintf(path, sizeof path, "%s/%s.wav", dir, stem_names[v]);
        if (!write_file(path, dir, j->stem[v], j->frames, j->rate))
            return -1;
        n++;
    }
    return n;
}

static void free_all(int16_t *pcm, int16_t **stem)
{
    free(pcm);
    for (int v = 0; v < NSTEM; v++) {
        free(stem[v]);
        stem[v] = NULL;
    }
}

static void *writer(void *arg)
{
    Job *j = arg;
    int stems = j->stem[0] ? write_stems(j) : 0;
    int ok = stems >= 0 && write_file(j->path, bnc_dir, j->pcm, j->frames, j->rate);
    last_err = ok ? 0 : errno;
    if (ok)
        fprintf(stderr, "bounce: %s, %.1f s, %d stems, on the card\n", j->path, (double)j->frames / j->rate, stems);
    else
        fprintf(stderr, "bounce: %s not written: %s\n", j->path, strerror(last_err));
    last_stems = stems;
    free_all(j->pcm, j->stem);
    free(j);
    last_ok = ok;
    __sync_synchronize();
    writing = 0;
    return NULL;
}

/* the next free bounce/BOUNCEnnn.wav */
static int next_path(char *path, int n, char *name, int nn)
{
    mkdir(bnc_dir, 0755);
    for (int i = 1; i < 1000; i++) {
        snprintf(name, (size_t)nn, "BOUNCE%03d.wav", i);
        snprintf(path, (size_t)n, "%s/%s", bnc_dir, name);
        struct stat st;
        char dir[512];
        snprintf(dir, sizeof dir, "%s/BOUNCE%03d", bnc_dir, i); /* (a folder of stems alone keeps its number) */
        if (stat(path, &st) != 0 && stat(dir, &st) != 0)
            return 1;
    }
    return 0;
}

int bounce_busy(void) { return buf != NULL || writing; }

/* bars 0: the chain once round */
void bounce_start(int bars, int stems)
{
    if (buf) { /* again: stop now and keep what was caught */
        engine_bounce_stop();
        say("BOUNCE STOPPED");
        return;
    }
    if (writing) {
        say("STILL WRITING THE LAST BOUNCE");
        return;
    }
    /* a card that can't be written: said now, not after all its bars */
    mkdir(bnc_dir, 0755);
    if (access(bnc_dir, W_OK) != 0) {
        int e = errno;
        fprintf(stderr, "bounce: can't write in %s: %s\n", bnc_dir, strerror(e));
        say_long("CAN'T BOUNCE: %s", why(e));
        return;
    }
    int chain = bars == 0;
    if (chain) {
        if (!song.chain_on || song.chain_n < 1) {
            say("BOUNCE CHAIN: THE CHAIN IS OFF");
            return;
        }
        if (live.journey) { /* (the chain waits while it plays: the bounce would never start) */
            say("BOUNCE CHAIN: TURN THE JOURNEY OFF FIRST");
            return;
        }
        for (int k = 0; k < song.chain_n; k++)
            bars += clampi(song.chain_bars[k], 1, 16);
    }
    /* room for its bars at half the tempo (the tempo can move while it plays), five minutes at most */
    int rate = engine_sample_rate();
    float bpm = song.bpm > 40.f ? song.bpm : 40.f;
    for (int k = 0; chain && k < song.chain_n; k++) /* the chain's slowest entry's tempo, if slower */
        if (chain_entry_bpm(k) > 0.f && chain_entry_bpm(k) < bpm)
            bpm = chain_entry_bpm(k);
    double frames = bars * 16.0 * rate * 15.0 / (bpm * 0.5) + rate;
    if (stems && bars * 16.0 * 15.0 / bpm > STEMS_S) {
        say("WITH STEMS: %d MINUTES AT MOST", STEMS_S / 60);
        return;
    }
    double most = rate * (stems ? (double)STEMS_S : 300.0);
    if (frames > most)
        frames = most;
    buf = malloc((size_t)frames * 4);
    int room = buf != NULL;
    for (int v = 0; stems && v < NSTEM; v++) /* (memory is taken as it fills up) */
        room &= (stem_buf[v] = malloc((size_t)frames * 4)) != NULL;
    if (!room) {
        free_all(buf, stem_buf);
        buf = NULL;
        say("NO ROOM FOR THE BOUNCE");
        return;
    }
    bars_asked = bars, chain_asked = chain;
    engine_bounce(buf, stems ? stem_buf : NULL, (int)frames, bars, chain);
    if (!live.playing) {
        live.chain_pos = -1;
        engine_set_playing(1);
        say(stems ? "BOUNCING %d BARS + STEMS FROM THE TOP" : "BOUNCING %d BARS FROM THE TOP", bars);
    }
    else if (chain)
        say("BOUNCE: FROM THE CHAIN'S FIRST ENTRY (%d BARS%s)", bars, stems ? " + STEMS" : "");
    else
        say("BOUNCE: %d BARS%s FROM THE NEXT BAR LINE", bars, stems ? " + STEMS" : "");
}

/* what was caught goes to its file, on a thread (the audio is done with buf) */
static void save_caught(int frames)
{
    int16_t *pcm = buf, *stem[NSTEM];
    memcpy(stem, stem_buf, sizeof stem);
    memset(stem_buf, 0, sizeof stem_buf);
    buf = NULL;
    if (frames <= 0) {
        free_all(pcm, stem);
        say("BOUNCE CALLED OFF");
        return;
    }
    Job *j = malloc(sizeof *j);
    if (!j || !next_path(j->path, sizeof j->path, last_name, sizeof last_name)) {
        free_all(pcm, stem);
        free(j);
        say("BOUNCE NOT WRITTEN: NO FILE NAME LEFT");
        return;
    }
    memcpy(j->stem, stem, sizeof stem);
    j->pcm = pcm, j->frames = frames, j->rate = engine_sample_rate();
    writing = 1;
    pthread_t t;
    if (pthread_create(&t, NULL, writer, j) != 0) {
        writing = 0;
        writer(j); /* no thread: here */
        return;
    }
    pthread_detach(t);
    say("WRITING %s/%s ...", bnc_dir, last_name);
}

/* from ui_tick: a bounce done goes to its file */
void bounce_poll(void)
{
    static int said_ok = -1;
    if (last_ok >= 0 && !writing) {
        said_ok = last_ok;
        last_ok = -1;
        if (said_ok)
            say(last_stems ? "BOUNCED: %s/%s + %d STEMS" : "BOUNCED: %s/%s", bnc_dir, last_name, last_stems);
        else
            say_long("BOUNCE NOT SAVED: %s", why(last_err));
    }
    if (!buf)
        return;
    int frames, left;
    if (engine_bounce_state(&frames, &left) != BNC_DONE)
        return;
    engine_bounce_reset();
    save_caught(frames);
}

/* at quit, the sound stopped: a bounce still being caught is kept as far as it got, and the file being written is
 * waited for (a minute at most, for a card that has stopped answering) */
void bounce_quit(void)
{
    int frames;
    if (writing || buf)
        fprintf(stderr, "bounce: finishing the file before quitting\n");
    for (int t = 0; t < 6000 && writing; t++)
        usleep(10000);
    if (!buf)
        return;
    if (engine_bounce_state(&frames, NULL) == BNC_ARMED)
        frames = 0; /* (its first bar line never came) */
    engine_bounce_reset();
    save_caught(frames);
    for (int t = 0; t < 6000 && writing; t++)
        usleep(10000);
}

/* the BOUNCE field's text: what it catches, or how far it has got */
void bounce_status(int len_pick, char *val, int n)
{
    int frames, left, st = buf ? engine_bounce_state(&frames, &left) : BNC_IDLE;
    if (st == BNC_ARMED)
        snprintf(val, (size_t)n, "WAIT");
    else if (st == BNC_REC)
        snprintf(val, (size_t)n, "REC %d/%d", bars_asked - left + 1, bars_asked);
    else if (writing)
        snprintf(val, (size_t)n, "WRITING");
    else if (len_pick == 0)
        snprintf(val, (size_t)n, "CHAIN");
    else
        snprintf(val, (size_t)n, "%d BARS", 2 << len_pick);
}

/* the test's: the last file's name */
const char *bounce_last(void) { return last_name; }
int bounce_writing(void) { return writing; }
