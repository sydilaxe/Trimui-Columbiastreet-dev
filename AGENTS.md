# AGENTS.md

Columbia Street is a five-channel jungle sequencer for the TrimUI Brick, Brick Hammer and Brick Pro
running MustardOS (Allwinner A133P: four Cortex-A53 cores, 1 GB, a 1024x768 screen), ported from the
Miyoo Mini Plus version (sydilaxe/Miyoo-ColumbiaStreet-dev) the way Jaffedrone was
(sydilaxe/Trimui-Jaffedrone-dev). Four break channels play slices of sampled breaks and one bass
channel, each sequenced by three Euclidean cells (HIT, ROLL, ALT).

`make` cross-compiles two builds with zig (aarch64, glibc 2.28) against the device's SDL2:
`build/brick/columbia` and `build/brickpro/columbia` (`-DCS_BRICKPRO` adds the analog sticks and
makes the updater fetch the Brick Pro's packages), and fetches the curated samples. `make package` zips
both as MustardOS application archives, the only packages built
(`ColumbiaStreet-mustardos-brick.muxapp` and `-brickpro.muxapp`: the binaries in `Columbia Street/`, plus
`dist/mustardos/mux_launch.sh`, `wake_screen.sh` (run through `CS_SCREEN_WAKE` once the window is
up, as the screen can stay dark on MustardOS until a sleep and wake) and the list glyph). The
samples load on a thread while the loading screen keeps being presented. `make test` renders screenshots and audio on the host into
`build/test` and prints the engine checks. Without zig on the path, `pip install ziglang==0.14.1`.

`mux_launch.sh` holds MustardOS's idle off while the app is open (its Idle Mute would stop the sound two
minutes after the last press): `idle_inhibit` re-set every 2 s and `caffeine`, given back on exit. The block
is the same in Jaffedrone, Columbia Street, HI5, RadioScan and Conduit; keep the copies the same.

The platform layer is `src/main_trimui.c` (SDL2: video scaled 1.6x from the 640x480 pages, the
buttons of MustardOS's "muOS-Keys" controller (the Brick's or the Brick Pro's numbering, found at run time), the
sticks) and `src/midi.c` (the notes, CCs and the SONG page's MIDI setting). Audio, MIDI I/O, the clock
and the Brick link are `lib/brickio`, a copy of sydilaxe/Brickio-dev's `src/` at the commit in
`lib/brickio/BRICKIO_VERSION`: update it with Brickio-dev's `tools/brickio-sync.sh`, never by editing it here
(a change belongs in brickio, where Conduit and TrimFX get it too). The sound goes through brickio's
`usbaudio` (`bio_process`, holding `bio_mx`: a USB interface straight through ALSA, DUPLEX on one interface
both ways, the speaker through SDL otherwise); `CS_AUDIO_PATH=sdl` keeps the old SDL path (`audio_cb`):
keep both working. From brickio 0.7.2 the app takes every channel (`bio_process_mc`) and routes it itself with
`src/route.c` on brickio's routing page (`uaroute`: lanes BREAK 1-4, BASS and REVERB, presets MIX ONLY, STEMS,
STEMS ONLY, TWO OUTS and FOUR OUTS (a stereo interface to each pair: brickio's OUTPUT 2 to 4), kept in `routing.txt`; the first one's `multichannel` / `dest` / `leave_mix` / `rec_in` read in once).
The main thread publishes the routing (`route_publish`, a `UarBox`) and the pop-up's pairs (`route_follow`); the
callback follows it (`uar_follow`, a 10 ms dip) and resolves a plan for the interface each call. MIX ONLY (the
default) is the mix on the pop-up's OUT CH and each sampler on MAIN IN (its IN CH), exactly as brickio did; a lane
on an output of its own gets its stem (`engine_render_mc`), and IN MAIN MIX NO takes it out of the mix (`route_leave`),
the reverb's return one more lane (`V_VERB`: leaving the mix, it keeps the sends of the sources out of it). The pop-up's ROUTING row opens the page (`uap_set_rows`, `uar_row_*`). The routed input also goes to the engine (`engine_input`, before
each block in `render`): each break channel its own (`engine_input_mc`, its lane's IN), and a break channel's MIX > IN (`Song.in_mode`:
OFF / THRU / GATED / CHOP / DUCK / RING / GMIX, kept with the slots in `Song.slot_in`; `Song.in_trim`) plays it through the
channel: GATED as live heads (`Head.in` HEAD_LIVE) opened by the hits, CHOP as heads reading each channel's
input ring (HEAD_RING, the bar before, lined up by `engine_set_input_latency`), DUCK dipping it by the slice
heads' gain, GMIX opening it by the same, RING multiplying the slices by it (all in `brk_sound`); a new one goes at the enum's
end, and moves CC 117's ranges. The sampler's SRC_CHAN records `engine_chan_out`. With IN off nothing changes (session.wav). With a USB interface the Wi-Fi sync is held off
(`wifi_sync_hold`) and Wi-Fi turned off in audio mode (`wifi_follow`) unless `CS_WIFI=1`. The engine makes 16-bit stereo on both. MIDI is brickio's reader and its musical clock
wired by `mclockio` (`mclock` follows, leads and passes on the clock over MIDI and the link; a 1 ms
real-time clock thread); the clock, the link and the sampler's input are all timed to the heard sound
from brickio's latency for the open interface (`bio_latency`). `make test` checks the link's descriptors,
the leader's search against a stand-in sysfs, and how tightly a follower holds the leader's position, and
brickio's own tests check the rest (`make test` there). Wi-Fi sync is brickio's `sync` (HI5S, the same packets
as the Miyoo version's and the other apps'), on the engine through `wifi_clock()` in `src/midi.c`. The engine
and the pages are shared with the Miyoo version; keep the engine the same sound as there (with the sticks at rest,
`build/test/session.wav` matches the Miyoo harness's sample for sample).

The sampler (`src/sampler.c`, the CHOP page's SAMPLE stop, and its CHOP stop to cut a break again live) is
new on the TrimUI, one for each break channel (its own source, its own input: its lane's IN on the routing page, MAIN IN by
default, taken per channel by `route_in`; armed together, several start on the same bar line, and the ones
that finish together are cut one after the other): it records the input or the output into a break channel in time (from the next bar line,
exactly its bars long, the input lined up by the round trip), cuts it on a thread of its own and swaps it
in as RECn under the audio lock (`engine_bank_replaced`), and keeps it in `rec/`, loaded after every set
(`breaks_set_rec_dir`). The LINK source is a leading Brick's sound (Jaffedrone sends it) over the Brick link's
data channel beside the clock link (`link_follow_data`, brickio's `blinkauto`, in `src/midi.c`), each block
with the sender's position, so it starts on the sender's bar line. `make test` records all three sources
(the input 1234 frames late, the link 2345 frames on the way) and checks they start on the bar line to the
sample, and three channels at once from two input pairs and the output (`sampler together`). `rec/`, `bounce/` and `audio.txt` are the user's: the updater never writes them (`keep_users`). In a set that isn't DIRT
and has room (its own 32: `MAX_SET_BANKS`; `MAX_BANKS` keeps four more for REC1-REC4), a recording is one more
break of the set's (S01, S02..., `breaks_set_add_name`), written into its folder as `Snn_<bars>BAR.wav`; the
SET stop's + NEW SET makes an empty one (`breaks_new_set`: `breaks/SAMPLESn` with a `.sampleset` mark, listed and
loaded while empty, with a silent EMPTY bank the first recording replaces). The CHOP stop's B + A opens brickio's name
pop-up (`namepop`, drawn and fed by `src/ui_chop.c`, `ui_modal()` while it is up): the channel's break, a recording in `rec/`
or a break of a user set (not DIRT), renamed and moved into a set folder or a new one (`breaks_bank_file`,
`breaks_bank_move`, keeping what followed the old name's first `_`); `make test` checks it (`name pop-up`).

The SONG page is two views the cursor goes between by itself (`SG_*` in `src/ui.h`): ARRANGE, what is played, and SETUP, a
setting to a row. A new setting goes in SETUP or a pop-up unless it is reached for while playing; an empty slot is an outline.

The mute scenes (M1, M2: the mixer's mutes and solos, saved in the song after the v0.3 fields;
F1 / F2, or R2 + L1 / R1 where there are no function buttons) live in `src/ui.c` and are new on the
TrimUI; the Miyoo version doesn't have them yet, so its loader rejects a song saved here (this one
loads either). `src/leds.c` drives the Brick's and Brick Pro's LEDs (`/sys/class/led_anim`, as
NextUI does) from its own thread and puts the user's LED settings back at quit; `make test` checks
it against a stand-in folder.

Samples are never committed: `tools/fetch_samples.sh` fetches them from Dirt-Samples at a pinned
commit into `dist/ColumbiaStreet/breaks/DIRT` and `bass` (both gitignored apart from their
README.txt). The breaks are real recordings sliced at load time (`src/breaks.c`), not
synthesised. They come in sets, one loaded at a time: each folder in `breaks/` is a set (loose
`.wav` files there make the set BREAKS), and inside a set a `.wav` is a loop and a folder a
pre-chopped break. The CHOP page's SET stop (up from BREAK) loads another on a thread and swaps it
in under the audio lock (`engine_banks_changed`); the pick is kept in `breakset.txt`. A song saves
its set's name (`Song.break_set`, after the v0.6 fields); opening one with another set loads that
set first and the song after it (`song_open` in `src/ui_song.c`), and start-up opens `columbia.sav`'s
set. Sets are new on the TrimUI, like the mute scenes.

The break channels' ATTACK, RELEASE and GATE (`B_ATK`, `B_REL`, `B_GATE`, new on the TrimUI) widened
`Pattern` from v0.12 (`NP` 16, was `NP_V11` 13), so song files were `"CST2"`: `song_read` widens a `"CST1"`
song's patterns (`song_upgrade`, the new params 0, which is off) and the older-version checks then work
on the size it has in this layout; the tests write old songs with `write_v1`. All three at 0 keep the
engine sample for sample as before (`head_env` only runs when one is set).

v0.13 (`"CST3"`, new on the TrimUI) added to `Pattern` the accent cells and their depth (`acc`, `acc_depth`), each
cell's chance (`skip`, the % skipped) and the bass's own riff (`riff`, `riff_n`, played as RIFF USER, `RIFF_REST` a rest),
and to `Song` after `slot_in` the chain (`chain_on`, `chain_n`, `chain_slot`, `chain_bars`), the fill's length and style
(`fill_len`, `fill_style`) and the MIDI notes out (`notes_out`, the device's, like the clock-out settings: a song switching in
keeps it). `song_upgrade(in, n, s, from)` widens CST1 and CST2 patterns, the new fields 0, which is off; the tests write
old songs with `write_old` (`write_v1` for CST1). With them off the engine is sample for sample as before (session.wav,
fill.wav, remix.wav, jumpbeat.wav). The notes out go from the audio thread through a queue (`engine_take_note_out`) to
`midi_notes_step` in `src/midi.c`, sent from a 1 ms thread when the sound is heard (`aclock_position`). Settings you set once
for your gear live in pop-ups rather than on the pages, and so do the deeper settings: the SONG page's pop-ups
(`songpop_*` in `src/ui_song.c`): MIDI (the notes out and the clock out), FILL and REMIX (each its style, then that
style's own settings, listed by `pop_list`). Keep the pages to what is played with. v0.14 added the remix's styles
(`remix_style`, RST_FUNK as before, RST_CHOPS, RST_HALF) and each style's settings after it in `Song` (`fill_shape` ..
`remix_half_bass`), every one 0 as before, so a CST3 song saved before them loads the same; `make test` checks them
(`remix styles`, `fill and remix pop-ups`, which also checks the CCs 3, 9, 75-82 and 119).

v0.15 appended to `Song` each chain entry's ending (`chain_end`, CHAIN_END_FILL / REMIX armed in the entry's last bar by
`chain_end_bar`) and the new styles' settings (fill ROLL-UP and TAPE: `fill_roll_rate`, `fill_roll_kick`, `fill_tape`;
remix DUB, SWAP and REVERSE: `remix_echoes`, `remix_space`, `remix_swap`, `remix_rev`), all 0 as before; the styles'
names and colours (`fill_style_rgb`, also the LEDs' while one plays) are in `src/engine.c`, and the CC 82 / 119 ranges
follow the counts. Undo and redo (`src/ui_undo.c`) keep the bytes of `song` each press changed (`undo_begin` /
`undo_end` around every action, the mutes and solos left out), R2 + SELECT / R2 + START; an edit of a pattern that has
switched since (`live.pat_gen`) leaves `song.pat` alone. Mutate (`pattern_mutate`, L2 + SELECT, CC 83), copy and paste
of a channel (B + L1, B + R1, `src/ui_pattern.c`), the riff from MIDI channel 5 on the riff stop (`midi_take_note`,
`ui_midi_note`) and the bounce (`engine_bounce`, frame-exact from a bar line; `src/bounce.c` writes `bounce/BOUNCEnnn.wav`
on a thread, and with B + A the stems to `bounce/BOUNCEnnn/`) are checked by `make test` (`undo`, `chain endings`, `more styles`, `mutate`, `riff from keys`,
`copy and paste`, `bounce`).

v0.16 (`"CST4"`) appended to `Pattern` the step sequencer, a lane (channel) at a time: `step_seq[NV]` and each cell's
steps (`step_mask[NV][NROW + 1]`, `ROW_ACC` the ACC cell's). Every hit the engine plays goes through `cell_hit` (Euclid or
the steps); a step cell's `hits` and `on` follow its steps (`cell_step_sync`), so the rest of the engine reads them as
before. `pattern_set_step` switches a lane (to steps keeping the sound, the rotation baked into the steps). The editing is
the PATTERN page's SEQUENCER pop-up (B + START, `steppop_*` in `src/ui_pattern.c`); its R1 taps the step nearest the
position heard (`ui_heard`: `aclock_position`, else `engine_position`) in while it plays, L1 held erases as it passes
(`steppop_tick`), and SELECT picks what X / Y change on the HIT row: its length or the step's locks, appended to `Pattern`
(`lock[v][bit]`, a `StepLock`: `slice`, `pitch` from `LOCK_PITCH0`, `skip`, `cond` (`COND_*`, `cond_ok`: the lane's pass,
the fill), `roll` and `alt` (`LOCK_OFF` none there, above it a count or an action)), which the engine reads in `play_step`
(`lock_at`: the condition and the chance there, the rest through `lk_slice` / `lk_pitch` / `lk_roll` / `lk_alt` into
`brk_trigger` / `bass_trigger`). B + START opens STEPS first (`src/ui_steps.c`): every
channel's HIT row on brickio's step editor (`stepedit`), which works on copies (`fill` from the pattern, `take` back into it);
the pattern keeps its own shape and the engine knows nothing of it. B + START there goes to the SEQUENCER. The PADS pop-up (L2 + R1, `src/ui_pads.c`) plays a channel live and, with REC on, records
its hits and the MIDI notes in (`midi_take_note` now carries channels 1-5; `ui_rec_note`) into the steps with their slice
or note locked; R2 tapped sets REPEAT, a held pad repeating on the grid from the engine (`engine_pad_repeat`, `rep_step` in
`fire_step`), recorded by `padpop_tick`. Each chain
entry's tempo (`Song.chain_bpm`, `chain_ramp`: a jump or a glide over its first bar, `chain_tempo` / `glide_step`) is set
in its pop-up on the SONG page (B + START, `POP_CHAIN`). The pop-ups draw with `pop_frame` and `ui_field` (`src/ui.c`), and
R2 + SELECT / START undo and redo in them as on the pages. With no step lanes, locks or chain tempos the sound is as before;
`make test` checks them (`step locks`, `step conditions`).

v0.17 appended to `Song` each chain entry's mute scene (`chain_scene`, put on by `chain_bar`; `ui_tick` shows it as on)
and each break channel's choke group (`choke`, the MIX page's CHOKE: `brk_play_ex` lets go of the others in its group);
both 0, none, as before. CHAIN REC (B + A on the SONG page's CHAIN, `engine_chain_rec`) records the slots loaded
(`cr_slot_loaded`, from `fire_step`'s switch) and the scenes switched (`engine_chain_rec_scene`, from `scene_toggle`) into
entries kept aside (`cr_*`) and written as the chain when it ends (`cr_finish`), so the press that ends it is one edit to
undo. The SEQUENCER pop-up copies a HIT step's locks (B + L1) and pastes them (B + R1; again, on every step set).
`make test` checks them (`chain rec`). `song_upgrade(..., 3)` widens a CST3
song's patterns (`PATTERN_V13_SIZE`), every lane Euclidean; `write_old(..., 3)` writes one in the tests (`step sequencer`).

v0.9.0 was released with `"CST4"`: the steps, but not the locks, and `Song` ending at `chain_end` and the styles' settings.
The locks (`Pattern.lock`) and what followed in `Song` (`chain_bpm` on) came after it, so songs are `"CST5"`:
`song_upgrade(..., 4)` widens a v0.9.0 song's patterns (`PATTERN_V16_SIZE`, the size the struct was), the locks and the
fields after it 0; `write_old(path, path, offsetof(Song, chain_bpm), 4)` writes one in the tests (`step sequencer`, "a
v0.9.0 (CST4) song"). Once a format is in a release, a field added to `Pattern` (not only at `Song`'s end) needs a new
magic and an upgrade from the released one.

v0.18 added the PERFORM page (`src/ui_perform.c`, `PAGE_PERFORM`, the first page and the one the app opens on): the
d-pad and A mute the channels (`perform_button`: tapped a toggle, held `HOLD_MS` only while held; `engine_perf_mute`,
on the next beat with `Song.perf_beat` through `live.mute_due`), X / Y the ENERGY (`live.energy`, never saved: `energy_flags`
and `energy_ghost` in `play_step`, the bus's drive and the sweep's floor; at 0 none of it runs), B + the same buttons the
slots, the JOURNEY (`engine_journey`, `journey_bar` at each bar line: `jr_prepare` makes the next pattern a bar early,
WHOLE / BLEND / SPLICE from the slots by `chan_copy`, and arms the fill picked by `jr_fill_style`; the chain waits while it
plays, CHAIN order plays its entries) and the ANCHOR (`engine_anchor_drop` / `engine_anchor_back`, an `Anchor` put back at
the bar line, `away` to go out again). Its settings are appended to `Song` (`jr_bars` .. `perf_beat`, 0 the defaults), set
in its JOURNEY pop-up (B + START). L1 + R1 together (`page_turn`) flip between PERFORM and the page edited last
(`edit_page`), the channel with it (`perf_v`, `chan_of` / `chan_to`). CCs 92-95 play them. The slices' MODEs gained BACK,
BOUNCE, SHUF (`BrkCh.deck`), BEAT and KIT (by the slices' tags), after the four there were. The scripted session (the
Miyoo harness's) starts on PATTERN (`ui_set_page`); `make test` checks the rest (`perform`, `energy`, `anchor and
journey`, `sample modes`).

The lanes' rates (`"CST7"`): `Pattern.rate[NV]`, 0 a 16th a step, so with all at 0 the engine is sample for sample what it was.
Time inside the engine is in twelfths of a 16th, which every rate's steps fall on: `lane_begins` / `lane_floor` give a lane's own
step, `lane_flags` what it plays (`groove_flags` on a 16th), and `lane_pos` / `lane_now` / `lane_hit_in` are the screens' (never
`live.step`). `play_step` plays the 16ths; the steps between them come from `sub_plan` / `sub_play`, due at song positions, with
the same fill and remix (`step_plan`) and `hit_sub` set. `song_upgrade` from 6 brings an older song's patterns up
(`PATTERN_V21_SIZE`). `build/cs_test DIR APP --rate` runs its check alone.

v0.19 (`"CST6"`) widened the channels' params again (`NP` 24, was `NP_V18` 16; the bass's own `NBASS_P` 16, was 12): FIT
STRETCH and its GRAIN (`Head.stretch`: two crossfading grains read at the slice's own pitch while `pos` keeps the song's time;
SMOOTH places each where it best matches the one before, `grain_match`; no grain reads past the slice), RESO, the filter's
envelope (`BrkCh.env`, started by every hit in `brk_play_ex`) and the LFO (`lfo_at`, from the song's position, so a bar plays the
same each time), applied every `MOD_N` samples by `brk_mod` and `bass_mod`. `song_upgrade` gives an older song the new params'
defaults (not all 0: `ParamDef.def`). With them at their defaults the sound is as before; `make test` checks them
(`stretch`, `filter and LFO`) and writes `stretch.wav` to listen to.

MOTION (`"CST8"`: `Pattern.mv`, two `Mover`s a channel at the pattern's end; `src/motion.c` the shapes and rates, HI5's; the
`move_*` in `src/engine.c`; `src/ui_motion.c` its pop-up) is off with no target, and the engine is then sample for sample what it was.
It never writes to a channel's settings: a hit reads them through `hit_params`, and every `MOD_N` samples `move_setup` works out
`brk_setup` / `bass_setup` again from `mv_f`, the settings between whole numbers. Code that plays a hit takes its params from `hit_params`, not from
`song.pat.param`. What it may move is `move_target_ok`. A field added to `Pattern` later goes after `mv` and needs a new magic and a
size like `PATTERN_V22_SIZE`. `make test`: `motion`; `build/cs_test DIR APP --motion` runs its checks alone.

The talking bass took six of the bass's spare params (`NBASS_P` 22, was 16, and 23 with DETUNE; no new song layout: they were 0 in every CST6 song
and 0 is off, VOWEL doing nothing without FORMANT, so keep it so): OSC 2 (a second `bass_osc`), FORMANT, VOWEL and TALK
(`bass_mouth`: two band-passes round a low-pass), SHAPE, DETUNE (`osc2_mult`, counted from the fixed detune there was, so 0 sounds as before, and shown as the cents it comes to) and STEPS (`bass_rate`: the wobble's rate by the beat, each a whole
number of cycles a beat). A new synth wave would move the bass samples' numbers after it. The page lays the params out
by `bass_order` (`src/ui_bass.c`), as CHOP does; the params' own order is the CCs'. `make test`: `talking bass`.

The buttons follow one grammar on every page and pop-up (README's "The buttons"; `ui_button` / `action` in `src/ui.c`):
the d-pad picks, X / Y change, A does, B tapped mutes the channel you're on (`b_tap`, on B's release when nothing used
it as the shift: `b_used`; in a pop-up it closes it, `pop_route`), B + X / Y the second setting or big steps, B + d-pad
the shape, B + A keeps (`pattern_keep`, the slot or song saved, CHAIN REC, the anchor, `chop_pop`'s name pop-up),
B + L1 / R1 copy / paste (`chan_copy_here` / `chan_paste_here`, the SEQUENCER's step locks), B + SELECT a new rhythm
for the cell (`pattern_roll`), B + START the pop-up of what's picked (`song_pop`, `chop_pop`), R2 + Y clears. A new
control should fit it; each page's hint shows its B layer while B is held, and `make test` checks every hint fits
(`button grammar`, `ui_hint`).

RANGE goes past 16, to the break's slices and then `RANGE_ALL` (`brk_range`, `brk_in_play`, `range_stops` in
`src/engine.c`): up to 16 it is as it always was, sample for sample, and a pattern keeps the setting when a shorter break
is loaded. The page, the MIDI knob and the highlights on the waveform all go through those functions.

The LEDs cue what's coming (`src/leds.c`): `engine_change_in` gives the 16ths until the next change of pattern lands
(a slot or song queued, the chain's next entry, the journey's next, the anchor), and the last bar before it counts
down in green; `live.pat_gen` moving flashes white as it lands; `live.energy` tints the beats. `make test` checks them
(`leds cues`, `leds frame countdown`).

Each release attaches a PDF manual, `ColumbiaStreet-manual.pdf`: `tools/manual.py` prints README.md (up to Building)
and `docs/MIDI.md` with the screens `make test` renders (its `PAGES`, `SECTION_SHOTS` and `POPUPS` name them) through
headless Chrome, as the tag's version; CI makes it on every run (`make manual` here). Keep the README right and the manual
follows; a new pop-up's screen goes in `POPUPS`.

When you change a control or a screen, update the README's Controls section (and the Brick Pro
table for the sticks) and the footer hints (each page's `<page>_hint` in `src/ui_<page>.c`). When you change the engine, run `make
test` and keep its checks passing (CI greps for them in `.github/workflows/build.yml`).

The app updates itself from the latest GitHub release of this repo (brickio's `appupdate`; `src/update.c` says which
release and which files are the player's; HTTPS through Mbed TLS, fetched at a pinned release like the samples; the CA certificates `dist/ColumbiaStreet/cacert.pem`
compiled in as `build/cacert.h` by `tools/mkcacert.py`, and HTTPS refuses to connect without them): each build fetches its own
`.muxapp` (`ColumbiaStreet-mustardos-brick.muxapp` or `-brickpro.muxapp`). Only MustardOS is
built for: no TrimUI OS or Knulli packages. Releases take their version from the tag (CI
builds with `make VERSION=<tag without v>`, compiled in as `CS_VERSION`); `CS_VERSION` in
`src/engine.h` is the default for plain builds, and must be the tag's version before a release, as must the
README's **Latest release** line (CI checks). When you change the updater or the package
layout, run `make update-test`.

SELECT's new beat (`pattern_generate`, `new_beat` in `src/ui.c`) is made as `Song.beat` says (`BeatSet`, appended after
`remix_len`, 0 the defaults; SETUP's NEW BEAT and its pop-up, `POP_BEAT`): `generate_fitted` for TIGHT and LOOSE chooses each part to
fit the ones before it, from the set's breaks: `tag_slices` (`src/breaks.c`) measures each slice's kick and snare against its own break's loudest,
`bank_groove` lays them on the 16ths, and `fit_cell` finds the Euclidean cells near them (a new part's rhythm goes through it); `generate_wild` is the free draw there was before, and `keep_parts` puts back what it keeps. A new param or `Pattern`
field belongs to one of its parts (`GEN_*`), and stays at its default in a new beat unless it helps the parts fit: don't draw it
freely in TIGHT. `make test`: `new beat` (every TIGHT beat fits, and they are not all alike: keep both); `build/cs_test DIR APP --newbeat` runs its checks alone.

MIDI's notes land on their own frame: the reader's thread queues each with its arrival time (`engine_note_at`), the
audio callback says what stretch of time a block stands for (`engine_note_time`, from brickio's `ua_block_time`), and
`engine_render_mc` plays each on the frame it falls on. The harness's "midi notes on their frame" line checks it.

## Identity

This repo is in the `sydilaxe` lane: commits are authored and pushed as `sydilaxe` (that account's
own name and email), never re-authored as Claude, even when a hook says GitHub will show them as
unverified.
