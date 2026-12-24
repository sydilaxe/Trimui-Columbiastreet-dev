#!/bin/sh
# The self-update end to end, without the internet (make update-test; CI runs it).
#
# lib/brickio/tools/fake_github.py serves a v9.9.9 release the way GitHub does: the API's JSON, a
# ~1000-character signed redirect, then the MustardOS package (.muxapp, a zip).
# build/cs_update installs it over an older app folder, as the app does when you press
# A. First, the same release with a damaged zip must fail and leave the folder as it was.
set -eu

T=build/update-test

# the certificates the updater checks GitHub with are compiled in, and load
n=$(build/cs_update --certs | sed -n 's/^certificates compiled in: //p')
test "${n:-0}" -gt 100 || { echo "update test: the compiled-in certificates didn't load ($n)"; exit 1; }
PORT=${PORT:-8767}
rm -rf $T
mkdir -p "$T/rel/Columbia Street/breaks/CHOP" "$T/rel/Columbia Street/breaks/DIRT/JUNGLE" $T/bad $T/app/breaks

# the release: launch.sh, mux_launch.sh and friends, a binary, a loop, a pre-chopped
# bank, and a columbia.sav that must never reach the user's folder
R="$T/rel/Columbia Street"
cp dist/ColumbiaStreet/launch.sh dist/mustardos/mux_launch.sh "$R/"
cp build/cs_update "$R/columbia"
echo 9.9.9 > "$R/VERSION"
head -c 300000 /dev/urandom > "$R/breaks/LOOP_150bpm.wav"
head -c 20000 /dev/urandom > "$R/breaks/CHOP/001.wav"
head -c 20000 /dev/urandom > "$R/breaks/DIRT/JUNGLE/001.wav" # a set's pre-chopped bank, a level deeper
echo theirs > "$R/columbia.sav"
Z=ColumbiaStreet-mustardos-brick.muxapp
(cd $T/rel && zip -qr $Z "Columbia Street")

# the device's folder: an older version, the user's song and break, and one sample
# that's already the same as the release's (dated 2001, so we can tell it's left alone)
A=$T/app
echo old > $A/mux_launch.sh
echo old > $A/columbia
echo old > $A/launch.sh
echo 0.1.0 > $A/VERSION
echo mine > $A/columbia.sav
head -c 1000 /dev/urandom > $A/breaks/MINE_120bpm.wav
cp "$R/breaks/LOOP_150bpm.wav" $A/breaks/
touch -t 200101010000 $A/breaks/LOOP_150bpm.wav

# the same release with its zipped binary damaged (the CRC check must catch it)
cp $T/rel/$Z $T/bad/
off=$(python3 -c '
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1]); i = z.getinfo("Columbia Street/columbia")
print(i.header_offset + 30 + len(i.filename) + len(i.extra) + i.compress_size // 2)' $T/bad/$Z)
printf 'XXXXXXXX' | dd of=$T/bad/$Z bs=1 seek="$off" conv=notrunc 2>/dev/null

python3 lib/brickio/tools/fake_github.py $T/rel --port $PORT --tag v9.9.9 --asset $Z &
good=$!
python3 lib/brickio/tools/fake_github.py $T/bad --port $((PORT + 1)) --tag v9.9.9 --asset $Z &
bad=$!
# the same release over HTTPS, with a certificate of its own making: not one the app may trust
openssl req -x509 -newkey rsa:2048 -nodes -days 2 -subj /CN=127.0.0.1 -keyout $T/self.key -out $T/self.crt 2>/dev/null
python3 lib/brickio/tools/fake_github.py $T/rel --port $((PORT + 2)) --tag v9.9.9 --asset $Z --tls $T/self.crt $T/self.key &
self=$!
trap 'kill $good $bad $self 2>/dev/null || true' EXIT
for i in $(seq 1 50); do
    curl -s -o /dev/null http://127.0.0.1:$PORT/latest.json && curl -s -o /dev/null http://127.0.0.1:$((PORT + 1))/latest.json && curl -sk -o /dev/null https://127.0.0.1:$((PORT + 2))/latest.json && break
    sleep 0.1
done

fail() { echo "update test: $*" >&2; exit 1; }

cp -r $A $T/before
# a server whose certificate no CA the app carries has signed: the app can't tell whose it is, and won't take it
mkdir -p $T/selfsigned
if out=$(CS_UPDATE_API=https://127.0.0.1:$((PORT + 2))/latest.json build/cs_update $T/selfsigned 2>&1); then
    fail "an update was taken from a server it couldn't check"
fi
echo "$out" | grep -q "certificate not trusted" || fail "a server it couldn't check: $out"
test -z "$(ls $T/selfsigned)" || fail "something was installed from a server it couldn't check"
echo "update test: a server it can't check is refused"

if CS_UPDATE_API=http://127.0.0.1:$((PORT + 1))/latest.json build/cs_update $A; then
    fail "a damaged zip was installed"
fi
diff -r $T/before $A >/dev/null || fail "a failed update changed the app folder"
echo "update test: a damaged zip is refused and changes nothing"

CS_UPDATE_API=http://127.0.0.1:$PORT/latest.json build/cs_update $A
cmp -s $A/columbia "$R/columbia" || fail "the binary wasn't replaced"
test -x $A/columbia || fail "the binary isn't executable"
cmp -s $A/launch.sh "$R/launch.sh" || fail "launch.sh wasn't replaced"
cmp -s $A/mux_launch.sh "$R/mux_launch.sh" || fail "mux_launch.sh wasn't replaced"
test -x $A/mux_launch.sh || fail "mux_launch.sh isn't executable"
test "$(cat $A/VERSION)" = 9.9.9 || fail "VERSION isn't 9.9.9"
cmp -s $A/breaks/CHOP/001.wav "$R/breaks/CHOP/001.wav" || fail "the pre-chopped bank's folder wasn't made"
cmp -s $A/breaks/DIRT/JUNGLE/001.wav "$R/breaks/DIRT/JUNGLE/001.wav" || fail "a set's pre-chopped bank wasn't installed"
test "$(cat $A/columbia.sav)" = mine || fail "the user's song was overwritten"
test -f $A/breaks/MINE_120bpm.wav || fail "the user's break is gone"
test "$(date -r $A/breaks/LOOP_150bpm.wav +%Y)" = 2001 || fail "an unchanged sample was rewritten"
test -z "$(find $A -name '*.new')" || fail ".new files were left behind"
echo "update test: installed v9.9.9 (the .muxapp) over v0.1.0, kept the song and the user's break, skipped the unchanged sample"
