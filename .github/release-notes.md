Columbia Street, a five-channel jungle sequencer for the TrimUI Brick, Brick Hammer and Brick Pro running
MustardOS.

**The manual:** `ColumbiaStreet-manual.pdf` below is this version's manual (every control, page and pop-up, with
screens, and the MIDI chart), made from the README at this release.

**Install on MustardOS**

Copy `ColumbiaStreet-mustardos-brick.muxapp` (Brick, Brick Hammer) or `ColumbiaStreet-mustardos-brickpro.muxapp`
(Brick Pro) into the `ARCHIVE` folder of the first SD card, install it from **Applications → Archive Manager**, then
open **Applications → Columbia Street**. Press MENU to quit.

Or, with the TrimUI's SSH server on, run this on a computer on the same network:

```sh
curl -fsSL https://raw.githubusercontent.com/sydilaxe/Trimui-Columbiastreet-dev/main/install.sh | bash
```

**New in 0.14: new beats that fit together, and up to four USB interfaces**
- **SELECT makes beats whose parts fit.** It starts from what the loaded breaks play: the rhythm of one, the drums of one, often another.
  Kicks and ghosts stay off the backbeat, the bass starts on the one, and beats still differ from each other.
- **NEW BEAT** (SONG's SETUP) sets how SELECT works. **FEEL** is TIGHT (the default), LOOSE or WILD, the free draw there was before.
  RHYTHM, BREAKS, SOUND, BASS LINE, BASS SOUND and KEY can each be NEW or KEEP. **TALKING BASS** is off unless you set it to SOMETIMES.
  It is saved with the song.
- **DETUNE** (BASS, under OSC 2): how far OSC 2 is from its interval, in cents. Your songs sound the same until you change it.
- **Up to four USB interfaces at once**, on a powered hub: OUTPUT 2 to 4 and INPUT 2 to 4 on the audio pop-up's **MORE** page (hold MENU).
  Two ROUTING presets are made for them: **TWO OUTS** (the breaks on 1-2, the bass and reverb on 3-4) and **FOUR OUTS** (breaks 1 and 2,
  breaks 3 and 4, the bass, the reverb) (BrickIO 0.13.0).

Not yet tried on a Brick: the new beats, or several real interfaces on a hub.

**Fixed in 0.13.1**
- **No more feedback with no USB interface plugged in.** The app could take its own output as its input, so a channel with **IN** on
  fed back into itself. With no interface there is now no input, and MIX says to plug one in (BrickIO 0.10.2).

**New in 0.13: modulators, every step on one page, and more for the live input**
- **RING and GMIX**, two more ways for a break channel to use the interface's input (**IN** on MIX). RING ring modulates the break with
  the input. GMIX plays the break with the input mixed in only while the break's slices sound.
- **MOTION** (B + START on CHOP, BASS or MIX): two modulators for each channel, on LEVEL, PAN, SEND or nearly any setting. One can
  follow another channel's loudness, so the bass can duck under a break.
- **STEPS** (B + START on PATTERN): every channel's steps on one page, with the locks of the step you're on. The first step you change
  keeps the rest of its beat. B + START again opens the SEQUENCER, as before.
- **A rate for each channel**: 1/2 to 1/64, with triplets (the SEQUENCER's RATE row), kept with each pattern slot.
- **RANGE** goes to the break's last slice, and **ALL** follows whichever break is loaded.

**Changed in 0.13**
- **MIDI**: CC 117 (IN) has seven ranges now, not five, and CC 17 (RANGE, on a break) runs over the new stops. A controller set up for
  either needs setting again: see the MIDI chart in the manual.
- **A song saved by this version won't open in an older Columbia Street.** Older songs open here as they were.

**Fixed in 0.13**
- **The audio pop-up is one page** (hold MENU). What is set once, like LATENCY, AUDIO MODE and DRIVER, is on the page its **MORE** row
  opens, with the status in full.
- **The Roland E-4** goes to the newer USB audio driver by itself; it was silent on the built-in one. The switch by itself
  hasn't been tried on an E-4 yet.
- **An interface that stops answering no longer freezes the app.**
- **Fewer needless buffer changes**: AUTO's buffer no longer grows because an interface was unplugged (BrickIO 0.10.0).

**New in 0.12: DOUBLE DROP and a talking bass**
- **DOUBLE DROP** (**B + SELECT** on PERFORM) plays two slots at once: your breaks over another slot's bass, trading every few bars.
- **The bass talks**: OSC 2 doubles it, FORMANT, VOWEL and TALK put it through a mouth the wobble moves, SHAPE sets the wobble's
  shape and STEPS gives it a rate for each beat. All off at first, so saved songs sound the same. VOWEL and TALK are CC 12 and 13.
- **A longer REMIX**: 1/2 bar to 32 bars, played in phrases.
- **Bounce with stems**: **B + A** on BOUNCE also writes a file for each part that sounded.
- **MIDI program changes** 1-10 load the slots A-J (`CS_MIDI_PROGRAM=0` in `launch.sh` ignores them).

**Fixed in 0.12**
- **Songs survive the Brick being switched off.** A save counts only once the card has all of it, and the one before it stays as
  `.bak`, opened if the song is damaged.
- A bounce to a card that can't be written says so before it starts, and a finished one is safely on the card.
- **Fewer dropouts on some USB interfaces**: one that asks for more sound than it sends (a 1010music bluebox, for one) no longer
  runs the output dry (BrickIO 0.9.7).

**New in 0.11: time-stretch, filter envelopes and LFOs**
- **FIT: STRETCH** (CHOP) keeps a break in time at its own pitch, and PITCH then moves only the pitch. **GRAIN** goes from SMOOTH
  to fixed sizes down to 6 ms, for the metallic stretch of the old samplers.
- **The breaks' filter** has RESO and an envelope (ENV, DECAY) each hit starts, and an **LFO** in time with the song, from 4 bars to
  1/32, on the filter, pitch, level, pan or sample rate.
- **The bass** has a filter envelope and a **WOBBLE** in time with the song.
- CHOP is three columns now: hold B and press left / right to change column. Settings that do nothing as things are, are dimmed.
- MIDI CCs 70-74 are the filter and the LFO, CC 26 the bass's ENV; CC 19 (FIT) now has three positions.
- Everything new starts off, so your songs sound the same. **Songs saved by this version won't open in an older Columbia
  Street.**

**Also in 0.11**
- **A less crowded SONG page**: ARRANGE is what you play; SETUP, below it, has a setting to a row, each with a line on what it
  does. SWITCH is now beside TEMPO, and BOUNCE and SYNC are in SETUP.
- **MIDI notes start on their exact moment**, a fixed time after they are played, whatever the buffer.
- **IPAD USB** also has 4 and 8 channels each way (RECORD 4 CH / 8 CH, SAMPLE 4 CH / 8 CH).
- The sampler's LINK source takes the sound of any Brick that sends (the other apps' new BRICK AUDIO row).
- The updater is now the one every sydilaxe app shares. It takes over from the update after this one.

**New in 0.10: PERFORM, the page to play on**
- Columbia Street opens on it: a button for each channel's mute (tap, or hold to mute only while held), the pattern
  slots, and **ENERGY** on X / Y, one control over the whole beat, from thin and dark to rolling and driven.
- **JOURNEY** (B + up) plays your saved patterns by itself, whole, blended or spliced, with a fill into each one.
- **ANCHOR** (B + A) marks a place to come back to: B + down returns to it on the next bar line.
- **L1 + R1** together go to the page you edited last, and back.

**Changed in 0.10: the buttons mean the same on every page**
- D-pad picks, X / Y change, A does it, **B tapped mutes** the channel you're on. Holding B goes deeper: B + X / Y big
  steps or the second setting, **B + A keeps it** (a slot, a song), **B + L1 / R1 copy / paste**, B + SELECT a new
  rhythm, **B + START opens its pop-up**. R2 + Y clears. Hold B and the footer shows them.
- So some have moved: on MIX, B mutes and A solos; on SONG, B + A saves a slot (it was X) or a song (it was B).

**New in 0.10: step by step**
- **Step locks**: in the SEQUENCER pop-up each HIT step can have its own SLICE, PITCH, CHANCE, ROLL, ALT and COND (every
  other time round, in a fill, the first time ...). Hold L1 to erase steps as they pass.
- **PADS** (L2 + R1): eight buttons play a channel live, with REC into its steps and REPEAT.
- **CHAIN REC** (B + A on CHAIN) records the chain as you play it. An entry can have its own tempo, reached by a JUMP or
  a GLIDE, and a mute scene.
- **CHOKE** on MIX: a hit cuts the others of its group.
- Five more slice modes: BACK, BOUNCE, SHUF, BEAT and KIT.
- **The LEDs show what's coming**: green counts down the bar before a change, and white flashes as it lands.

**Fixed in 0.10**
- Songs from 0.9 and before load as they are. Songs saved now don't load in 0.9.
- **Saving and loading never hold up the sound**, and a full SD card no longer costs your settings.
- Song switching, position jumps from a MIDI clock, the end of a PERFORM hold, pasting and undo, from a full review.
- Small text is brighter, and a picture that hasn't changed isn't sent to the screen again.
- **The updater only installs from a server it can check**: it no longer goes on without certificates or over plain
  HTTP. A set's ready-chopped banks now come with an update.
- **iPad over USB**: the row says whether the iPad is there, and closing the app with it on lets go of the bottom port
  (brickio 0.7.7).
- The licences are in the package: the app's own code is MIT, and built with brickio the app as a whole is under the GPL.
- The manual comes as a PDF with each release.

**Held buttons repeat at the same pace as the other sydilaxe apps (brickio's shared controls)**
- Hold the d-pad, X or Y and it repeats after 320 ms, the d-pad steadily, X / Y faster after a second and a half,
  the same as RadioScan, TrimFX, Jaffedrone, Conduit and HI5. The buttons themselves are unchanged: X up, Y down,
  B the shift key.

**New: the routing page (brickio's, as in TrimFX, RadioScan and HI5)**
- The audio pop-up's MULTICHANNEL rows (BREAK 1-4, BASS, REVERB, SENT ONES IN MIX, SAMPLER IN, REC1 IN - REC4 IN)
  become one **ROUTING** row. Left / right step its presets (MIX ONLY, STEMS, STEMS ONLY), and A opens the routing
  page: each break, the bass and the reverb on the main mix, a pair or one channel, in the mix too or out of it
  (now one by one), and each break's sampler input (MAIN IN, a pair, or now one channel).
- With STEMS, the mix follows OUT CH (before, it was fixed on 1-2). Your routing is kept: the old `routing.txt` is
  read into the page once.
- A change of routing dips the sound for 10 ms instead of clicking.

**New: live input through a break channel**
- MIX > IN on each break channel plays the interface's input through that channel's FILTER, BITS, RATE and COMP:
  THRU (all the time), GATED (opening only on the channel's hits, each as long as the slice would have played and
  shaped by GATE, ATTACK and RELEASE), CHOP (the hits play the last bar of the input as 16 slices, with PITCH,
  REV and ROLL) or DUCK (the slices play and the input dips under them). OFF by default: the sound is exactly as
  before.
- Each channel takes its own sampler's input pair (REC1 IN - REC4 IN), with a TRIM and meter on the MIX page.
  IN is kept with the pattern slots, and MIDI CC 117 / 118 set it and its trim.
- The SAMPLE stop's RESAMPLE BRKn records the channel's own sound after its effects, to keep a chopped input as
  a break.

**New: multichannel outputs (brickio 0.7.2)**
- On an interface with more than two channels (the MCHStreamer ADAT, a MixPre-6 II), MULTICHANNEL in the audio
  pop-up (hold MENU) puts each channel on an output of its own: 1-2 the mix, 3-6 breaks 1-4, 7 the bass, each mono
  by default. Each can go to the mix only, a mono channel (3-8) or a pair (3-4, 5-6, 7-8) for a stereo break, and
  stay in the mix too (the default) or leave it. The sampler records the pair chosen there. Off by default: the
  sound is exactly as before; a source whose channel the interface hasn't stays in the mix.
- Each break channel has its own sampler, with its own source and input pair (REC1 IN - REC4 IN in the pop-up, or B
  on that channel's SAMPLE stop; SAME, the default, is the sampler's pair as before). Arm several channels and they
  start on the same bar line, so one bar of four instruments on an MCHStreamer can go into four channels at once.
- The reverb can have its own output too (the REVERB row, MIX ONLY by default): on 7-8, with the sent ones out
  of the mix, every channel's send still feeds it, so a desk can rebuild the whole sound with its reverb.
- The pop-up's CLOCK row chooses the MCHStreamer's clock (its own or its ADAT input's), and CLOCK ... NOT LOCKED
  shows when that clock isn't there.
- brickio 0.7.2: per-interface buffer defaults for the MCHStreamer ADAT, MixPre-6 II, bluebox and OP-Z, and the
  newer USB audio driver fixed ("open: Invalid argument" on high-speed interfaces, and a kernel Oops).

**New: name a sample and move it into a folder**
- On the CHOP page, A on the CHOP stop opens the name pop-up for the channel's break: type a name on the on-screen
  keyboard and choose the folder (set) it goes in, one of your own or a new one you name. A recording moves out of
  `rec/` into the set; its bars stay in the file name, so it still plays in time. DIRT's own breaks stay as they are.

**Fix: the recordings come back**
- REC1-REC4 (`rec/`) load again with every set and at start-up, as they were meant to; before, they were only there
  until the app closed or the set changed.

**Change: Wi-Fi sync off with a USB audio interface**
- While a USB audio interface is connected the Wi-Fi sync is held off and, in audio mode, Wi-Fi is turned off once
  the update check is done. With the speaker and headphones it stays on as before. `CS_WIFI=1` keeps it on.

**Change: MustardOS only**
- Columbia Street is now built only for MustardOS, on the Brick (and Brick Hammer) and the Brick Pro. The TrimUI OS
  zips are no longer released; a copy installed from one won't find its update, so install the `.muxapp` instead.

**New: the Brick Pro's LEDs, each on its own**
- Both stick rings light (only the left one did): each points where its stick is pushed, the right one in the
  colour of the effect that way.
- The top bar is a stereo level meter of the sound; the L1, L2, R1 and R2 LEDs keep the tempo.

**New: logs to find clicks and tune the app**
- `log.txt` adds the performance log the other TrimUI apps have: a **STAT** line every 10 s (audio load,
  dropouts, late calls, clicks, the screen, the processor) and a **PROC** line (cpu by thread, memory, faults, how
  often the audio thread was preempted), **JUMP** lines for each click made in the app, and **HINT** lines.
- `sysinfo.txt`, a report of the system and its sound path, with PipeWire's xrun counts every 10 s.
**New: MIDI notes play the channels**
- Each channel plays from its own MIDI channel: notes on channels 1-4 play breaks 1-4's slices (note 36, C1,
  is the first slice, each note up the next), as loud as the key is struck; notes on channel 5 play the bass at
  the key's pitch, held while the key is down.

**New: the important settings by MIDI CC**
- The channel, mixer, pattern and play settings that matter most each have a MIDI CC, on any channel: CC 2
  chooses the channel (breaks 1-4 or the bass), 14-26 set its params, 27-31 its level, pan, send, mute and solo,
  85-90 the tempo and bus (BPM, MASTER, GLUE, DRIVE, VERB, VERB TONE), 102-113 its HIT, ROLL and ALT cells,
  114-116 the mute scenes and the pattern slot.
- `docs/MIDI.md` is the MIDI implementation chart.
**Fix: the black screen on MustardOS, and F1 / F2 on the Brick Pro**
- The picture is now sent to the screen opaque. Its pixels went out with their alpha (transparency) at 0, which
  TrimUI OS ignores but MustardOS's display shows, so on MustardOS nothing the app drew was visible.
- The screen wake now runs on MustardOS (the space in the app's folder, `Columbia Street`, stopped it), and the
  app makes its renderer again after the wake, and whenever SDL reports the picture lost or drawing fails.
- F1 and F2 (the two lit buttons under the screen) now play the mute scenes on a Brick Pro under MustardOS,
  which sends them as buttons 0 and 1. Volume up and down (2 and 3) only change the volume again; they had been
  read as F1 and F2.

**New: MustardOS**
- Packages for MustardOS on the Brick, Brick Hammer and Brick Pro, installed from the Archive Manager. The app
  reads MustardOS's controller, so every button (and the Brick Pro's sticks) works, and it
  updates itself from the MustardOS package.

**New on TrimUI**
- Ported from the Miyoo Mini Plus: the same sequencer and the same sound, on SDL2, the pages scaled 1.6x to
  fill the 1024x768 screen. Songs saved on the Miyoo load as they are.
- Half the Miyoo's audio delay (512-frame buffers), memory locked, the screen below the sound.
- **USB MIDI clock:** clock, START and STOP out to a drum machine or synth while it plays; clock in leads the
  tempo and phase, START / CONTINUE / STOP / song position follow it.
- **iPad over USB:** plug the Brick's bottom USB-C port into an iPad, then set **IPAD USB** in the audio pop-up to RECORD (iPad apps such as AUM or GarageBand record the Brick's output) or SAMPLE (the iPad's audio comes in as the Brick's input). MIDI runs both ways in either setting. One audio direction at a time is the Brick's hardware limit. OFF gives the port back. Tested on the Brick Pro.
- **USB audio:** a USB sound card or DAC takes over the output while it is plugged in.
- **Brick Pro:** the left stick closes the bus low-pass by hand; the right stick plays repeat 1/8, repeat 1/16,
  reverse and tape stop; L3 taps the tempo, R3 makes a new beat.
- **Updates itself** from this repo's releases, each device fetching its own package.

**From the Miyoo version — 0.3.0**
- Updates itself: a few seconds after it starts, Columbia Street asks GitHub for the latest release and, when
  there's a newer one, offers to download it and restart (A) or wait (B). The music keeps playing while it
  downloads; your song and your own breaks are kept, and a failed update changes nothing. `CS_UPDATE=0` in
  `launch.sh` turns it off.
- Mono + clock out, as on HI5: on SONG, set **OUTPUT** to **MONO+CLK** and the sound plays in mono on one side
  of the headphone jack, with clock pulses on the other to lead a Pocket Operator, Volca or other gear.
- Four break channels playing slices of sampled breaks (the Amen, four more breaks, the Amen pre-chopped and a
  jungle hit kit) and a bass channel (SUB, REESE, 808, GROWL or 20 jungle bass samples through a riff).
- Three Euclidean cells per channel: HIT, ROLL (ratchets) and ALT (reverse, octave, next or random slice, stop).
- Per break channel: FIX / WALK / GRID / RAND slice modes, pitch, fit to tempo, filter, bit depth 1-24,
  sample-rate reduction and a compressor. On the bus: glue compressor, drive, reverb, the L2 sweep and R2 +
  d-pad repeat, reverse and tape stop.
- SELECT makes a new jungle beat (R2+SELECT undoes it); 8 pattern slots switch on the bar line; Wi-Fi sync with
  HI5 and Jaffedrone.
- Your own breaks, in sets: make a folder in the app folder's `breaks/`, fill it with WAV loops (with the
  tempo in their names, e.g. `APACHE_115bpm.wav`), and pick it as a set on the CHOP page (up from BREAK, X / Y,
  then A). The curated breaks are the set `DIRT`.

If you hear crackles, set `CS_BUFFER=1024` in `launch.sh` in the app folder
(`MUOS/application/Columbia Street`). The log is written to `log.txt` in the same folder.
