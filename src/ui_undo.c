/* Undo and redo on every page (R2 + SELECT, R2 + START): each press that changes the song is kept as what it
 * changed, byte by byte, so undoing it puts back only that, whatever else has happened since. The mutes and
 * solos are the performance, not an edit: never kept, never put back. An edit to the pattern belongs to the
 * pattern it was made on: once a slot, the chain or a song has switched another in (live.pat_gen), undoing it
 * leaves the pattern alone and puts back the rest */
#include <stddef.h>
#include <string.h>

#include "engine.h"
#include "ui_int.h"

#define NUNDO 64
typedef struct {
    Song pre, post;
    uint32_t gen; /* live.pat_gen after the edit */
    int key;      /* what made it: 0 a press, a CC's number + 1 (a knob turned is one edit) */
} Edit;
static Edit edits[NUNDO];
static int n_undo, n_redo, top; /* edits[top - 1] the last; n_undo back, n_redo forward from it */
static Song before;
static int armed;

/* the mutes and solos of a copy made the same as song's: they are left out */
static void same_perf(Song *s)
{
    memcpy(s->pat.mute, song.pat.mute, sizeof s->pat.mute);
    memcpy(s->solo, song.solo, sizeof s->solo);
}

void undo_begin(void)
{
    before = song;
    armed = 1;
}

static void end(int merge, int key);

/* after a press: what it changed, kept (a held X / Y's repeats add to the press's own) */
void undo_end(int repeats) { end(repeats, 0); }

/* after a MIDI CC: a run of the same CC (a knob turned) is one edit; key 0 never runs on (a press, as mutate) */
void undo_end_cc(int cc) { end(cc > 0, cc > 0 ? cc + 1 : 0); }

static void end(int merge, int key)
{
    if (!armed)
        return;
    armed = 0;
    same_perf(&before);
    if (!memcmp(&before, &song, sizeof song))
        return;
    Edit *last = &edits[(top + NUNDO - 1) % NUNDO];
    if (merge && n_undo && n_redo == 0 && last->gen == live.pat_gen && last->key == key) {
        /* a held press's repeats (a CC's run) add to it, while the same pattern plays (switched since: an edit of
         * its own) */
        last->post = song;
        return;
    }
    Edit *e = &edits[top];
    e->pre = before;
    e->post = song;
    e->gen = live.pat_gen;
    e->key = key;
    top = (top + 1) % NUNDO;
    if (n_undo < NUNDO)
        n_undo++;
    n_redo = 0;
}

/* song's bytes from one copy where the edit changed them (to: post on a redo, pre on an undo) */
static int apply(const Edit *e, int redo)
{
    const unsigned char *a = (const unsigned char *)&e->pre, *b = (const unsigned char *)&e->post;
    const unsigned char *to = redo ? b : a;
    unsigned char *s = (unsigned char *)&song;
    size_t p0 = offsetof(Song, pat), p1 = p0 + sizeof(Pattern);
    int stale = e->gen != live.pat_gen, n = 0;
    for (size_t i = 0; i < sizeof song; i++)
        if (a[i] != b[i] && !(stale && i >= p0 && i < p1))
            s[i] = to[i], n++;
    song_clamp();
    return n;
}

int undo_step(int redo)
{
    armed = 0; /* (the undo itself isn't one) */
    if (redo ? !n_redo : !n_undo) {
        say(redo ? "NOTHING TO REDO" : "NOTHING TO UNDO");
        return 0;
    }
    int i;
    if (redo) {
        i = top;
        top = (top + 1) % NUNDO;
        n_redo--, n_undo++;
    }
    else {
        top = (top + NUNDO - 1) % NUNDO;
        i = top;
        n_undo--, n_redo++;
    }
    int n = apply(&edits[i], redo);
    changed = 1;
    if (!n)
        say(redo ? "REDO: THAT PATTERN HAS GONE BY" : "UNDO: THAT PATTERN HAS GONE BY");
    else if (redo)
        say("REDONE  (%d MORE)", n_redo);
    else
        say("UNDONE  (%d MORE, R2+START: REDO)", n_undo);
    return 1;
}

void undo_forget(void) { n_undo = n_redo = 0; }
int undo_count(int redo) { return redo ? n_redo : n_undo; }
