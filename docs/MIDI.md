# Columbia Street MIDI implementation chart

Columbia Street reads and sends MIDI over USB: plug a class-compliant drum machine, sequencer, controller or
interface into the TrimUI's USB host port (the Brick's top USB-C, through an OTG adapter or hub). Ports are found as
they are plugged in. Everything below works from any page.

## Summary

| Function | Transmitted | Recognized | Remarks |
|---|---|---|---|
| Basic channel | 1-5, or 10 and 5 | 1-5 notes, 1-16 the rest | Notes: channels 1-4 play breaks 1-4, channel 5 the bass. CCs and clock are heard on any channel. Out (NOTES OUT in the SONG page's MIDI pop-up, OFF by default): CH 1-5 the same channels; GM DRUMS the breaks on 10, the bass on 5. |
| Mode | none | Omni off for notes, omni on for the rest | |
| Note number | 36-127 when NOTES OUT is on | 0-127 | Channels 1-4: note 36 (C1) plays the break's first slice, each note up the next, round again past the last. Channel 5: the bass at the key's pitch, held while the key is; on the BASS page's riff notes, each note also goes into the USER riff, one after the other. Out: the same (CH 1-5), or on GM DRUMS kick 36, snare 38, hats 42 by what the slice sounds like; the bass held as long as it sounds. |
| Velocity: note on | yes | yes | Channels 1-4: how loud the slice plays. Out: 127, an accent's depth softer off the accents. |
| Velocity: note off | 64 | no | Out: every note is let go, at the latest at STOP. |
| Aftertouch | none | no | |
| Pitch bend | none | no | |
| Control change | none | yes | The settings in the CC table below. |
| Program change | none | yes | 1-10 load the pattern slots A-J, on any channel, as A on the SONG page does: at the next SWITCH ON while playing, and the chain and the JOURNEY let go. An empty slot changes nothing; 11-128 are ignored. `CS_MIDI_PROGRAM=0` in `launch.sh` ignores them all. |
| System exclusive | none | no | |
| Song position | none | yes | Places the sequencer, in 16ths. |
| Song select | none | no | |
| Clock | yes | yes | Out: 24 a quarter note while it plays and no clock comes in, timed to the sound as it is heard. In: the tempo follows it, and its phase is held by trimming the playback speed. `CS_MIDI_CLOCK=0` sends none; `CS_MIDI_FOLLOW=0` ignores it. |
| Start, Continue, Stop | yes | yes | Out with the sequencer. In: START from the top, CONTINUE from where it stopped, STOP. |
| Active sensing | none | no | |
| All notes off, all sound off | none | no | |
| Reset | none | no | |

`CS_MIDI=0` in `launch.sh` turns MIDI off.

## Notes

| Channel | Plays | Notes |
|---|---|---|
| 1-4 | Break channels 1-4 | Note 36 (C1) is the first slice, 37 the second and so on, round again past the last slice (a 16-slice break repeats every 16 notes). The slice plays at the channel's PITCH, as loud as the key is struck. |
| 5 | The bass | The key's pitch, with the channel's wave and filter, held while the key is down. A key played while another is held glides to it (the GLIDE setting). |

The notes play over the pattern, whether or not the sequencer is running. A muted channel stays silent. Each note
starts on the exact moment it came in, a fixed time later (the sound buffer and the output's own delay), so playing
keeps its feel at any buffer size.

## Settings by CC

The important channel, mixer, pattern and play settings, all on one channel (any channel is heard). A CC's 0-127
spans the setting's whole range; an on / off setting is on from 64. The channel settings act on the channel CC 2
chooses (breaks 1-4, or the bass): CC 14-26 are its params in the order below, so their meaning depends on
whether a break channel or the bass is chosen. The CC numbers are ones MIDI leaves free, in blocks: 14-31 the
channel, 85-90 the tempo and bus, 102-113 the channel's cells, 114-116 the scenes and pattern slot, 117-118 the
channel's live input (IN and its TRIM). Then, as they came: 3, 9 and 119 the fill (a press plays it, its length and
style), 12 and 13 the bass's VOWEL and TALK (whichever channel is chosen), 75-79 the channel's accents and chances, 80 the chain, 81 and 82 the remix (a press plays it, its style), 83 mutate (a press), and the PERFORM page's 91-95: the double drop in or out, ENERGY, the JOURNEY on or off, the anchor dropped and back to it (presses).
A press is a CC going to 64 or over from under it: a button sending 127, then 0. The styles' own settings are
set in their pop-ups on the SONG page, not by CC. On a channel on the step sequencer (the PATTERN page's SEQUENCER
pop-up), the steps set are what plays: its cells' ON (and CC 75, ACC) do nothing, and HITS spreads that many evenly
over the steps. With REC on (the PADS pop-up, L2 + R1), the notes coming in on channels 1-5 also go into that
channel's steps where they were heard, each with its slice (or the bass's note) locked.

<!-- cc table -->
| CC | Setting | Range |
|---|---|---|
| 2 | CHANNEL: the one the channel CCs act on | 0-25 BREAK 1, 26-50 BREAK 2, 51-76 BREAK 3, 77-101 BREAK 4, 102-127 BASS |
| 3 | FILL: plays it, or calls it off | 64-127 after 0-63: a press (a button sending 127, then 0) |
| 9 | FILL length | 0-42 HALF, 43-85 BAR, 86-127 2BARS |
| 12 | BASS VOWEL, whichever the channel | 0 to 100 |
| 13 | BASS TALK, whichever the channel | 0 to 100 |
| 14 | Channel param 1 | breaks: BREAK (what is loaded); bass: WAVE (what is loaded) |
| 15 | Channel param 2 | breaks: SLICE (what is loaded); bass: ROOT 0 to 11 |
| 16 | Channel param 3 | breaks: MODE 0 to 8; bass: OCTAVE 0 to 3 |
| 17 | Channel param 4 | breaks: RANGE 1 to the break's slices, then ALL; bass: RIFF (what is loaded) |
| 18 | Channel param 5 | breaks: PITCH -24 to 24; bass: LENGTH 1 to 17 |
| 19 | Channel param 6 | breaks: FIT 0 to 2; bass: GLIDE 0 to 100 |
| 20 | Channel param 7 | breaks: LENGTH 5 to 100; bass: CUTOFF 0 to 100 |
| 21 | Channel param 8 | breaks: ROLL 0 to 4; bass: RESO 0 to 100 |
| 22 | Channel param 9 | breaks: ALT 0 to 5; bass: WIDTH 0 to 100 |
| 23 | Channel param 10 | breaks: FILTER -50 to 50; bass: DRIVE 0 to 100 |
| 24 | Channel param 11 | breaks: BITS 1 to 24; bass: ROLL 0 to 4 |
| 25 | Channel param 12 | breaks: RATE 0 to 40; bass: ALT 0 to 4 |
| 26 | Channel param 13 | breaks: COMP 0 to 100; bass: ENV -100 to 100 |
| 27 | Channel LEVEL | 0 to 100 |
| 28 | Channel PAN | -100 to 100 |
| 29 | Channel SEND (reverb) | 0 to 100 |
| 30 | Channel MUTE | 0-63 off, 64-127 on |
| 31 | Channel SOLO | 0-63 off, 64-127 on |
| 70 | Channel filter: its LFO | breaks: LFO 0 to 8; bass: WOBBLE 0 to 8 |
| 71 | Channel filter: its resonance | breaks: RESO 0 to 100; bass: RESO 0 to 100 |
| 72 | Channel filter: its envelope | breaks: ENV -100 to 100; bass: ENV -100 to 100 |
| 73 | Channel filter: its envelope | breaks: DECAY 0 to 100; bass: DECAY 0 to 100 |
| 74 | Channel filter: its LFO's depth | breaks: DEPTH 0 to 100; bass: DEPTH 0 to 100 |
| 75 | Channel ACC (the accent cell) | 0-63 off, 64-127 on |
| 76 | Channel ACC DEPTH (how much softer off the accents) | 0 to 100 |
| 77 | Channel HIT cell PROB (the chance its hits play) | 5% to 100% |
| 78 | Channel ROLL cell PROB (the chance its hits play) | 5% to 100% |
| 79 | Channel ALT cell PROB (the chance its hits play) | 5% to 100% |
| 80 | CHAIN (on the SONG page) | 0-63 off, 64-127 on |
| 81 | REMIX: plays it, or calls it off | 64-127 after 0-63: a press |
| 82 | REMIX STYLE | 0-21 FUNK, 22-42 CHOPS, 43-63 HALF, 64-85 DUB, 86-106 SWAP, 107-127 REVERSE |
| 83 | MUTATE: a few small changes to the pattern | 64-127 after 0-63: a press |
| 85 | BPM | 40 to 250 |
| 86 | MASTER | 0 to 100 |
| 87 | GLUE | 0 to 100 |
| 88 | DRIVE | 0 to 100 |
| 89 | VERB (reverb time) | 0 to 100 |
| 90 | VERB TONE | 0 to 100 |
| 91 | DOUBLE DROP (the PERFORM page's) | 0-63 off, 64-127 on |
| 92 | ENERGY (the PERFORM page's) | 0 -100, 64 0 (as it is), 127 +100 |
| 93 | JOURNEY (the PERFORM page's) | 0-63 off, 64-127 on |
| 94 | ANCHOR: dropped here | 64-127 after 0-63: a press |
| 95 | Back to the ANCHOR (and out again) | 64-127 after 0-63: a press |
| 102 | Channel HIT cell ON | 0-63 off, 64-127 on |
| 103 | Channel HIT cell STEPS | 1 to 32 |
| 104 | Channel HIT cell HITS | 0 to its steps |
| 105 | Channel HIT cell ROTATE | 0 to its steps - 1 |
| 106 | Channel ROLL cell ON | 0-63 off, 64-127 on |
| 107 | Channel ROLL cell STEPS | 1 to 32 |
| 108 | Channel ROLL cell HITS | 0 to its steps |
| 109 | Channel ROLL cell ROTATE | 0 to its steps - 1 |
| 110 | Channel ALT cell ON | 0-63 off, 64-127 on |
| 111 | Channel ALT cell STEPS | 1 to 32 |
| 112 | Channel ALT cell HITS | 0 to its steps |
| 113 | Channel ALT cell ROTATE | 0 to its steps - 1 |
| 114 | Scene M1 | 0-63 off, 64-127 on (if saved) |
| 115 | Scene M2 | 0-63 off, 64-127 on (if saved) |
| 116 | Pattern SLOT | 0-12 A, 13-25 B ... 116-127 J (saved slots; at the next SWITCH ON while playing) |
| 117 | Channel IN (live input; breaks only) | 0-18 OFF, 19-36 THRU, 37-54 GATED, 55-73 CHOP, 74-91 DUCK, 92-109 RING, 110-127 GMIX |
| 118 | Channel IN TRIM (breaks only) | -24 to 12 dB |
| 119 | FILL STYLE | 0-25 DRUMMER, 26-51 CHOPS, 52-76 DROP, 77-102 ROLL-UP, 103-127 TAPE |
<!-- end cc table -->
