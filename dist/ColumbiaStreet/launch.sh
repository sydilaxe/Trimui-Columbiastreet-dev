#!/bin/sh
# Columbia Street launcher for the TrimUI Brick, Brick Hammer and Brick Pro under MustardOS,
# run through mux_launch.sh.
# All four cores stay online, at full speed, while it plays.
cd "$(dirname "$0")"

CPU=/sys/devices/system/cpu
gov_was=$(cat $CPU/cpu0/cpufreq/scaling_governor 2>/dev/null)
for c in 0 1 2 3; do
    [ -f $CPU/cpu$c/online ] && echo 1 > $CPU/cpu$c/online 2>/dev/null
done
echo performance > $CPU/cpu0/cpufreq/scaling_governor 2>/dev/null

export LD_LIBRARY_PATH="/usr/lib:$LD_LIBRARY_PATH"

# Optional settings, before ./columbia (for example CS_BUFFER=1024 ./columbia):
#   CS_BUFFER=256      the audio buffer, if you hear crackle (brickio: AUTO, kept for each interface in audio.txt)
#   Audio mode and the newer USB audio driver are on by default (the log: "audio mode:", "driver:", and
#   LATENCY / ISSUE / SUMMARY lines for the latency and any dropouts):
#   CS_TUNE=0          no audio mode (full CPU speed, other interrupts off the audio cores; all put back on exit)
#   CS_WIFI=1          Wi-Fi (and the Wi-Fi sync) kept on with a USB audio interface too. By default it stays on with
#                      the speaker and headphones and goes off while a USB interface is connected (once the update
#                      check is done); CS_WIFI=0 has it off from the start. (Wi-Fi is only turned off in audio mode)
#   Multichannel outputs (breaks 1-4, the bass and the reverb each on its own channel, the sampler's input pair): the audio
#                      pop-up's COLUMBIA STREET'S OUTPUTS rows (hold MENU), kept in routing.txt. Off by default: the
#                      mix on OUT CH, as before
#   In audio.txt (the pop-up writes it; vendor:product as the log's "AUDIO" lines show it):
#     clock@<vendor:product>=internal|adat   the clock of an interface that has more than one (the MCHStreamer
#                      ADAT): its own, or its ADAT input's. The pop-up's CLOCK row; CLOCK ... NOT LOCKED on screen
#                      when the ADAT side has no clock
#   CS_DRIVER=builtin  the Brick's own 4.9 USB audio driver, not Linux 5.15's (snd-usb-audio-bk.ko). A run with the
#                      newer one that doesn't end cleanly writes driver-off.txt and turns it off: delete that file
#                      to try it again
#   CS_LATELOG=1       late.txt: where each late moment of a USB interface's sound came from (the run before's in
#                      late-prev.txt), for finding dropouts
#   CS_AUDIO_PATH=sdl  the old audio path (SDL, 512 frames, no input to sample from)
#   CS_REC_OFFSET=3    the sampler's input later by 3 ms (or earlier: -3), trimmed by ear
#   CS_SYNC_LATENCY=N  the output's latency in frames, for an interface whose converters add more
#   CS_MIDI_RELAY=0    following a clock, don't pass it on to the other MIDI ports
#   CS_LINK_AUDIO=0    the bottom port as the clock link alone (no leading Brick's sound for the sampler's LINK)
#   CS_RATE=44100      a lower sample rate: a little less work
#   CS_UPDATE=0        don't check GitHub for a new version
#   CS_AUDIO=internal  always the speaker and headphones (default: a USB audio device when one is plugged in)
#   CS_AUDIO=<name>    the output device whose name contains <name> (see log.txt)
#   CS_MIDI=0          no USB MIDI
#   CS_MIDI_CLOCK=0    send no MIDI clock;  CS_MIDI_FOLLOW=0  ignore MIDI clock coming in
#   CS_LINK=0          leave the bottom USB port alone (no clock link from a leading Brick)
#   CS_ROTATE=180      turn the picture, for a firmware whose screen is turned
#   CS_JOYMAP=A=1,B=0  another firmware's button numbers (also L2, R2, L3, R3, F1, F2)
#   CS_LEDS=0          leave the LEDs alone (default: F1/F2 show the mute scenes, the top bar the beat,
#                      the sticks' LEDs on the Brick Pro / the triggers' on the Brick the level)
#   CS_LOG=2           the performance log in log.txt every second (1: every 10 s, the default; 0: off).
#                      CS_SYSINFO=0: no sysinfo.txt, the system report (see sysinfo.sh)
[ "${CS_SYSINFO:-1}" != 0 ] && [ "${CS_LOG:-1}" != 0 ] && ./sysinfo.sh start columbia
# exit status 75: the app has just updated itself, so start the new version
while :; do
    ./columbia > log.txt 2>&1
    [ $? -eq 75 ] || break
done

./sysinfo.sh stop columbia

[ -n "$gov_was" ] && echo "$gov_was" > $CPU/cpu0/cpufreq/scaling_governor 2>/dev/null
