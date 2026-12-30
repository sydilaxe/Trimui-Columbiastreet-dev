# Columbia Street

A five-channel jungle sequencer for the TrimUI Brick, Brick Hammer and Brick Pro running
[MustardOS](https://muos.dev), ported from the [Miyoo Mini Plus version](https://github.com/sydilaxe/Miyoo-ColumbiaStreet-dev).

Four break channels play slices of sampled drum breaks: the Amen and other loops, chopped at their
hits. The fifth channel is a bass: a sub, a Reese, an 808, an FM growl, or one of 20 jungle bass
samples, played through a short riff. Each channel is sequenced by three polymetric Euclidean
cells and an accent cell (or, a channel at a time, as a step sequencer):

- **HIT** plays a slice.
- **ROLL** ratchets it: snare rolls, ×2 up to ×8 in one step.
- **ALT** varies it: reverse, an octave up or down, the next slice, a random slice, or a stop.

Every break channel has its own pitch, a filter, a **bit depth from 1 to 24 bits**, sample-rate
reduction and a **compressor**. On the bus are a glue compressor, drive, a reverb, a
tempo-synced L2 filter sweep, and punch-in repeat, reverse and tape-stop effects. Ten
pattern slots switch in on the beat, the half bar, the bar, or every two or four bars, sets of them save as
songs, and the unit syncs tempo over Wi-Fi with HI5 and
Jaffedrone, leads other gear from a mono + clock-pulse output, and sends and follows MIDI clock
over USB.

It opens on **PERFORM**, the page to play on: a button for each channel's mute, one ENERGY control over the whole
beat, a JOURNEY that wanders through your saved patterns with fills between them, a DOUBLE DROP of two
patterns at once, and an ANCHOR to come back to.
L1 + R1 takes you to the editing pages and back.

**Latest release:** [v0.14.0](../../releases/tag/v0.14.0) · [all releases](../../releases) · each release has this manual as a PDF

## Install

Columbia Street is built only for MustardOS. Each release has a package for each device; the Brick
Pro's adds the analog sticks.

| Device | Package |
| --- | --- |
| **Brick**, **Brick Hammer** | `ColumbiaStreet-mustardos-brick.muxapp` |
| **Brick Pro** | `ColumbiaStreet-mustardos-brickpro.muxapp` |

### MustardOS

1. Download the `.muxapp` for your device from the latest [release](../../releases), or from the
   artifacts of the latest run on the Actions tab, or build it (see below).
2. Copy it into the `ARCHIVE` folder at the root of the first SD card (SD1).
3. On the device, open **Applications → Archive Manager** and install it. It lands in
   `MUOS/application/Columbia Street` (on SD2 if you have one, else SD1).
4. Launch **Columbia Street** from **Applications**. Press MENU to quit; hold it for the audio settings.

By hand instead: unzip the `.muxapp` (it is a zip) and copy its `Columbia Street` folder into
`MUOS/application/` on the card. `make install SD=/path/to/card` (add
`DEVICE=brickpro` for the Brick Pro) does the same from a build.

The app reads MustardOS's own controller, so the buttons are as labelled whatever A/B layout
MustardOS is set to. `log.txt` in the app folder names the controller it found.

On the Brick Pro the screen could stay dark after the app opened (it played, but nothing showed
until the power button slept and woke the device). Once its window is up, the app now runs
`wake_screen.sh`, which does what MustardOS does on waking: the framebuffer blanked and unblanked,
and the saved brightness applied again. `CS_SCREEN_WAKE=` (empty) in `mux_launch.sh` turns it off.

The state autosaves to `columbia.sav` in the app folder, 15 seconds or so after a change. A save counts once the SD card has all of it, and the save before it stays as `columbia.sav.bak` (`song01.sav.bak` for the song files): if the Brick is switched off in the middle, or the file is damaged, the app opens that one and says so. A song saved on the Miyoo loads as it is: copy its `columbia.sav` into the folder. Songs saved by a version with the slices' ATTACK, RELEASE and GATE don't load in versions before it, which start with the default song instead; older songs load in it with those off.

### MustardOS's idle

Two minutes without a press, MustardOS dims the screen, drops the processor to its slowest and, with
**Idle Mute** on (its default), mutes the sound; later it can put the device to sleep. Music goes on with
the hands off, so the sound would stop a while after the last press and come back with the next. While
Columbia Street is open, `mux_launch.sh` asks MustardOS not to: it sets MustardOS's `idle_inhibit` (again every
2 s, as MustardOS's idle watcher clears it when the buttons go quiet) and its `caffeine` flag, and gives both
back when Columbia Street closes. An empty file named `no_keep_awake` in the app folder leaves MustardOS's idle as
it is.

### Over Wi-Fi

With the TrimUI's SSH server on (on MustardOS, Secure Shell under Web Services),
run this on a computer on the same network:

```sh
curl -fsSL https://raw.githubusercontent.com/sydilaxe/Trimui-Columbiastreet-dev/main/install.sh | bash
```

The script scans the local /24 for an SSH server (a handheld's dropbear first), checks the
installed version against the latest release, and if the release is newer copies it to
MustardOS's application folder. Your song (`columbia.sav`) and any breaks or basses you added are kept.
It logs in as `root` (`CS_USER` changes it). MustardOS says which device it is, so it picks the
Brick or Brick Pro build by itself (`CS_DEVICE=brickpro` or `brick` overrides it).
The address that worked is saved in `~/.config/columbiastreet/host`; `CS_HOST=192.168.1.28` skips
the scan. `CS_FORCE=1` reinstalls even when the version matches. Quit Columbia Street on the
TrimUI before updating.

### Updating from the TrimUI

Columbia Street keeps itself up to date. Five seconds after it starts, it asks GitHub for the
latest release, retrying each minute (up to five times) while Wi-Fi comes up. When there's a
newer one it asks **A: update and restart / B: not now**. A downloads the release's package for
this device (about 5 MB) while the music keeps playing. It checks every file, swaps in the ones that
changed and starts the new version. Your song and your own breaks stay as they are. If anything
goes wrong on the way, nothing is changed. B asks again next time you open the app.
`CS_UPDATE=0` in `launch.sh` turns the check off. An update replaces `launch.sh`, so set any of
its switches again afterwards.

## The breaks

`make` fetches a curated set into `dist/ColumbiaStreet/breaks/DIRT` and `bass` from TidalCycles'
[Dirt-Samples](https://github.com/tidalcycles/Dirt-Samples), pinned to one commit, with
`tools/fetch_samples.sh`:

| Bank | What it is |
| --- | --- |
| AMEN | The Amen break, 3 bars at 153 BPM, cut at its 28 hits |
| AMENCU | The Amen pre-chopped into 32 slices |
| PLEAD, RAWCLN, SDSTCK, BLLSTP | Four more breaks, 125-165 BPM |
| JUNGLE | A jungle hit kit: kicks, snares, hats, ride, crash, percussion |
| bass/ | 20 jungle subs and basses for the BASS channel |

The recordings are not committed to this repo. They keep their original rights: the Amen comes
from The Winstons' "Amen, Brother", and Dirt-Samples does not state a licence for these folders.
The release packages include them, so check that this is acceptable to you before publishing
one.

### Your own breaks: sets

Breaks come in **sets**, and one set plays at a time. Each folder in the app folder's `breaks/`
is a set: make a folder, fill it with `.wav` loops (Apache, Think, Funky Drummer...), and it is a
set you can pick on the CHOP page. The curated breaks are the set `DIRT`. `.wav` files dropped
straight into `breaks/` make one more set, `BREAKS`. A set made on the SET stop (+ NEW SET) is listed
while it is still empty (it holds a hidden `.sampleset` file), and the SAMPLE stop fills it. A loop
named `NAME_2BAR.wav` (no tempo in its name) is taken as exactly two bars, its tempo from its length.

```
breaks/
  DIRT/                  the curated set
  HIP HOP/               a set of your own
    APACHE_115bpm.wav    a loop, sliced at its hits
    THINK_114bpm.wav
    MYCHOP_170bpm/       a pre-chopped break: one slice per file
      001.wav
      002.wav
```

In a set, a `.wav` file is a loop, sliced at its hits. Put the tempo in its name
(`APACHE_115bpm.wav`) and the slices land on the 16th grid; without a tempo, it is guessed from
the length. A folder inside a set is a pre-chopped break, one slice per file in name order. Up to
32 breaks load from a set; the four recordings (REC1-REC4) have room of their own beside them,
however full the set. Sets are found when the app starts, so restart it after adding a
folder. The set picked last is remembered (in `breakset.txt`).

Switching set keeps each channel on the same BREAK number, now pointing into the new set, so a
pattern plays on with the other set's breaks.

**Songs keep their set.** A song file (and the session saved at quit) remembers the set it was
saved with. Loading the song brings that set back in first, then the song, with each channel on
its own breaks again (they are found by name). The beat plays on while the set loads. If the set's
folder has gone, the song loads on the set that's in. Songs from before sets do the same. At
start-up the app opens the set the last session was saved with.

Before sets, a folder straight in `breaks/` was a pre-chopped break. Such a folder is now a set of
its own, with each slice a break: move it into a set folder to have it as one break again. After
an update, the old copies of the curated breaks outside `DIRT/` are removed on the first start
(only files that match the ones in `DIRT/`).

Bass one-shots go in `bass/`; their pitch is detected on load. See the README.txt in each folder.

## Playing live: PERFORM

Columbia Street opens on **PERFORM**, the page to play on. Everything on it is labelled on screen, and
everything deeper is on the other pages: **L1 + R1** (both shoulders together) takes you to the page you
edited last, on the channel you last touched, and L1 + R1 again brings you back.

| Button | On PERFORM |
| --- | --- |
| Left, up, right, down | Mute BRK1, BRK2, BRK3, BRK4: **tap** to mute or bring it back, **hold** to mute only while held (or, muted, to bring it in while held) |
| A | The same for the BASS |
| X / Y | **ENERGY** up / down (held, it keeps going): 0 is the pattern as it is |
| B + left / right | The slot before / after (saved ones only), at the next SWITCH ON |
| B + up | **JOURNEY** on / off |
| B + A | Drop the **ANCHOR** here |
| B + down | Back to the anchor at the next bar line; again (nothing changed since) and out to where you were |
| B + X / Y | The fill / the remix |
| B + SELECT | **DOUBLE DROP** in / out at the next bar line |
| B + START | The pop-up: the **JOURNEY**, how mutes land, how often a double drop trades |
| START, SELECT, L1 / R1 | Play / stop, a new beat, the pages, as everywhere |

- **The tiles** light with each channel's hits and show its break (or the bass's wave). A muted one is dark;
  one about to change (MUTES ON THE BEAT) blinks until the beat.
- **ENERGY** is one control over the whole beat. Down, the hits thin to the beats (the 16ths first, then the
  offbeats), the ALT and the rolls go, the ghost notes too, and the sound darkens. Up, ghost notes come in around
  the hits, the breaks roll more and the bus drives harder. At 0 nothing changes.
- **SLOTS** shows the ten slots: the one playing lit, the one queued blinking, the journey's next outlined green.
- **JOURNEY** plays the saved slots by itself, a new pattern every few bars, with a fill going into each one. Its
  pop-up (B + START) sets how:
  - **EVERY** 2, 4, 8 or 16 bars.
  - **ORDER**: WALK (A, B, C... and round), RANDOM, BOUNCE (there and back), or CHAIN: the chain's entries
    with their own bars, tempos and scenes (the chain waits while the journey plays).
  - **MIX**: WHOLE (each slot as saved), BLEND (one or two channels at a time move toward the next slot, so
    it changes slowly, then on to the one after), or SPLICE (each channel from a saved slot of its own: new
    combinations of what you saved).
  - **FILL** into each one: AUTO picks by how much changes (a channel or two: the drummer or the chops; more:
    a roll-up; everything: the breaks dropping out or the tape stopping, by turns; with ENERGY high a
    roll-up, low a drop), SONG'S (the FILL pop-up's style), RANDOM, or NONE.
  - **MUTES**: AT ONCE, or ON THE BEAT (each lands on the next beat, so it is always in time).

  With no slots saved, the journey mutates the pattern each time instead. Loading a slot by hand ends it.
- **ANCHOR** is a place to come back to: the pattern, its mutes and solos, the groove and feel, the slot, the
  ENERGY and whether the chain plays. Drop it when it sounds right, then go anywhere (edit, mutate, journey) and
  B + down brings it all back on the next bar line. B + down again goes back out to where you were, so you can
  flip between the two. Stopped, it comes back at once.

- **DOUBLE DROP** (B + SELECT) plays two slots at once, as a DJ drops two tunes together. From the next bar line your
  breaks play over another slot's bass; four bars later they trade (its breaks, your bass), and so on until B + SELECT
  takes you back to yours, on a bar line too.
  - **The other slot** is the one you used last, or the next one saved. B + left / right changes it while it plays.
  - **TRADE** (in the B + START pop-up): every 2, 4, 8 or 16 bars, or NEVER (your breaks over its bass all the way).
  - The tiles say which channels come FROM the other slot, and its letter is outlined in amber.
  - What you change or mute stays with the side it was on, and yours is still there when it ends. To keep the mix of
    the two, save it to a slot on SONG while it plays.
  - The tempo, groove and mixer stay yours. The chain waits and the journey stops; loading a slot ends it.

## Controls

### The buttons

The buttons mean the same thing on every page and in every pop-up, so what you learn on one works on the next.
The footer shows them for the page you're on; hold B and it shows what B does there.

| Buttons | Everywhere |
| --- | --- |
| D-pad | Pick: a cell, a setting, a channel (on PERFORM, the channels themselves) |
| X / Y | Change what's picked, up / down (held, it keeps going, faster) |
| A | Do it: on or off, play it, load it, arm it |
| B (tapped) | Mute the channel you're on, or bring it back. In a pop-up: close it |
| B + X / Y | Its second setting (a cell's chance, an entry's bars, SAMPLE's source), or big steps (10s, an octave on PITCH) |
| B + d-pad | Its shape: a cell's length (up / down) and rotation (left / right) |
| B + A | **Keep it**: the pattern into the slot playing (or the slot picked on SONG), a song, CHAIN REC, the anchor on PERFORM, a break's name on CHOP |
| B + L1 / B + R1 | **Copy / paste** the channel you're on (on SONG, paste into the slot picked; in the SEQUENCER, a step's locks) |
| B + SELECT | A new rhythm for the cell picked (SELECT alone: a new beat on every channel); on PERFORM, the DOUBLE DROP |
| B + START | **Open its pop-up**: the deeper settings of what's picked (every channel's STEPS, a channel's MOTION, the FILL, REMIX, MIDI, a chain entry, the JOURNEY) |
| R2 + Y | **Clear it**: a slot, a chain entry, a riff note, a step's locks, the groove |
| R2 + SELECT / START | Undo / redo |

So a page is simple to start with: pick with the d-pad, change with X / Y, play with A, mute with B. Holding B
gets you deeper: everything else is B and one more button.

These work on every page:

| Button | Action |
| --- | --- |
| L1 / R1 | Previous / next page; **both together**: between PERFORM and the page edited last, on the same channel |
| START | Play / stop |
| SELECT | A new jungle beat, keeping the mutes and the mixer; **NEW BEAT** in SONG's SETUP sets how it is made and what it keeps |
| R2 + SELECT / R2 + START | **Undo** / **redo**: every edit on every page and in the pop-ups (up to 64), the new beat and mutate too; the mutes and solos are left as they are |
| L2 + SELECT | **Mutate**: two or three small changes to the pattern (a cell's hits or rotation, a break's slice, an ALT cell on or off), said on screen; R2 + SELECT takes them back |
| B + L1 / B + R1 | Copy the channel you're on / paste it on the channel you're on, or into the SONG page's slot picked |
| B + SELECT | On PATTERN: a new random Euclidean rhythm for the cell picked. On PERFORM: the double drop |
| L2 + R1 | **PADS**: the d-pad and the face buttons as eight pads playing a channel live (a break's slices from its SLICE on, the bass a minor scale from its root); L1 / R1 the channel, SELECT **REC**, R2 tapped **REPEAT** (1/8, 1/16, 1/32 or off: a pad held while it plays repeats on the beat), START plays, MENU (or L2 + R1) closes. With REC on, while it plays, what the pads play and the notes coming in over MIDI (channels 1-5) go into the channel's steps where they were heard, each with its slice or note locked (a Euclidean channel switches to steps); a pad held repeating records each repeat (1/32 as ×2 rolls). The footer shows REC while it is on |
| L2 (hold) | Brick Pro: low-pass sweep, closing over the time set on MIX > MASTER > L2. Brick: see below |
| R2 + R3 (Brick Pro) | Every break channel's slice LENGTH to 20%; again, back to how they were |
| R3 (Brick Pro) / L2 tapped alone (Brick) | **Fill**: a one-touch fill to the end of the bar; press again to call it off (see [the fill](#the-fill)) |
| L3 (Brick Pro) | **Remix**: the pattern funked up to the end of the bar; press again to call it off (see [the remix](#the-remix)) |
| L2 + d-pad (Brick) | Low-pass sweep, as the Brick Pro's left stick: any direction closes it over the MIX > MASTER > L2 time, let go and it opens |
| L2 + X / A (Brick) | Repeat the last 1/8 / 1/16, as the Brick Pro's right stick up / right |
| L2 + Y / B (Brick) | Reverse / tape stop, as the Brick Pro's right stick left / down |
| R2 + up / down (Brick) | The groove, as the Brick Pro's left stick with the switch up: lock the cells toward the breakbeats / the clave family |
| R2 + right / left (Brick) | Ghost notes after / before the hits |
| R2 + up / right | Brick Pro: repeat the last 1/8 / 1/16. Brick: the groove (see below) |
| R2 + left / down | Brick Pro: reverse / tape stop. Brick: the groove (see below) |
| R2 + X | Tap tempo (taps under 100 BPM count double) |
| R2 + A | Keep the groove playing now with the pattern (on the Brick, while R2 + the d-pad plays it); see [the groove](#the-groove) |
| R2 + B | Let the kept groove go (lock, ghosts, swing and breath) |
| F1 / F2 | Mute scene M1 / M2 on or off (see below) |
| R2 + F1 / F2 | Save the mixer's mutes and solos as M1 / M2 |
| R2 + L1 / R1 | M1 / M2 on or off; on the MIX page, save M1 / M2 |
| Side switch (Brick) | Half time: up halves the tempo, down brings back the tempo it was |
| HOME (Brick Pro, MustardOS) | Half time: the tempo halved; press again for the tempo it was |
| MENU | Quit (when it's let go) |
| Hold MENU | The audio pop-up, over any page (see below) |

### MOTION

**B + START** on CHOP, BASS or MIX opens the channel's **MOTION**: two modulators that move its settings for you, as
HI5's do. (On CHOP's CHOP stop it names the break, as before.)

| Row | Does |
| --- | --- |
| MOVES | What it moves: LEVEL, PAN, SEND (reverb), or nearly any of the channel's settings. X from OFF takes the setting you had picked on the page |
| SHAPE | SINE, TRIANGLE, RISE, FALL, SQUARE; **RANDOM** (a new value each time round), **DRIFT** (a slow wander), **PATTERN** (eight values that loop); or **BY** a channel: how loud it is, heard or muted |
| RATE | 4 bars to 1/32 on the beat, with 11/16, 7/16 and 5/16 to run across the bar, then 0.1 to 25 Hz. BY a channel it is FALL, how slowly it lets go |
| DEPTH | How far, -100 to +100 % of the setting's range |

Up / down pick a row, left / right the other modulator, L1 / R1 another channel. X / Y change it (B + X / Y in big steps). A
is the row's shortcut: any setting, new numbers, any rate, or the depth turned round. **R2 + Y** switches the modulator off. B closes.

LEVEL, PAN, SEND and what colours the sound (FILTER, BITS, RATE, COMP, RESO, the bass's CUTOFF, VOWEL and the rest) go on
moving while it rings. What a hit is made of (SLICE, PITCH, LENGTH, ROLL, the bass's OCTAVE...) is taken as the hit is struck, so it
can change from hit to hit. The beat's rates follow the song's place, so a pattern plays the same each time. The settings themselves are
never changed. MOTION is kept with the pattern and its slot, and B + L1 / R1 copy it with its channel.

Some to try: the bass's LEVEL, BY BRK1, at -70 (it ducks under the kick); BRK3's SLICE on a PATTERN at 1/2; BRK4's FILTER on a
SINE at 7/16; BRK2's PITCH at RANDOM, 1/4, at 20; the bass's VOWEL on DRIFT.

### The audio pop-up

Hold **MENU** on any page for the sound settings, the same in every TrimUI app on brickio. The music
plays on, and START still starts and stops it. Up / down choose a row, left / right (or Y / X) change it, A
runs it, B or MENU closes it.

| Row | Does |
| --- | --- |
| OUTPUT, INPUT | The device each way: AUTO (a USB interface first) or one by name. With no interface, AUTO has no input |
| OUT CH, IN CH | The channel pair of a multichannel interface: the mix goes out on OUT CH, and a break's MAIN IN is IN CH |
| BUFFER | AUTO or 32-2048 frames, with the delay it makes; A keeps the buffer running now (AUTO's, after it grew for an interface that needed more) as that interface's own |
| LATENCY | A: the round trip, measured with a cable from the output to the input |
| AUDIO MODE | The processor at full speed and interrupts off the audio cores: OFF at once, ON from the next start |
| DRIVER | brickio's newer USB audio driver (NEW) or the kernel's own (BUILT-IN), from the next start |
| WI-FI | Wi-Fi on or off now (audio mode only; see [Wi-Fi sync](#wi-fi-sync)) |
| CLOCK, USB MIDI, IPAD USB | Shown when they apply: see below |

Under **COLUMBIA STREET**, the app's own row: **ROUTING**, brickio's routing page (the same page as in
TrimFX, RadioScan and HI5). Left / right step its presets, MIX ONLY (the default), STEMS, STEMS ONLY, TWO OUTS
and FOUR OUTS, and A closes the pop-up and opens the page (see [Multichannel outputs](#multichannel-outputs)).

Below them: what runs (the path, the hardware's format and period, the latency, dropouts). Every choice is
kept in `audio.txt` for the next time; `CS_TUNE`, `CS_DRIVER` and `CS_BUFFER` in `launch.sh` still win.

<!-- brickio popup-rows: this text is brickio's (docs/popup-rows.md), the same in every app; change it there -->
**OUTPUT 2 to 4, INPUT 2 to 4, CLOCK, USB MIDI, IPAD USB and BRICK AUDIO** are rows of the audio pop-up that show only when
they apply, all but CLOCK on the page its **MORE** row opens (A; B goes back):

- **OUTPUT 2**, **OUTPUT 3** and **OUTPUT 4**, in the apps with a ROUTING page: up to three more USB interfaces joined to
  the first as one device, like an aggregate device on a Mac. Put them all on a powered USB hub in the top port and
  choose the second here; the row for the next one then shows. The first is outputs 1-2 (or as many as it has), and each
  of the others the ones after: its row says which, such as **OUT 3-4**. Four stereo ones are outputs 1 to 8. ROUTING
  then sends each part to any of them.
  - They are kept in time with each other, which makes the sound a little later (LATENCY on the same page counts it).
  - With one unplugged its parts go into the main mix until it's plugged in again. The others keep their outputs.
  - Several of the same interface work. If two or more are pulled out and put back they may change places: choose them
    again.
  - If the hub has no room for them all, the last ones play in 16 bits, and one that still doesn't fit says **not
    playing**.
  - Not yet tried on a Brick.

- **INPUT 2**, **INPUT 3** and **INPUT 4**, in the apps with a ROUTING page that take an input: the same for inputs. The
  first interface is inputs 1-2 (or as many as it has), and each of the others the ones after, such as **IN 3-4**.
  IN CH and the app's own input settings then have them all.
  - Set the interfaces to the same sample rate. One that can't run at the app's is converted.
  - One unplugged is silent until it's plugged in again. The others keep their inputs.
  - Inputs and outputs are chosen apart, so one interface can be both. Both ways on several at once may be more than one
    hub can carry.
  - Not yet tried on a Brick.

- **CLOCK**, for an interface with more than one clock source, such as the MCHStreamer: INTERNAL (its own) or ADAT
  (the clock on its ADAT input). **CLOCK ... NOT LOCKED** comes up when the chosen one has no signal: with ADAT, the
  device at the other end of the optical cable must be on and sending.
- **USB MIDI**, when the output is an interface with MIDI of its own: OFF leaves that interface's MIDI alone, notes and
  clock both ways. It is for one whose MIDI makes the sound stall, such as the bluebox. Other MIDI devices keep working.
- **IPAD USB** joins an iPad to the Brick's **bottom** USB-C port, with nothing to install on the iPad:
  - **RECORD**: the iPad records the app. Choose the Brick as the input in AUM, GarageBand or another audio app. The
    app plays on through its own output too.
  - **RECORD 4 CH** and **RECORD 8 CH**, in the apps with a ROUTING page: the iPad records outputs 1-4 or 1-8, each on
    its own, as ROUTING sends them, even with a stereo interface. That one plays outputs 1-2 only: a part sent to 3-4
    is heard there only if ROUTING keeps it in the mix.
  - **SAMPLE**: what the iPad plays is the app's input, in place of the interface's. Choose the Brick as the iPad's
    output.
  - **SAMPLE 4 CH** and **SAMPLE 8 CH**, in the apps with a ROUTING page: the iPad's channels are inputs 1-4 or 1-8,
    each one for ROUTING to pick, in place of the interface's inputs of those numbers. In AUM, send tracks to the
    Brick's outputs 1-2, 3-4 and so on.
  - MIDI goes both ways in either. Sound goes one way at a time, which is the port's limit.
  - The row says **plug in the iPad** until the iPad is there, then **iPad connected**. It is OFF each time the app
    starts. The clock link between Bricks uses the same port, so an app that has one stops following over it until
    this is OFF again.
  - Tried on a Brick Pro; not yet on a Brick or Brick Hammer.
- **BRICK AUDIO** plays one Brick into another, over the cable of the clock link: a powered USB hub in the **top** port
  of the Brick that sends, and the **bottom** port of the Brick that listens in that hub.
  - **SEND**: the app's output goes to every Brick listening. The app plays on through its own output too.
  - **LISTEN**: the other Brick's sound is the app's input, in place of the interface's.
  - The row says **link a Brick** until the other one is there, then the name of its app. Both need the same sample
    rate; the row says so when they differ, and nothing is played until they agree.
  - It is OFF each time the app starts. LISTEN and IPAD USB use the same port: turning one on turns the other off.
  - Not yet tried on two Bricks.

OUTPUT 2 to 4 and INPUT 2 to 4 are kept in `audio.txt` (`out2=<vendor:product>`, `in2=` and so on), and CLOCK and USB MIDI there for each interface:
`clock@<vendor:product>=internal` or `=adat`, and `midi@<vendor:product>=off`.
<!-- end brickio popup-rows -->

Columbia Street has no BRICK AUDIO row: it takes another Brick's sound by itself, as the sampler's LINK source
(see [Linking Bricks](#linking-bricks-over-usb)).

### The fill

One press for a fill into the next bar: R3 (the right stick's click) on the Brick Pro, L2 tapped on
its own on the Brick. It starts on the next 16th, wherever in the bar you press it, and ends at
the bar line by itself. On the SONG page's FILL, A plays it too. Its pop-up (B + START there) sets how long it is (HALF, BAR or 2BARS)
and its STYLE (DRUMMER, as below; CHOPS, the other breaks cut up; DROP, the breaks out to the one; ROLL-UP, a
snare roll; TAPE, a tape stop into the one), and
each style's own settings; the steps under the header light in each style's colour.

It's a drummer's fill rather than a roll: the pattern's own kick and snare (the channels playing
them, BRK1 and BRK2 by default) leave the groove and play one of eight shapes, a different one each time and never the same twice
running: a lighter lead-in over beats 1 and 2 (heard when the fill starts there), the fill itself over
beats 3 and 4. They mix syncopated snares, quiet
ghost snares, flams, kicks picking up the one and space before it; only one ends on a short 32nd
pair. A break running straight in GRID drops out for the fill, so it can be heard; the other
channels and the bass play on.

Pressed early in the bar it fills the whole bar, later only what is left of it; on the bar's last
16th it plays the whole next bar. The steps under the header light
yellow where the fill will play. Press again to call it off. It changes nothing in the pattern,
and it plays only while the sequencer runs. With SWITCH at the bar, a slot queued while the fill
plays comes in right after it.

### The remix

On the Brick Pro, L3 (the left stick's click) plays a one-touch remix of the pattern, timed as the
fill is: from the next 16th to the bar line (on the bar's last 16th, the whole next bar), steps
lit green under the header, press again to call it off. Where the fill leaves the groove, the remix
keeps it: everything plays as set, and the snare channel (the one the fill would use) is played the
way a drummer would on a second pass. It stays tasteful: at most two flams, likelier on the
backbeat; up to three quiet ghost notes on the e and the a next to its hits; and in a little over
half of them one short roll, on its last hit near the end of the bar or as a pickup into the one.
It's different each time, changes nothing in the pattern and plays only while the sequencer runs.
The remix and the fill never play together: arming one calls the other off. On the Brick, which has
no L3, MIDI CC 81 plays it (see [docs/MIDI.md](docs/MIDI.md)).

That is its FUNK style. On the SONG page's REMIX, A plays it too; its pop-up (B + START there) picks another: **CHOPS**, the breaks
other than the kick and the snare cut up on their own hits (reversed, an octave up or down, stuttered),
**HALF**, the breaks in half time (the bar's first half spread over it), the bass as set; **DUB**, the snare
thrown into the reverb with echoes a dotted 8th apart; **SWAP**, the kick and snare channels trading
rhythms; or **REVERSE**, the hits played backwards.

The pop-up's **LENGTH** is the fill's, and longer: 1/2 BAR (the bar's second half), BAR (as before), or 2, 4, 8, 16 or
32 BARS, the bar you press it in being the first. A remix of 2 bars or more is new in each bar (FUNK's flams, ghosts
and roll, CHOPS's cuts) and played in phrases: every fourth bar is a turnaround into the next, and the last bar a bigger
one, with the snare picking up into the bar line (CHOPS climbs instead). It goes on through slots switching in; pressing
again, or a fill (the JOURNEY's too), ends it. A chain entry can end in the fill or the remix (see the SONG
page's CHAIN).

### Mute scenes

Two saved sets of the mixer's mutes and solos, M1 and M2, to drop channels in and out in one press
while the beat plays. Set the mutes and solos on MIX (B mutes, A solos), then R2 + L1 saves them as
M1 and R2 + R1 as M2 (R2 + F1 / F2 does the same on any page). F1 switches M1 on: the mixer takes
its mutes and solos. F1 again switches it off, and the mutes and solos come back as they were. F2
does the same for M2; pressing F2 while M1 is on swaps straight to M2, and off then goes back to how
things were before either. Without F1 and F2 (the Miyoo, a keyboard), R2 + L1 / R1 switch the
scenes from any page but MIX. The header shows M1 and M2 once saved, lit while on (with the GRV and 1/2 badges; the SYNC badge gives way when they
leave no room for it), and F1's and
F2's own LEDs light while their scene is on. The scenes are saved with the song.

Until you save over them, **M1 (F1) is the bass alone** (every break channel muted) and **M2 (F2)
the breaks alone** (the bass muted), so F1 and F2 drop the drums or the bass out from the start.

### LEDs

On the Brick, Columbia Street plays the LEDs along:

- **F1 and F2** light red while their mute scene is on.
- **The top bar** keeps the tempo: a flash on each beat that fades through it, orange on the
  first beat of the bar, in the style's colour while a fill or a remix plays. It is dark while stopped.
- **The triggers' LEDs** follow the sound: as bright as the output is loud, in the colour of the
  loudest channel, red when it clips.

On the Brick Pro each LED is set on its own:

- **F1 and F2** light red while their mute scene is on.
- **The top bar** is a stereo level meter: from the centre out, the left channel to the left and
  the right to the right, green rising to amber and red near full scale.
- **The L1, L2, R1 and R2 LEDs** keep the tempo, as the top bar does on the Brick (a fill's or remix's
  colour too).
- **The left stick's ring** points where the stick is pushed (the filter sweep), its corners
  brighter the further it goes; **the right stick's ring** the same, in the colour of the effect
  that way: orange for repeat 1/8 (up), yellow for repeat 1/16 (right), violet for reverse (left),
  red for tape stop (down).

On both, the LEDs tell you what's coming, so you can play toward a change without looking at the screen:

- **A change on its way** (the JOURNEY's next pattern, a slot or song queued, the chain's next entry, the ANCHOR
  coming back): its last bar counts down in **green**. On the Brick the top bar's beats turn green and brighter
  each beat; on the Brick Pro the top bar (the level meter for that bar) fills from the edges in, two more each
  beat. When the change is a fill's bar too, the fill's colour moves to the Brick's triggers.
- **As it lands**: a **white** flash of the top bar and the triggers (on the Brick Pro the top bar and the
  shoulders), fading over the beat.
- **ENERGY** tints the beats between the bar's first: warmer toward red as you raise it, cooler toward blue as you
  lower it. At 0 they are the usual grey.

`CS_LED_FRAME=0` drives the Brick Pro's LEDs as on the Brick instead.

Your own LED settings are put back when you quit. `CS_LEDS=0` in `launch.sh` leaves the LEDs alone.

When a new version is out, a prompt covers the page: A updates and restarts, B (or MENU) says
not now. The sequencer keeps playing, and the rest of the buttons wait until it closes.

The pages are PERFORM, PATTERN, CHOP, BASS, MIX and SONG. The footer shows each page's keys.

- **PERFORM**: the page to play on: see [Playing live](#playing-live-perform).

- **PATTERN**: a 5 × 4 grid of cells, one row per channel. The d-pad picks a cell. A turns it
  on or off, X / Y add or remove hits. Hold B and press up / down to change the length (1-32
  steps), or left / right to rotate. B + SELECT rolls a random Euclidean rhythm for the cell. B tapped mutes
  the channel (its row). B + A keeps the pattern in the slot playing (A if none), as saving it on SONG does.
  - **PROB**: B + X / Y on a HIT, ROLL or ALT cell sets the chance its hits play, 100% down to 5% in
    steps of 5 (shown in yellow in the cell's corner, the bars dimmed): a beat that changes a little
    every bar.
  - **ACC**, the fourth column: the accents, a Euclidean cell of its own (E(4,16) the first time A turns
    it on). Its hits play at full level, the others softer by its **DEPTH** (B + X / Y, 40% to start),
    the bass too. Off, everything plays at full level as before.
  - **Rate**: how long a step of a channel (lane) is: **1/2, 1/4, 1/4T, 1/8, 1/8T, 1/16** (as it starts), **1/16T, 1/32 or
    1/64** (T: triplets), Euclidean or steps, all four of its cells together. In the lane's SEQUENCER pop-up (B + START twice), down
    to RATE: left / right or X / Y change it, A goes back to 1/16. A row of 16 at 1/8 takes two bars, at 1/32 half a bar.
    A lane not at 1/16 shows its rate by its name. The rates are the pattern's: each slot keeps its own, so loading another
    slot, or the chain, changes them. SWING and BREATH bend the 1/32s and 1/64s with the 16ths, and leave the
    triplets straight; the groove's lock and ghost notes, which are 16ths, leave a triplet lane as it is. GRID, BEAT and KIT
    pick their slices by the song's place, whatever the lane's rate. Older songs open with every lane at 1/16; a song
    saved now doesn't open in an older version.
  - **Copy and paste**: B + L1 copies the channel you're on; B + R1 pastes it on another (on any page with a
    channel: PATTERN, CHOP, BASS, MIX) or into a slot (on the SONG page, the channel it came from; an empty slot starts as the pattern
    playing). Break to break or bass to bass, everything goes, its settings too; between a break and the
    bass, its cells only. A channel pasted brings its sequencer (Euclidean or steps), its steps and its rate.
  - **STEPS**: B + START opens every channel's HIT steps on one page. Up / down pick the channel, left / right a
    step, A sets or clears it. There is nothing to switch first: a channel is dim while it is Euclidean, and the
    first step you change makes it a step channel with the rest of its beat as it was. Under the channels is
    everything the step picked does (its **locks**, below); SELECT picks one and X / Y change it.

    | Button | Does |
    |---|---|
    | R1 | taps a step in while it plays: the one nearest what you hear |
    | hold L1 | erases the steps as they pass (one press of undo brings them back) |
    | B + left / right | turns the channel's steps, their locks with them |
    | B + up / down | a longer / shorter channel, 1 to 32 steps, still polymetric |
    | B + A | Euclidean again, with as many hits; again: steps |
    | B + SELECT | the dice: new steps, about as many |
    | B + L1, B + R1 | copy the step's locks, paste them; B + R1 again: on every step set |
    | R2 + Y | clears the step's locks |
    | B + START | on to the channel's other rows, ROLL, ALT and ACC (below), and back |
    | B | closes it; START still plays and stops |
  - **The channel's rows**: B + START again (or A on a step channel's ROLL, ALT or ACC cell)
    opens the channel's **SEQUENCER** pop-up: its top row picks EUCLID or STEPS (A or left / right), and the row
    under it the channel's **RATE** (above). Switched to
    steps, the lane plays the same beat as before, now as steps to set one by one. Down to a row (HIT, ROLL,
    ALT, ACC), left / right pick a step, A sets or clears it, X / Y change the row's length (1-32 steps,
    still polymetric). **R1 taps steps in** while the beat plays: each tap sets the step nearest what you hear on
    the row picked (HIT from the top row), so a rhythm can be played in as it goes round. **Hold L1** while it
    plays to erase the steps as they pass (on the row picked, or every row from the top one; one press of undo
    brings them back). B closes it; START still plays and stops.
  - **Step locks**: SELECT, in either pop-up, picks what X / Y change: the HIT step picked's
    own **SLICE** (a break), **PITCH** (semitones on a break, the bass's note from its root in place of the riff's),
    **CHANCE** (100% down to 5%: a ghost that plays some of the time), **ROLL** (none there, or a roll of ×2 to ×8,
    whatever the ROLL cell does), **ALT** (none there, or one of the ALT actions: reverse, an octave, the next or a
    random slice, stop; on the bass an octave, the fifth, slide or rest) or **COND**, when it plays: 1:2 and 2:2
    (every other time round the lane, the first or the second), 1:3 to 3:3, 1:4 to 4:4, in a **FILL** or not, the
    **FIRST** time round since START or not. Locking a step sets it; clearing it clears its locks. The HIT row
    shows the layer's values (a mark on a locked step with LENGTH picked). On the HIT row, **B + L1** copies the
    step picked's locks and **B + R1** pastes them on the step picked (setting it); B + R1 again, right after, pastes
    them on every HIT step set (holding B shows them in the pop-up's last line). **R2 + Y** clears the step's locks
    (the step stays set). On a step lane's cell, A opens its steps, X / Y spread the hits evenly (one more or fewer), B + left / right turn the steps round, and B + up
    / down, B + X / Y and B + SELECT work as on a Euclidean cell. Back to EUCLID, each cell keeps its number of
    hits, spread evenly again. A new beat (SELECT) keeps each lane's sequencer.
- **CHOP**: one break channel at a time (left / right). The waveform shows the bank's slices,
  the ones this channel can pick, and the slice playing; the line under it the set and the
  break. Up / down picks a parameter, X / Y change it, A plays the slice, B mutes the channel.
  - **SAMPLE** (the top stop, up from CHOP): records into this channel while the beat plays.
    X / Y pick the length: 1, 2, 4 or 8 bars, or FREE. B + X / Y pick the source: **INPUT** (a USB
    interface's input: another Brick, a drum machine, a record; the row names the interface, and on
    one with more than two inputs, a Bluebox, a MixPre or an MCHStreamer, B + X steps through its pairs,
    1-2, 3-4 and on, before going on: the pair is this channel's own, remembered in `routing.txt` as
    its IN on the routing page), **RESAMPLE** (Columbia Street's
    own sound), **RESAMPLE BRKn** (this channel's own sound after its FILTER, BITS, RATE and COMP and
    before its LEVEL: with IN on, its live input as the channel plays it, CHOP or GATED say, kept as a
    break; the recording is brought to the same level as any break) or **LINK** (the sound of the Brick leading this one over the USB link, Jaffedrone say:
    see [Sampling](#sampling); the row names it). A arms it: playing, a recording in bars starts on the next bar line and is exactly
    that long at the tempo, so it plays in time with nothing stretched; stopped, or FREE, it starts
    at once (FREE stops at the next A). A while armed, or during a recording in bars, calls it off.
    **Each channel has its own sampler**, with its own source and pair: arm BRK1, right, arm BRK2,
    and both start on the same bar line, so several channels can sample one bar at once (four
    instruments on an MCHStreamer's pairs, say, each into its own channel). The channel tabs show a
    red square on each one armed (hollow), recording or being cut.
    A meter under the row shows the source's level all the time, so you can see there is sound
    before recording (red: near clipping). The waveform shows it filling. Done, it is cut at its hits
    on the 16th grid and comes in while the beat plays on; the channel plays it at once (on GRID, so it
    plays as recorded). Where it goes, the row says (A: NEW BREAK IN ... or A: REC INTO ...):
    - In your own sets, and in a new one made on the SET stop, it is **one more break of the set's
      own**, S01, S02 and on, kept in the set's folder (`S01_2BAR.wav`: two bars, its tempo exact from
      its length), up to the set's 32 breaks. Sample a whole set of breaks this way.
    - In DIRT (the curated set, which updates replace), or a set already full, it goes to the
      channel's scratch slot, **REC1**-**REC4** (the channel's number), in place of its last
      recording. These are kept in `rec/` in the app folder and come back with every set and every
      start, so a song finds them by name.

    See [Sampling](#sampling).
  - **CHOP** (under SAMPLE): how the channel's break is cut. X / Y cut it again, live, while it
    plays: at its **HITS**, or evenly every **16TH**, **8TH** or **BEAT**. A recording keeps its cut;
    a break from a set has its own again at the next start. A pre-chopped break (a folder) keeps its
    files. A plays the slice, as on the params. **B + A names it and moves it** (the name pop-up; B + START too): NAME opens an on-screen keyboard (A-Z, 0-9
    and '-'; the d-pad picks a key, A types it, B or Y deletes, X types '-', L1 / R1 move the cursor,
    START is done); FOLDER (left / right) is the set it goes in, any of your own sets or **+ NEW**,
    named on the same keyboard (`breaks/<NAME>`, listed while empty); then SAVE, or B / CANCEL to
    leave it as it was. The file keeps what followed its old name's first `_` (`REC1_2BAR.wav` named
    FLIP is `FLIP_2BAR.wav`, still in time). A recording in `rec/` (REC1-REC4) moves out of it into
    the set, so its slot is free again. In another set it plays on here until the set changes, then
    lives in that set. DIRT's own breaks stay where updates put them. A song finds a break by its
    name, so a song saved with the old name won't find it under the new one.
  - **SET** (up from BREAK, under the waveform): the set of breaks, a folder in `breaks/` (see
    [sets](#your-own-breaks-sets)). X / Y pick a set, A loads it. The beat plays on while it
    loads and the new set comes in when it is ready. After the last set, **+ NEW SET**: A makes an
    empty set to sample into (`breaks/SAMPLES1`, `SAMPLES2`...) and loads it. Until the first
    recording, an empty set plays one silent bar, EMPTY; the first recording takes its place.
  - **BREAK, SLICE**: the bank, and the slice to play.
  - **MODE**: how each hit picks its slice. FIX plays SLICE every hit. WALK steps through RANGE slices from
    SLICE, one per hit. RANGE goes up to every slice the break has, then **ALL**: the whole break, whichever break
    is in. START and END on the waveform are the first and the last of them; past the break's last slice it goes round to the first. RAND picks one of them at random. GRID plays the slice that falls on this step of the
    break, so a full HIT cell plays the break straight and a thinner one drops hits out. BACK walks them
    backwards, BOUNCE there and back. SHUF plays every one of the RANGE once in a shuffled order, then again in
    another (never the same slice twice running). BEAT holds one a beat (SLICE on the first, the next on the
    second...). KIT plays them by kind: a kick slice on beats 1 and 3, a snare on 2 and 4, a hat between,
    a different one of each each bar (SLICE where the break has none of the kind).
  - **PITCH** in semitones. **FIT** keeps the break to the tempo: ON speeds it up or slows it down, its pitch
    with it, as jungle does; **STRETCH** keeps its own pitch, whatever the tempo, and PITCH then moves the pitch
    alone. **GRAIN** is how it is stretched: SMOOTH joins the pieces where they match, and a fixed size, 90 ms
    down to 6, gives the metallic stretch of the old samplers, the smaller the harder.
  - **ROLL** is the ratchet count, **ALT** what the ALT cell does.
  - The middle column shapes the slice and colours it. **LENGTH** cuts it short. **GATE** cuts every hit at
    most a 1/32, 1/16 or 1/8 long, whatever the slice, for choppy edits without setting lengths.
    **ATTACK** fades each hit in and **RELEASE** lets it decay, each in % of the length it plays
    (after LENGTH and GATE), so the shape follows the slice as you shorten it; together over 100%
    they meet in a peak. OFF and OFF play the slice as it is. While any of them is set, the
    waveform dims each slice past where it is cut, and a box in its corner draws the shape of
    a hit of SLICE. Ghost notes and rolls are shaped too.
  - The right-hand column is the filter and what moves it (hold B, left / right: the next column). **FILTER**: left
    of OPEN is a low-pass, right a high-pass. **RESO** its resonance. **ENV** is how far each hit opens it (above
    0) or closes it (below), as loud as the hit is, and **DECAY** how long it takes to come back: 10 ms to 2 s.
    With the live input through the channel (IN), the hits play its filter too.
  - **LFO**: a movement in time with the song, a cycle every 4 bars down to every 1/32. **SHAPE**: SINE, TRI, SAW,
    SQUARE or RANDOM (a new value each cycle, the same at the same place in the song). **DEPTH**: how much, OFF at 0.
    **TO**: what it moves, the FILTER, the PITCH (low down a vibrato, at 100 an octave each way), the LEVEL, the PAN
    or CRUSH (the RATE, lower). A setting that does nothing as the others stand is dimmed.
  - **BITS**: 24 down to 1. **RATE**: sample-rate reduction down to 1.5 kHz.
  - **COMP**: 0 is off; higher lowers the threshold and raises the ratio together (to -36 dB
    and 8:1, 2 ms attack), with make-up gain. The bar under it shows the gain reduction.
- **BASS**: A plays the bass, B mutes it, B + X / Y change a setting in big steps. WAVE, ROOT, OCTAVE and a RIFF (a short note pattern; each hit plays the next note,
  restarting every two bars): one of the presets (ROOT, OCTAVE, DUB, MINOR, DROP, RISE, SIREN, DREAD, FIFTHS,
  ROLLER), or **USER**, your own. Up from the first row is
  the riff's notes: left / right picks one, X / Y move it a semitone (below the lowest, two octaves
  down, a rest: --), B + X / Y an octave, A plays it, R2 + Y takes it out; on **+** after them, A adds
  one (up to eight). Editing a preset copies it into USER first, so you start from it. Notes played on
  MIDI channel 5 while the riff's notes are up go into it, one after the other from the note picked (on
  **+**, one more), an octave at a time into its range. LENGTH is the note length in 16ths, or HOLD. Also GLIDE, CUTOFF,
  RESO, WIDTH (Reese detune, growl wobble, sub warmth), DRIVE, ROLL and ALT (octave up, fifth,
  octave down, slide, rest). **ENV** opens the filter (or closes it, below 0) on each note and **DECAY** is how
  long it takes to come back; a note glided to doesn't start it again. **WOBBLE** moves the filter in time with the
  song, a cycle every 4 bars down to every 1/32, as far as **DEPTH** says, in the **SHAPE** of the breaks' LFO.
  The talking bass (each part OFF to begin with, so a bass saved before sounds the same):
  - **OSC 2** adds a second oscillator of the same WAVE beside the first, slightly detuned: the **SAME** note, a fifth up
    (**+5TH**), or an octave up or down. Not on the bass samples, which are recordings. **DETUNE** is how far it is from
    that interval, in cents (hundredths of a semitone): a few beat slowly, 20 or more are wide and rough, 0c is in tune.
  - **FORMANT** is how much of the bass goes through a mouth, **VOWEL** where the mouth is, from OO through OH, AH and EH to
    EE, and **TALK** how far the wobble moves it either way. The lows go round it, so the weight stays. Open CUTOFF
    (70 or more) to hear the vowels.
  - **STEPS** gives the wobble a new rate each beat of the bar, in WOBBLE's place: **BUILD** (1/4, 1/8, 1/8T, 1/16),
    **FALL** (the other way), **CALL**, **SKIP**, **STUTTER**, or **RANDOM**, the same each time at the same place in the
    song. GROWL's own growl follows it too.
  - To play it live, VOWEL is MIDI CC 12 and TALK CC 13, whichever channel the other CCs are on.
- **MIX**: a column per channel (LEVEL, PAN, SEND to the reverb, and on the breaks IN, TRIM and CHOKE) and the master
  (LEVEL, GLUE compressor, DRIVE, VERB time, TONE, and the L2 sweep time). B mutes, A solos; B + X / Y change
  in 10s (PAN in 25s); R2 + L1 / R1
  saves the mutes and solos as mute scene M1 / M2.
  - **IN** plays the live input through that break channel: **OFF** (the default), **THRU**, **GATED**,
    **CHOP**, **DUCK**, **RING** or **GMIX**. **TRIM** (-24 to +12 dB) sets the input's level into the channel; the bar under it
    is the level after the trim (red at full scale). See [Live input through a channel](#live-input-through-a-channel).
  - **CHOKE** puts a break channel in choke group **A** or **B** (OFF by default): a hit on it cuts the others
    of its group still sounding (and their rolls), as an open hat cut by a closed one, or two breaks taking
    turns without piling up.
- **SONG**: pattern slots A-J. A loads a slot (at the next SWITCH while playing), B + A saves the
  pattern into it, with its kept groove (a G marks the slot), R2 + Y clears it. The page has two views, and up / down goes
  from one into the other: **ARRANGE**, what you play (the slots, the CHAIN, FILL and REMIX, TEMPO and SWITCH, and the GROOVE), and below it
  **SETUP**, a setting to a row (the SONG files, BOUNCE, NEW BEAT, the Wi-Fi SYNC mode, MIDI and START). Up from slot A is the bottom of SETUP.
  Left / right picks along a row, X / Y changes what is picked.
  - **CHAIN** plays the slots as a song: up to 16 entries, each a slot for 1-16 bars, then the next, round
    again. A on CHAIN turns it on or off. **B + A on CHAIN records it** (CHAIN REC, the field red): from the next bar
    line, or from START when stopped, the slot playing, each slot you load and each mute scene you switch
    (F1 / F2) become its entries, each as many bars as it played (a scene from its nearest bar line; longer than
    16 bars, the entry repeats); B + A again, or stopping, ends it at the bar line and turns the chain on, replacing
    the one before (one press of undo brings that back). On an entry X / Y pick the slot, B + X / Y the bars, A
    jumps to it at the next bar line, B + START opens the entry's pop-up: **ENDS IN** how it ends, as it plays, in
    the **FILL** (in its last bar, or two for a 2BARS fill) or in the **REMIX** (its last bar, or as many as the remix's LENGTH, up to the whole entry), a strip on the
    entry in yellow or green; **TEMPO** its own tempo (KEEP, the tempo playing, or 40-250 BPM; B + X / Y in
    10s; a green mark on the entry), and **CHANGE** how it gets there: a **JUMP** at its first bar line or a
    **GLIDE** across its first bar (a MIDI or Wi-Fi clock followed sets the tempo instead), and **SCENE**, a mute
    scene (M1 or M2) switched on as it starts, a red mark on the entry; R2 + Y takes it out; A on **+** adds one. Loading a slot by hand lets the chain go. It is saved with
    the song.
  - **BOUNCE** (in SETUP) writes the sound as you hear it to `bounce/BOUNCE001.wav` and on: X / Y pick
    4, 8, 16 or 32 bars, or the CHAIN once round, and A starts it. Stopped, it plays from the top; playing,
    it starts at the next bar line (the CHAIN's, when the chain comes round to its first entry). It shows
    WAIT, then REC and the bar; A again stops it early and keeps what it has. BOUNCED shows once the whole
    file is on the card; quitting saves what it has caught first. If the
    card can't be written, it says so instead of starting. **B + A** bounces with **stems**: as well as the mix,
    a file each for BREAK1 to BREAK4, BASS and REVERB in `bounce/BOUNCE001/`, just as long, so they line up in
    a DAW. A part that made no sound has none. They are taken before the glue, the sweep, the punch-in effects
    and the master (each part keeps its own effects, level and pan), and are two minutes at most.
  - **NEW BEAT** (in SETUP) is what SELECT makes. X / Y pick its **FEEL**, A (or B + START) opens its pop-up, where SELECT
    makes a beat too, to hear a setting as you change it. It is saved with the song.
    - **FEEL**: TIGHT and LOOSE start from what the breaks in the loaded set play: where each has its kicks, snares and ghost
      hits, and how loud. **TIGHT** (the default) takes the rhythm of one and the drums of one, often another, leaves the backbeat
      to the snare (now and then in half time), runs only a break with the same backbeat underneath, keeps every cell on the
      bar and starts the bass on the one, with a riff of its own or a preset. **LOOSE** strays further from the break's rhythm, mixes the drums
      of several and adds odd-length ALT cells and random slices. More breaks in the set make for more kinds of beat. **WILD** draws nearly everything freely.
    - **RHYTHM**, **BREAKS**, **SOUND**, **BASS LINE**, **BASS SOUND** and **KEY**: NEW makes that part again, KEEP leaves it
      as it is. KEEP everything but BREAKS, say, to try other slices in the same beat.
    - **TALKING BASS**: OFF (the default), or SOMETIMES, when some of the new basses have a mouth (FORMANT, VOWEL, TALK).
  - **FILL** and **REMIX** show how they are set; A on either plays it, B + START opens its pop-up: up / down
    picks a setting, X / Y change it, A or B closes it. Each lists its STYLE, then that style's own settings,
    all of them as before until changed:
    - The fill: **LENGTH**, HALF (the bar's second half), BAR (as before) or 2BARS (a lead-in bar, then
      the fill). **STYLE**: DRUMMER (the kick and snare's fill, as before), CHOPS (the other breaks cut
      up: reversed, an octave up or down, stuttered, then every 16th climbing into the one), DROP (the
      breaks drop out to the one), ROLL-UP (the snare rolls into the one, louder as it goes) or TAPE (the
      tape winds the sound down to the one). DRUMMER and CHOPS: **SHAPE**, AUTO (a different one each time) or
      one of the eight, every time. CHOPS: **CLIMB** into the one, ON or OFF. DROP: the **BASS** plays
      on or drops too. ROLL-UP: the **ROLL** in 16ths then 32nds on the last beat, 32nds or 16ths, and the
      **KICK** plays on or drops out. TAPE: it winds down **OVER** a beat, 2 beats or the bar.
    - The remix: **LENGTH**, 1/2 BAR to 32 BARS (BAR to start), and **STYLE** FUNK, CHOPS, HALF, DUB, SWAP or REVERSE (see [the remix](#the-remix)). FUNK: the most
      **FLAMS** (0-6, 2 as before) and **GHOSTS** (0-8, 3; a turnaround has one or two more of each), and a **ROLL** AUTO (in a little over half),
      ALWAYS or NEVER. CHOPS: how many hits are **CUT UP**, 100% down to 10% (fewer between a longer remix's turnarounds). HALF: the **BASS** as set
      or in half time too. DUB: the **ECHOES** after each snare (1-4, 2 to start) and how much goes into
      the **REVERB** (20%-100%, 60%). SWAP: the KICK AND SNARE trade, or EVERY BREAK ROUND plays the next
      one's rhythm. REVERSE: EVERY HIT, THE OFF-BEATS or THE SNARE played backwards.
  - **MIDI**: A (or B + START) opens the **MIDI pop-up**, the settings you set once for your gear: NOTES OUT (see
    [USB](#usb-midi-clock-and-audio)) and the clock out (OUTPUT, CLOCK ON, PPQN, PULSE: see
    [clock out](#clock-out-mono--clock)). Up / down picks one, X / Y change it, A or B closes it.
  - **GROOVE** is the groove kept with the pattern (see [the groove](#the-groove)): LOCK (B toward the
    breakbeats, C the clave), GHOSTS (> after the hits, < before, how many), SWING (50% straight to
    75%) and BREATH (the beat's dynamics and lean). X / Y change one, faster held (B + X / Y in 10s); A (or R2 + Y) turns it off.
    Saving the pattern to a slot saves them with it.
  - **TEMPO**: X / Y change it (B + X / Y in 10s), R2 + X taps it.
  - **SWITCH** is when a slot or a song switches in while playing: on the next BEAT, 1/2 BAR, BAR
    (as before), 2 BARS or 4 BARS. It is saved with the song.
  - **SONG** keeps sets of patterns as songs, 1 to 16. X / Y picks one, B + A saves everything you'd
    want back (the ten slots and their grooves, the pattern playing, the mixer, the tempo, the mute
    scenes, SWITCH, half or full time and the set of breaks) to it, and A loads it: at once when stopped, at the next
    SWITCH while playing, NEXT showing until it does. A song saved with another set loads that set
    first (the screen says so) and comes in once it has. Saving over a song takes B + A twice. The number is orange
    for the song last loaded or saved, dim where nothing is saved yet. The output, clock and Wi-Fi
    sync settings stay as they are; the song comes in at the half or full time it was saved with
    (songs saved before this version at full time). Songs are files in
    `ColumbiaStreet/songs/` (`song01.sav`...), to copy off the card or between units.

## Brick Pro: the sticks

The Brick Pro build adds the two analog sticks, for playing the bus live. They spring back when
let go, and only what you set with R2 + the left stick (the kept groove) is saved.

The **side switch** (on the right, above the power button) picks what the left stick plays:
down for the FILTER, up for the GROOVE (a GRV badge in the header). A message names it as
you flip it.

| Stick | Does |
| --- | --- |
| left, pushed any way (switch down) | Closes the L2 low-pass by hand: the further, the darker. Let go, it opens again |
| left, up (switch up) | Locks the Euclidean cells toward breakbeat patterns: the two-step and amen kicks, the backbeat, the amen snare, four on the floor, offbeat hats. Each channel finds the one closest to what its HIT cell plays. A little way changes a few steps; all the way, every bar plays the pattern |
| left, down (switch up) | The same toward the clave family: tresillo, son and rumba clave, bossa nova, cinquillo |
| left, right / left (switch up) | Quiet ghost notes on the empty 16ths just after / just before the hits, more the further it goes |
| right, up / right | Repeat the last 1/8 / 1/16, as R2 + up / right |
| right, left / down | Reverse / tape stop, as R2 + left / down |
| R2 + left, any way (either switch position) | Sets the groove kept with the pattern: up / down moves the lock toward the breakbeats / the clave, right / left the ghost notes after / before the hits, faster the further over (all the way, about 1¼ s from nothing to full). It stays when you let go |
| L3 (click) | The remix (see [the remix](#the-remix)); R2 + L3 lets the kept groove go. Tap tempo is R2 + X |
| R3 (click) | The fill (see [the fill](#the-fill)); SELECT is the new beat |
| R2 + R3 | Every break channel's LENGTH (CHOP page) to 20%: short, choked slices. R2 + R3 again puts back the lengths they had (a channel whose LENGTH changed in between, by hand or with a slot or song, keeps its new one). Saved with the pattern while it is on, as LENGTH is |

R2 + the d-pad wins over the right stick while both are held.

**Half time** is the HOME key on the left, under the volume keys (MustardOS's button 4; the volume keys are 2 and 3). It
halves the tempo (a 1/2 badge in the header); a second press brings back the tempo it was, or
doubles a tempo changed meanwhile. The song is saved at the full tempo, and remembers half time:
it loads in half time if it was saved in it. On the Brick,
`CS_JOYMAP=HALF=n` in `launch.sh` puts it on button n (`log.txt` names the buttons it doesn't use).

The groove changes the steps, never the cells: let go, and the pattern plays as programmed again.
Diagonals combine the lock and the ghost notes.

### The groove

The groove makes variations of the pattern that's there, without touching its cells:

- **The lock** pulls each channel toward the rhythm closest to what it plays: up toward the
  breakbeats, down toward the clave family.
- **Ghost notes** are quiet hits of the channel's own slice on the empty 16ths around its hits,
  the way a drummer plays them: right puts them just after the hits, left just before them, as a
  drag into the hit. Up to 60% they take only the e and the a of the beat, next to a hit; further
  over they reach two 16ths away and the 8th offbeats too. They never land on a beat, so the kick
  and the backbeat stay clear. Bars 1 and 3 of every four play one set and bars 2 and 4 another,
  and the second half of the fourth bar fills, more of them and louder into the next bar. The same
  every four bars, so it grooves rather than wanders.

Two more settings shape how the beat breathes:

- **SWING** delays the 16ths between the 8ths, from 50% (straight) to 75% (half a 16th late, a
  heavy shuffle). The beats and the 8ths stay on the grid.
- **BREATH** gives the beat dynamics: the beats as they are, the 8th offbeats a little softer, the
  16ths between softer still, the hits off the beat leaning a touch late (a little more on some
  than others, the same every bar), and each four bars swelling into the fourth.

A groove can be **kept with the pattern**, so it plays without holding anything. The SONG page's
GROOVE row sets all four, LOCK, GHOSTS, SWING and BREATH; R2 + the left stick on the Brick Pro sets
the lock and the ghosts on any page (and R2 + A keeps the one playing), and R2 + B lets all of it go. Saving the
pattern to a slot saves its groove too, so each slot can be a variation of the same beat: the same
cells with more ghosts, or locked to the clave. The GRV badge lights while a groove plays, and the
footer shows the kept one: B80 is the lock 80% toward the breakbeats (C the clave), >39 ghost notes
39% after the hits (< before), SW58 a 58% swing, BR40 the breath at 40 (just GRV when the page's keys leave no room for it). The stick, pushed without R2, plays over the kept groove on the way
it is pushed and goes back to it when let go.

On the **Brick**, which has no sticks, **L2 stands in for them**. L2 tapped alone plays the fill; L2 + the
d-pad is the left stick (any direction closes the low-pass, over the MIX > MASTER > L2 time, and
let go it opens), and L2 + A / B / X / Y is the right stick, each button where the stick would
point: X (top) repeats the last 1/8, A (right) the last 1/16, Y (left) reverses, B (bottom) stops
the tape. While L2 is held, the d-pad and A / B / X / Y don't reach the page.

**R2 + the d-pad plays the groove** on the Brick, as the left stick does on the Brick Pro with the
switch up: up locks the cells toward the breakbeat patterns, down toward the clave family, right
adds ghost notes after the hits, left before them; two directions at once combine, as a diagonal
does. The d-pad can't be pushed part way, so each direction plays a set amount (the lock half way,
a few ghost notes), and a GRV badge shows while it plays. Let go of R2 and the pattern plays as
programmed again, or press A while R2 + the d-pad plays to keep that groove with the pattern
(R2 + B lets it go). The punch-in effects are on L2 + A / B / X / Y.

The Brick has no HOME key either, so its side switch is **half time**:
up halves the tempo (the 1/2 badge), down brings back the tempo it was, or doubles a tempo changed
meanwhile. If the switch is up when the app starts, it starts in half time; the song is still saved
at the full tempo, with half time remembered. A song loaded from the SONG page comes in at the half
or full time it was saved with, even if the switch says otherwise; the next move of the switch sets it again.

The switch is GPIO 243 (up 0, down 1). `CS_SWITCH=0` in `launch.sh` leaves it alone,
`CS_SWITCH=/path` reads another file, `CS_SWITCH_FLIP=1` swaps the two positions.
MustardOS reads the same pin on the Brick and the Brick Pro (its input daemon passes it on as a
switch on the muOS-Keys controller) but does nothing with it, so nothing else happens when you flip it.

## Linking Bricks over USB

Several Bricks can play in time with one, by cable, with no MIDI interface between them: the
**leader** has a USB hub in its **top** port, and each **follower** plugs its **bottom** (charging)
port into the same hub, with a data cable. The wiring decides who leads, and any number of Bricks
can follow one (up to eight MIDI devices and Bricks on the leader together). Use a **powered hub**:
each follower charges from it.

Nothing to set up: when Columbia Street starts it offers its bottom port as a "TrimUI clock link"
(TrimUI's kernel has no USB MIDI gadget, so the link is the apps' own), and a leader finds the
Bricks on its hub within a second and sends them its clock with START and STOP, as to MIDI gear,
plus where its sound is about 50 times a second. Each follower moves its own sound onto that,
measured by its audio clock, so they sound together within a tenth of a millisecond, at any tempo
up to 250 BPM. A follower plugged in mid-song comes in at the leader's place. The leader can still
use USB audio and MIDI gear on the same hub, and its sound is what the followers line up with,
through whichever output it plays. A leader that itself follows a drum machine's MIDI clock
passes it on, so the whole chain follows the drum machine.

On the SONG page the MIDI setting's label reads LINK while Bricks are linked; its value is blue
while following and green while sending. Set START to IGNORE on a follower to start and stop it
yourself: it keeps the leader's tempo and lines up with its bar as soon as it plays.
`CS_LINK=0` in `launch.sh` leaves the bottom port alone.

## USB: MIDI clock and audio

The Brick has two USB-C ports: the top one is the USB host port, the bottom one charges. Plug
class-compliant MIDI and audio devices into the **top** port, directly with a USB-C cable or
through a hub. They are found as they are plugged in, and a message names each one. The port
gives about 500 mA, so a device that draws more needs a powered hub.

MIDI and audio work at the same time, from one interface that does both or from separate devices
on a hub.

- **MIDI on the SONG page:** the last row's MIDI setting picks which way the clock goes. **AUTO**
  (the default) sends it, and follows a clock that comes in instead; **SEND** always sends it and
  ignores one coming in; **FOLLOW** only follows; **OFF** neither (notes and CCs still come in).
  Its value is blue while following a clock and green while sending one, dim with no MIDI plugged
  in. It belongs to the unit, like the Wi-Fi sync mode: loading a song keeps it.
- **START on the SONG page:** FOLLOW (the default) starts, stops and places the sequencer with the
  clock's START, STOP, CONTINUE and song position; **IGNORE** follows the clock's tempo only, so you
  start and stop it yourself (from a linked Brick it still lines up with the leader's bar).
- **MIDI clock out:** while the sequencer plays and no clock is coming in (AUTO), or always (SEND),
  Columbia Street sends clock (24 a quarter note), START and STOP to every MIDI port. The clock is timed to the sound as
  it is heard (through the interface playing it, its own latency included), so a drum machine or synth lands on the beat.
- **MIDI clock in** (AUTO or FOLLOW): the tempo follows it (a straight line through the last four
  beats of ticks, so USB's jitter averages out: within a tenth of a millisecond at 250 BPM; a new
  tempo is taken in a beat), and its phase is held by trimming the playback speed, as
  Wi-Fi sync does. START plays from the first step (the first tick after it is the downbeat), CONTINUE and song position pick up where they
  say, on the tick, STOP stops. A tick lost on the way (a busy hub) is counted all the same.
- **Both ways:** following a clock on AUTO, Columbia Street passes it on to its other MIDI ports and
  to the Bricks following it, timed to its own sound as heard (never back to the port it comes
  from): a chain of gear lines up with what each one plays. `CS_MIDI_RELAY=0` doesn't pass it on.
- **MIDI notes out** (the MIDI pop-up's NOTES OUT, on the SONG page's MIDI; OFF by default): **CH 1-5**
  sends each break's hits on channels 1-4 (the slice as the note, 36 the first) and the bass's notes on
  5, held as long as they sound; **GM DRUMS** sends the breaks as a drum kit on channel 10 (kick 36,
  snare 38, hats 42, by what the slice sounds like), the bass still on 5. Accents set the velocity.
  The notes are timed to the sound as heard, like the clock, and every note is let go at STOP. OFF
  sends none.
- **MIDI notes in:** channels 1-4 play breaks 1-4's slices (note 36, C1, is the first slice, each note
  up the next), channel 5 plays the bass at the key's pitch, held while the key is down.
- **Settings by MIDI CC:** the important channel, mixer, pattern and play settings each have a CC,
  on any channel: CC 2 chooses the channel, 14-26 its params, 27-31 its level, pan, send, mute and
  solo, 85-90 the tempo and bus, 102-113 its HIT, ROLL and ALT cells, 114-116 the scenes and the
  pattern slot; 3 plays the fill (9 and 119 its length and style), 81 the remix (82 its style), 75-79
  the channel's accents and chances, 80 the chain. [docs/MIDI.md](docs/MIDI.md) is the full MIDI
  implementation chart.
- **Program change:** 1-10 load the pattern slots A-J, on any channel, at the next SWITCH ON while playing, so a
  sequencer or a foot controller can switch them. (Some gear counts programs from 0: its 0 is 1 here.)
- **Audio:** a USB sound card or DAC takes the output while it is plugged in, and the speaker and
  headphones take it back when it is unplugged. One interface both ways (a MixPre, a bluebox) also
  gives the sampler its input (see [Audio](#audio)).

Settings in `launch.sh` in the app folder, before `./columbia`: `CS_MIDI=0` turns MIDI off,
`CS_MIDI_CLOCK=0` never sends clock and `CS_MIDI_FOLLOW=0` never follows it, whatever the MIDI setting; `CS_MIDI_PROGRAM=0` ignores program changes. `CS_AUDIO=internal`
keeps the speaker; `CS_AUDIO=<name>` picks a device by name (`log.txt` lists what was opened).

## Audio

The sound goes through [brickio](https://github.com/sydilaxe/Brickio-dev) (`lib/brickio`), the
sydilaxe TrimUI apps' shared USB audio, MIDI and clock. A USB interface is opened straight through
ALSA, not through MustardOS's PipeWire, from one real-time thread on a core of its own: with one
interface both ways (**DUPLEX**), a period in and a period out, so its input reaches the sampler a
few milliseconds after it is played. The buffer starts small and grows a step if the interface
keeps running dry (`CS_BUFFER=256`, say, fixes it); what was chosen for each interface is kept in
`audio.txt`. With no USB interface, the speaker and headphones play through SDL as before.
`CS_AUDIO_PATH=sdl` keeps the old path altogether (512-frame buffers, no input). The engine makes
the same samples either way, with memory locked so it never waits for a page to be read back in;
the screen runs below it at 30 frames a second, and the buttons are read every few milliseconds.
`CS_RATE=44100` does a little less work (the interface must run it).

### Multichannel outputs

On an interface with more channels (an MCHStreamer ADAT, 8 out; a MixPre-6 II in its 4-out setting), open the
routing page (A on the audio pop-up's **ROUTING** row) and choose **STEMS**, and each channel has an output of its
own, to record or mix elsewhere:

| Out | STEMS |
| --- | --- |
| OUT CH (1-2) | The mix, as always (the bus: reverb, glue, the sweep, punch-ins, drive, master) |
| 3, 4, 5, 6 | Breaks 1-4, each mono |
| 7 | The bass, mono |

On the page, up / down choose a row, left / right (or Y / X, A) change it, B closes it, and MENU opens the pop-up
over it. Its lanes are BREAK 1-4, BASS and REVERB. Each lane's **OUT** is the main mix only, any channel from 1 to 8
(mono), or a pair (stereo, panned as on the MIX page). Two sources sent to one channel are added. Its own output is
the channel after its own settings (pitch, filter, bits, rate, compressor), its level, mute and solo, at the mix's
level before the bus: the glue, sweep, punch-ins, drive and master are the mix's alone. On an output of its own,
**IN MAIN MIX** says whether it stays in the mix too (YES) or leaves it and its reverb send (NO). **STEMS ONLY** is
STEMS with every source out of the mix. Changing a row makes the preset CUSTOM. The presets leave the inputs as
they are, and these three the REVERB lane too. The LEDs and RESAMPLE take the mix, without what has left it.

**Up to four interfaces at once**, for a player, an effect or a mixer channel on each: put them all on a powered USB hub in
the top port and choose the second on the pop-up (hold MENU, **MORE**, **OUTPUT 2**), then the third and fourth on the
rows that show below it. The first is outputs 1-2, the second 3-4, the third 5-6 and the fourth 7-8. Two presets are made
for them, each part in stereo and on one interface only:

| Out | TWO OUTS | FOUR OUTS |
| --- | --- | --- |
| OUT CH (1-2) | Breaks 1-4, through the bus | Breaks 1 and 2, through the bus |
| 3-4 | The bass and the reverb | Breaks 3 and 4 |
| 5-6 | | The bass |
| 7-8 | | The reverb |

A part whose interface isn't there plays in the mix. They work the same on one interface with four or eight outputs. Not yet
tried on a Brick.

The reverb can have an output too: **REVERB**'s OUT sends its return (the reverb alone, at the same level as the
sources' outputs, before the bus) to a pair, say 7-8 with the bass moved to 8 or the mix, or a mono channel (its two
sides summed). With its IN MAIN MIX at NO it leaves the mix, and every channel's send still feeds it, the ones out of
the mix included, so the sources' outputs and the reverb's add up to the whole sound on a desk. At YES it stays in
the mix and the output is a copy. Left on the main mix (the default), a source out of the mix loses its reverb, as
before.

On an interface with fewer channels, a source whose output isn't there stays in the mix (even at NO), and the page
says NOT HERE: INTO MAIN; nothing is written past the interface's channels. On the speaker and headphones, or any
stereo interface, it is the mix as before. A change of routing dips the sound for 10 ms instead of clicking. The
routing is kept in `routing.txt` (the first one, from before the page, is read into it once).

The samplers' inputs: each break lane's **IN** is what that channel's sampler records (and what its MIX > IN
plays): **MAIN IN** (the default: the pop-up's IN CH, as before), a pair (1-2 to 7-8), or one channel (1 to 8) on
both sides. B on a channel's SAMPLE stop steps its pair too. Several channels can record different inputs from the
same bar. A mono interface's one channel feeds both sides, and an input the interface hasn't records silence.
(MONO IN, shown for a one-channel input, changes nothing here.) Everything runs at 48 kHz.

**Latency, and Bricks with different interfaces.** Everything that keeps time (the MIDI clock out,
the link, the Wi-Fi sync, following a clock, the sampler's input) works from the moment the sound
is heard, using brickio's figure for the interface open: the buffers, then (DUPLEX) the driver's
own queues as measured once it has run three seconds (`log.txt`'s `AUDIO latency` line). So a
Brick on a MixPre and another on a bluebox meet at their outputs, not just at their USB ports.
`CS_SYNC_LATENCY=<frames>` overrides it, for an interface whose converters add more.

### Live input through a channel

A break channel's **IN** row on the MIX page turns it into an effect for the interface's input, in time with
the pattern, so the Brick doubles as an effects unit for a drum machine, a synth or another Brick. Each channel
takes the input its own sampler records (its lane's IN on the routing page: MAIN IN, the default, is the
pop-up's IN CH), so on an MCHStreamer four
channels can each play a different input, a drum machine's separate outputs say. **TRIM** sets its level
(-24 to +12 dB, with a meter under it: red is full scale, where BITS and COMP clip):

- **THRU**: the input plays all the time through the channel's FILTER, BITS, RATE and COMP, then its LEVEL,
  PAN, SEND, mute, solo and its own output (the routing page), as the slices would. Its hits play nothing.
- **GATED**: the input opens only on the channel's hits (HIT and ROLL, the ratchets, ALT, ghost notes, the
  fill and the remix, MIDI notes). Each opening is as long as the slice the hit would have played (its
  LENGTH, PITCH and FIT), cut by GATE and shaped by ATTACK and RELEASE, so the input sounds chopped like a
  slice. ALT's REV opens forwards (the input can't be reversed) and STOP closes it.
- **CHOP**: the channel keeps the last bar of its input and its hits play it back as 16 slices, one a 16th,
  like a break: SLICE, MODE and RANGE pick which (GRID plays each hit's own step, so a full HIT cell plays the
  bar before straight, a one-bar delay), with PITCH, ALT's REV, ROLL ratchets, LENGTH, GATE, ATTACK and
  RELEASE as on a break. The input is lined up by its latency, as the sampler's is, so a 16th holds what was
  played on it.
- **DUCK**: the slices play as usual and the input plays all the time with them, dipping under each slice
  as deep as the hit is loud, for as long and in the shape the slice has (LENGTH, GATE, ATTACK, RELEASE):
  the input pumps with the beat, as a sidechain would.
- **RING**: the slices are ring modulated by the input: the two are multiplied, before the channel's FILTER,
  BITS, RATE and COMP. A steady tone makes the break metallic, a low one makes it tremble, and another beat cuts it
  to where both play. The louder the input the louder the break (TRIM sets it), and while the input is quiet so
  is the channel.
- **GMIX** (gated mix): the slices play as usual, and the input is mixed in with them only while they sound,
  opened by the channel's hits as in GATED and in each slice's own shape (LENGTH, GATE, ATTACK, RELEASE; ALT's
  REV opens forwards, STOP closes it). TRIM balances the input against the break. DUCK the other way round.

The input is heard a buffer later than it comes in (the interface's round trip, a few milliseconds); the
openings fall on the steps as the slices do. With no input (the speaker, or `CS_AUDIO_PATH=sdl`) DUCK
and GMIX play the slices alone and the others are silent; the screen asks for an interface when you turn one on. IN is kept in songs and `columbia.sav` (a song
from before it has it OFF), and with each pattern slot as the groove is, so loading a slot brings its IN back
(TRIM stays with the mixer). MIDI CC 117 sets the chosen channel's IN and CC 118 its TRIM
([docs/MIDI.md](docs/MIDI.md)). RESAMPLE BRKn on the SAMPLE stop keeps what the channel makes of its input as
a break.

## Sampling

The SAMPLE stop on the CHOP page records into the channel you are on (see [Controls](#controls)).
For the input, connect the other unit's output to the interface's input and lead it from this Brick
(MIDI clock, or the USB link for another Brick: Jaffedrone, RadioScan, Conduit, another Columbia
Street), or follow it. The recording is lined up by the round trip, what this Brick hears and what
comes back in, so what the other unit plays on the bar is the recording's first sample.
`CS_REC_OFFSET=<ms>` trims what is left by ear (positive: later in the source). RESAMPLE takes
Columbia Street's own sound, exactly, with nothing to line up.

**LINK: another Brick's sound over the USB link.** With the Bricks linked (the leader's top port to a
powered hub, Columbia Street's bottom port into the hub: [Linking Bricks](#linking-bricks-over-usb)), a
leader that sends its sound (Jaffedrone does) sends it over the same cable, beside its clock, through
[brickio](https://github.com/sydilaxe/Brickio-dev)'s link data channel: no audio interface or cables
between them. Every block comes with where it falls in the leader's music, so a recording in bars starts
on the leader's own bar line, to the sample, however long the sound took on the way; nothing to trim.
The SAMPLE row shows the leader's name while its sound comes in. `CS_LINK_AUDIO=0` leaves the data channel
off (the clock link alone, as before). Recordings are 16-bit mono WAVs in
`rec/` (`REC1_2BAR.wav`: channel 1, two bars, its tempo exact from its length; `_16THS` and so on
when cut again), at most 40 seconds. Delete one to forget it; copy one into a set to keep it there. Recordings into a set
(S01, S02...) are in that set's folder instead, as its own breaks. `CS_ROTATE=180` turns the picture and
`CS_JOYMAP=A=1,B=0,...` renumbers the buttons (also `L2`, `R2`, `L3`, `R3`, `F1`, `F2`), for a firmware that
differs. `log.txt` lists the controllers found and any button the app doesn't use.

## Logs and tuning

Two files in the app folder tell you how Columbia Street runs on your device:

- **`log.txt`**, written by the app: the firmware and board, the processor, the screen, the controllers, the sound
  device and SDL's driver, then every 10 seconds a **STAT** line (the audio load, dropouts, late calls, clicks
  made in the app, the longest wait between two buffers, the screen's frame rate, the processor's clock and
  temperature) and a **PROC** line (the processor's time by thread with the audio thread marked, memory and its
  peak, page faults, free memory, how often the audio thread was preempted). **JUMP** lines mark each click the
  app's own output made, with its time; a click heard with no JUMP and no dropout comes from the sound server.
  **HINT** lines say what to change, and an **END** line sums up the session.
  At start-up a **saves:** line says where the song and the song files are kept, how much room the SD card has
  and whether the folder can be written; a save or load that fails logs a **song:** line with the reason, and the
  screen says it too (THE SD CARD IS FULL, THE SD CARD IS READ-ONLY, NOT A SONG FILE...).
- **`sysinfo.txt`**, written by `sysinfo.sh` from `launch.sh`: the system and its sound path (PipeWire's devices,
  rate and quantum, the mixer), then every 10 seconds the load, clock, temperature, busiest processes and
  PipeWire's nodes with their **ERR** (xrun) counts.

`CS_LOG=2` in `launch.sh` writes the lines every second; `CS_LOG=0` turns the log off, `CS_SYSINFO=0` the report.

## Wi-Fi sync

Columbia Street speaks HI5S, the sync protocol of HI5 and Jaffedrone. Units on the same network
share tempo, bar phase and transport over UDP broadcast on port 5150. Set the mode on the SONG
page: OFF, AUTO, LEAD or FOLLOW. A unit set to LEAD wins; otherwise the lowest id leads.
The TrimUI's Wi-Fi must be on.

**With a USB audio interface the Wi-Fi sync is off by default** (the SONG page says OFF: USB AUDIO, and the mode
is kept for later), and in audio mode Wi-Fi is turned off once the update check is done, as Wi-Fi costs the
sound on the Brick. With the speaker and headphones it stays on, as before. `CS_WIFI=1` in `launch.sh` keeps
Wi-Fi and the sync on with an interface too; `CS_WIFI=0` keeps Wi-Fi off.

Followers line up what is heard, to within a millisecond or so: each packet carries the time it
was sent, so Wi-Fi delays don't count, and units echo each other's packets to time the trip.
Older HI5S units still sync with these, a few milliseconds less closely. Units of different apps
should already line up; if one sounds early or late against another, `CS_SYNC_LATENCY` in
`launch.sh` sets the frames its sound driver holds (the buffer size, 512, by default).

## Clock out (mono + clock)

As on HI5, **OUTPUT** (in the MIDI pop-up: A on the SONG page's MIDI) switches between STEREO and **MONO+CLK**: the sound in mono
on one side of the headphone jack and clock pulses on the other, for a Pocket Operator, Volca or
other gear with a sync input (split it with a stereo-to-two-mono cable). **CLOCK ON** picks the
side (RIGHT by default), **PPQN** the pulses per quarter note (1, 2, 4, 8, 16, 24 or 32: 2 for
Pocket Operators and Volcas, the default; 24 for DIN sync) and **PULSE** the width (1-20 ms, 5 by
default). The pulses run only while the sequencer plays and follow tap tempo and Wi-Fi sync. In
mono + clock every channel plays from the centre: the PANs read C on the MIX page and come back
with STEREO. Songs saved by v0.1 load in STEREO.

## Building

You need [zig](https://ziglang.org/) 0.14 for the cross-compile: `zig` on the path, `ZIG=...`, or
`pip install ziglang==0.14.1` (the Makefile then uses `python3 -m ziglang`). You also need `curl`,
`bzip2`, `zip`, `python3`, and for `make test` a host C compiler and
ImageMagick.

```sh
make              # cross-compile build/brick/columbia and build/brickpro/columbia, fetch the samples
make package      # the MustardOS .muxapps, as CI does
make test         # host harness: screenshots, audio and engine checks into build/test
make update-test  # the self-update end to end, against lib/brickio/tools/fake_github.py
make install SD=/path/to/mounted/sdcard [DEVICE=brickpro]
```

Both builds are aarch64 for glibc 2.28, for the Cortex-A53. They link against a stand-in
`libSDL2-2.0.so.0` made by `lib/brickio/tools/mksdlstub.py`; the device's own SDL2 is used at run time.
`-DCS_BRICKPRO` adds the sticks and makes the updater fetch the Brick Pro's packages.

At run time the app reads MustardOS's "muOS-Keys" controller (its numbering is MustardOS's own,
from its `device/tui-brick*` controller maps), and updates from its device's `.muxapp`.

### Releases

CI (`.github/workflows/build.yml`) builds both MustardOS packages with zig and runs the tests on
every push.
To publish a release, set the new version in `CS_VERSION` (`src/engine.h`) and in the **Latest release** line at the
top, merge that, then push a tag (`git tag v1.2.3 && git push origin v1.2.3`), or run the
workflow from the Actions tab with the tag in `release_tag` (`v1.2.3` or `1.2.3`). CI
builds the release with `make package VERSION=1.2.3`, which the app compares with the latest release's
tag to tell whether it's out of date. A tag must be `v` and dotted numbers. Plain builds use `CS_VERSION`
(`make version` prints the version a build gets). CI fails when the tag isn't that version, when the
**Latest release** line differs from it, or when it is behind the newest tag. Releases are full releases marked Latest, since the updater and `install.sh`
read GitHub's latest release, and that skips pre-releases. They have
`ColumbiaStreet-mustardos-brick.muxapp` and `ColumbiaStreet-mustardos-brickpro.muxapp` attached, and the manual,
`ColumbiaStreet-manual.pdf`, and `.github/release-notes.md` as their notes. Running again for the same tag replaces
them. The manual is this README (up to Building) and `docs/MIDI.md` with the screens `make test` renders, printed by
`tools/manual.py` with headless Chrome as the tag's version (`make manual` makes it here, into `build/`); every CI run
makes it, so a change to the README is in the next release's manual with nothing else to do.

`build/cs_update APP_DIR [--force]` (built by `make update-test`) checks for a newer release
and installs it into `APP_DIR`, the way the app does. Point `CS_UPDATE_API` at
`lib/brickio/tools/fake_github.py` (`http://127.0.0.1:8766/latest.json`) to test an update without
publishing one.

The updater's HTTPS comes from
[Mbed TLS](https://github.com/Mbed-TLS/mbedtls) 3.6.7, which `make` downloads (pinned by its
SHA-256) into `third_party/mbedtls/` (not committed) and links in statically.

### Layout

| Path | Contents |
| --- | --- |
| `src/engine.c` | Sequencer, slice playback, channel effects, bass voices, bus, save / load |
| `src/breaks.c` | WAV loading, sets of breaks and switching them, onset slicing, bass pitch detection |
| `src/ui.c` | What the pages share: the buttons, the header and footer, the groove, the fill, the mute scenes (`src/ui_int.h`) |
| `src/ui_pattern.c`, `ui_chop.c`, `ui_bass.c`, `ui_mix.c`, `ui_song.c` | Each page: its buttons, its drawing and its footer |
| `src/ui_midi.c` | The MIDI CCs and their chart |
| `lib/brickio/gfx.c`, `lib/brickio/gfx_font.h` | Framebuffer drawing and the font (brickio's) |
| `src/sampler.c` | The sampler: one for each break channel, records its input pair, the output or the link in time, cut and swapped in live |
| `src/update.c` | Self-update: which release is the app's and which files are yours; the rest is brickio's `appupdate` and `https` |
| `src/main_trimui.c` | Device entry point (SDL2: video scaled 1.6x, buttons, sticks; audio through brickio, or SDL) |
| `src/midi.c` | USB MIDI: the notes, CCs and the SONG page's setting, on brickio's reader and clock |
| `lib/brickio/` | [brickio](https://github.com/sydilaxe/Brickio-dev), the apps' shared USB audio, MIDI, clock (`mclock`, `mclockio`), the Brick link, the audio clock and the log; a copy at `lib/brickio/BRICKIO_VERSION`, updated with its `tools/brickio-sync.sh` |
| `src/main_test.c` | Host test harness |
| `src/main_update.c` | Host updater (`build/cs_update`) for tests |
| `install.sh` | The one-line installer, over SSH |
| `tools/fetch_samples.sh` | Fetches the curated breaks and basses |
| `lib/brickio/tools/fake_github.py`, `tools/update_test.sh` | A local GitHub stand-in and the update test |
| `tools/manual.py` | The PDF manual each release attaches (`make manual`) |
| `lib/brickio/tools/mbedtls.mk` | Builds Mbed TLS for each toolchain |
| `lib/brickio/tools/mksdlstub.py` | The stand-in SDL2 library to link against |
| `dist/ColumbiaStreet/` | The app folder as installed on the card |

## License

MIT. See [LICENSE](LICENSE). The SDL2 headers in `third_party/` are under the zlib licence; see
`third_party/SDL2-2.30.9-headers/LICENSE.txt`. The font is Noto Sans Mono
(SIL OFL 1.1). Mbed TLS is under Apache-2.0 (or GPL-2.0-or-later); the app folder carries its
licence as `LICENSE-mbedtls.txt`. `dist/ColumbiaStreet/cacert.pem` is curl's extract of
Mozilla's CA certificates (MPL 2.0), compiled into the app (the updater checks GitHub with them, and won't
connect without them). The samples are not part of this repo and are not covered by its licence.

**The app you download is under the GPL.** Columbia Street's own code is MIT, but the program is built with
[brickio](https://github.com/sydilaxe/Brickio-dev) (`lib/brickio/`), which is under the GNU General Public License,
version 3 or later, so the built program as a whole is under
[that licence](dist/ColumbiaStreet/LICENSE-GPL-3.0.txt). The USB drivers beside it (`.ko`) are Linux kernel modules, under
[GPL version 2](dist/ColumbiaStreet/LICENSE-GPL-2.0.txt); their source is in brickio's `kmod/`. The app folder carries the
licences, and `LICENSES.txt` says what each one covers.
