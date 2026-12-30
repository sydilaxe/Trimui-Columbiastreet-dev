/* Break banks and bass samples, loaded from the app folder.
 *
 * The breaks come in sets, one at a time: each folder in breaks/ is a set
 * (breaks/DIRT/ the curated one), and .wav files loose in breaks/ make one
 * more, BREAKS. A bank is one mono loop with slice points at its hits. A
 * .wav file in a set is a whole loop, cut by onset detection; a tempo in its
 * name ("apache_115bpm.wav") puts the slices on the 16th grid. A folder in a
 * set is a loop that is already chopped: its .wav files, in name order, are
 * the slices. bass/ holds one-shots the bass channel can play pitched. */
#pragma once
#include <stdint.h>

#define MAX_SLICES 64
#define MAX_BASS 32
#define NPEAK 256
#define MAX_SETS 64
#define NREC 4             /* recordings REC1..REC4, one for each break channel */
#define MAX_SET_BANKS 32   /* a set's own breaks */
#define MAX_BANKS (MAX_SET_BANKS + NREC) /* and room kept for the recordings, however full the set */
#define REC_MAX_SECS 40.f  /* the longest: 8 bars at 48 BPM */
#define SET_NAME 40
#define CURATED_SET "DIRT"  /* the curated breaks, fetched by tools/fetch_samples.sh */
#define LOOSE_SET "BREAKS"  /* the .wav files straight in breaks/ */
#define SAMPLE_SET "SAMPLES" /* the sets made for sampling into: SAMPLES1, SAMPLES2 ... */
#define SET_MARK ".sampleset" /* in a set made here: listed and loaded while still empty */
#define SET_MARK_TEXT "Columbia Street: a set for sampling into (listed while empty)\n"
#define EMPTY_BANK "EMPTY"  /* an empty set's silent stand-in, until the first recording takes its place */

/* how a bank is cut: at its hits (onsets, on the 16th grid when its tempo is
 * known), evenly every 16th, 8th or beat; or pre-chopped (a folder: its files) */
enum { CHOP_HITS, CHOP_16, CHOP_8, CHOP_4, NCHOP, CHOP_CUT = 255 };
const char *chop_name(int style);

/* what a slice starts with, guessed from its spectrum (for the generator) */
enum { TAG_KICK = 1, TAG_SNARE = 2, TAG_HAT = 4 };

typedef struct {
    char name[8];
    float *data;   /* mono, at the engine rate */
    int len;
    float bpm;     /* native tempo */
    int steps;     /* 16th notes the loop spans */
    int nslices;
    int start[MAX_SLICES + 1]; /* sample offsets; start[nslices] == len */
    float at[MAX_SLICES];      /* each slice's position in 16ths */
    uint8_t tag[MAX_SLICES];
    uint8_t kick[MAX_SLICES], snare[MAX_SLICES]; /* how much of each its start is, 0-100 of the most in this break (see bank_groove) */
    float peak[NPEAK];         /* overview for the waveform display */
    uint8_t chop;              /* CHOP_* */
    uint8_t timed;             /* the tempo is known (its name, or recorded in time) */
} Bank;

typedef struct {
    char name[8];
    float *data;
    int len;
    float root_hz; /* detected pitch, 0 if none was found */
} BassSample;

extern Bank banks[MAX_BANKS];
extern int nbanks;
extern BassSample bass_smp[MAX_BASS];
extern int nbass;

void breaks_set_rate(int sample_rate);

/* the sets in root (breaks/), in name order with BREAKS first; tidies away the
 * old copies of the curated breaks an update leaves outside DIRT/ */
int breaks_scan_sets(const char *root);
int breaks_nsets(void);
const char *breaks_set_name(int i);
int breaks_find_set(const char *name); /* -1 if there is none */
int breaks_set_current(void);          /* the set in banks[], or -1 */
/* the file that remembers the set picked last (breakset.txt); none by default */
void breaks_set_choice_file(const char *path);
int breaks_load_set(int i);  /* at start-up, nothing playing yet: into banks[] */
int breaks_load_chosen(void); /* the one remembered, else DIRT, else the first */
/* a new empty set to sample into, breaks/SAMPLESn (the first n free): made, the
 * sets scanned again; its index, or -1 (name set to it either way) */
int breaks_new_set(char *name, int n);
/* the set in banks[]: how many breaks of its own (not the recordings, not the
 * stand-in), and whether a recording can go in as one more (not DIRT, not full) */
int breaks_set_count(void);
int breaks_set_takes_more(void);
/* a recording added to the set in banks[]: its label (S01, S02 ... the first
 * free) and its file in the set's folder (S01_<bars>BAR.wav in time, the tempo
 * exact from the length; S01.wav free). 0 when the set can't take it */
int breaks_set_add_name(char *path, int n, char *label, int bars);

/* naming and moving a break (the CHOP stop's A: the name pop-up). breaks_bank_file: where bank i came from (what 1:
 * RECn's file in rec/, 2 the set's file or pre-chopped folder); 0 for none. breaks_bank_move: its file (or folder)
 * renamed <name><what followed its first '_'> (its bars, tempo or cut kept) and moved into the set folder `to`, a
 * set's (not DIRT) or a new one made for sampling into; label set to the label it has now (the caller puts it on the
 * bank, under the audio lock). 0 with err set (DIRT's own breaks stay; a name taken there) */
int breaks_bank_file(int i, char *path, int n, int *what);
int breaks_bank_move(int i, const char *name, const char *to, char *label, char *err, int en);
int breaks_set_is_curated(int i);

/* switching while the music plays: start loading set i on a thread (0 if one
 * is loading already); once the state is READY, commit swaps it into banks[]
 * with the audio locked (1; -1 if nothing in it loaded, and banks[] is
 * untouched), and cleanup, unlocked, frees the old samples and remembers the
 * set */
enum { SWITCH_IDLE, SWITCH_LOADING, SWITCH_READY };
int breaks_switch_start(int i);
int breaks_switch_state(void);
int breaks_switch_target(void); /* the set loading, or -1 */
int breaks_switch_commit(void);
void breaks_switch_cleanup(void);

int bass_load_dir(const char *dir);
void breaks_fallback(void);            /* a small drum-machine bank when no samples are installed */
void breaks_free(void);

int bank_slice_at(const Bank *b, double step); /* the slice sounding at a grid position */
int bank_slice_exact(const Bank *b, double step); /* a slice starts on this step */
int bank_slice_end(const Bank *b, int i);      /* GRID end of slice i */
int bank_find_tag(const Bank *b, int tag, int nth); /* nth slice with the tag, or -1 */
int bank_count_tag(const Bank *b, int tag);

/* two bars of what a loop plays, from its bar on (round at its end), for the generator: on each 16th how much of a
 * kick, of a snare, and of any hit at all lands there, 0-1 of the most in the break */
typedef struct {
    float kick[32], snare[32], hit[32];
} Groove;
void bank_groove(const Bank *b, int bar, Groove *g);

/* a loop into a bank (its data taken, brought to the same peak as the rest,
 * cut at its hits); exposed for the sampler and the test harness */
int bank_from_loop(Bank *b, const char *name, float *data, int len, float bpm);
/* cut a loop again (CHOP_*), from its data, which is left as it is: the slices,
 * their places and tags. 0 for a pre-chopped bank (or no such style) */
int bank_chop(Bank *b, int style);

/* recordings (the sampler's, rec/ in the app folder): loaded after the set
 * at start-up and with every set switched in, so a song finds them by name.
 * RECn_<bars>BAR[_<chop>].wav: recorded in time, its tempo exact from its
 * length; RECn.wav: free */
void breaks_set_rec_dir(const char *dir);
int breaks_rec_file(char *out, int n, const char *dir, int k, int bars, int chop); /* the name for one */
