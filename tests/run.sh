#!/bin/bash
# End-to-end test in a nested X server with its own D-Bus, config and fake pactl.
# Needs: Xephyr xinput xdotool xclip imagemagick python3-dbus python3-gi
# Screenshots land in $OUT (a new folder inside it each run; default /tmp).
cd "$(dirname "$0")/.." || exit 1
if [ -z "$IN_BUS" ]; then
    [ -n "$OUT" ] && mkdir -p "$OUT"
    OUT=$(mktemp -d "${OUT:-/tmp}/hoverpill-test.XXXXXX") || exit 1
    export OUT IN_BUS=1
    exec dbus-run-session -- "$0" "$@"
fi
export XDG_CONFIG_HOME=$OUT/config DISPLAY=:77
mkdir -p "$OUT/bin" "$XDG_CONFIG_HOME"
printf '#!/bin/sh\necho "$@" >> "%s/pactl.log"\n[ "$1" = get-sink-volume ] && echo "Volume: front-left: 32768 /  50%% / -18 dB"\nexit 0\n' "$OUT" > "$OUT/bin/pactl"
chmod +x "$OUT/bin/pactl"; export PATH=$OUT/bin:$PATH; : > "$OUT/pactl.log"
DISPLAY=${HOST_DISPLAY:-:0} Xephyr :77 -screen 900x700 -ac -no-host-grab >/dev/null 2>&1 &
trap 'kill $(jobs -p) 2>/dev/null' EXIT
sleep 1.5
xsetroot -solid '#b9c4cf'
# your real mouse and keyboard must not leak in; xdotool uses separate XTEST devices
for d in mouse keyboard; do xinput disable "Xephyr virtual $d"; done
convert -size 300x300 gradient:'#ff5a36'-'#5b1fa8' "$OUT/art.png"
python3 tests/fake_player.py "${ART_URL:-file://$OUT/art.png}" > "$OUT/player.log" & sleep 1
xdotool mousemove 100 600
# Never touch the real home, real processes or real apps.
export HOME=$OUT/home; mkdir -p "$HOME/dl" "$HOME/docs"
printf 'XDG_DOWNLOAD_DIR="$HOME/dl"\nXDG_DOCUMENTS_DIR="$HOME/docs"\n' > "$XDG_CONFIG_HOME/user-dirs.dirs"
export HOVERPILL_TEST_ONLY=hogtest HOVERPILL_TEST_POLL=1
printf '#!/bin/sh\necho "$@" >> "%s/open.log"\n' "$OUT" > "$OUT/bin/xdg-open"; chmod +x "$OUT/bin/xdg-open"
: > "$OUT/open.log"; cp "$(command -v yes)" "$OUT/bin/hogtest"
./hoverpill 2> "$OUT/stderr.log" & PILL=$!

fails=0
ok() { if eval "$2"; then echo "ok    $1"; else echo "FAIL  $1"; fails=$((fails + 1)); fi; }
shot() { import -window root "$OUT/$1.png"; }
calls() { grep -c "^$1$" "$OUT/player.log"; }
at() { xdotool mousemove "$1" "$2"; sleep 0.1; }
click() { at "$1" "$2"; xdotool click 1; sleep 0.5; }
put() { printf "$1" | xclip -selection clipboard -i; sleep 0.4; }
get() { timeout 2 xclip -selection clipboard -o; }
PINS=$XDG_CONFIG_HOME/hoverpill/pins

# panel is x 280..620, y 8.., rows start at y 154, 28px each
sleep 1; shot 1-song-change
sleep 3.5; shot 2-idle
put 'first copy'; put 'git commit -m "héllo"'; shot 3-copied; put 'two\nlines'
at 450 20; sleep 1; shot 4-open
click 561 48;                         ok "play button pauses"         '[ $(calls PlayPause) = 1 ]'
click 591 48;                         ok "next button skips"          '[ $(calls Next) = 1 ]'
click 531 48;                         ok "previous button"            '[ $(calls Previous) = 1 ]'
click 380 40;                         ok "click on card toggles"      '[ $(calls PlayPause) = 2 ]'
at 380 40; xdotool click --repeat 2 --delay 60 1; sleep 0.6
ok "double-click skips only"          '[ $(calls Next) = 2 ] && [ $(calls PlayPause) = 2 ]'
xdotool click 4; sleep 0.4;           ok "scroll raises volume"       'grep -q "set-sink-volume @DEFAULT_SINK@ 55%" "$OUT/pactl.log"'
click 380 224;                        ok "row copies again"           '[ "$(get)" = "first copy" ]'
click 596 224;                        ok "pin is saved"               'grep -q "first copy" "$PINS"'
ok "pins file is private"             '[ $(stat -c %a "$PINS") = 600 ]'
sleep 1.5; at 400 194; shot 5-pinned
click 590 141;                        ok "clear keeps pins"           'grep -q "first copy" "$PINS"'
click 530 141; put 'while paused'; sleep 0.3; shot 6-paused
click 530 141
head -c 300000 /dev/zero | tr '\0' a | xclip -selection clipboard -i; sleep 0.5
ok "survives a huge copy"             'kill -0 $PILL'
printf '\xff\xfe' | xclip -selection clipboard -i; sleep 0.3
ok "survives invalid text"            'kill -0 $PILL'
at 100 600; sleep 3
# --- pop-ups. Card is x 280..620 from y 8; buttons at y 62..88: left ~490, right ~570
NOTES=$HOME/docs/quick-notes.txt
D=$HOME/dl
height() { import -window root -crop 1x300+450+0 +repage -depth 8 txt:- | grep -vcE '#B9C4CF|#000000|^# '; }
key() { xdotool key --delay 30 "$@"; sleep 0.2; }
away() { at 100 600; sleep "${1:-1.2}"; }

at 450 20; sleep 1; click 380 110
xdotool type --delay 25 'buy milk & eggs'; sleep 0.3; shot 9-note
key Return;                           ok "note is saved"              'grep -q "  buy milk & eggs$" "$NOTES"'
click 380 110; xdotool type 'oops'; away
ok "panel stays while typing"         '[ $(height) -gt 120 ]'
key Escape; sleep 1.5
ok "escape saves nothing"             '! grep -q oops "$NOTES"'
ok "escape closes the panel"          '[ $(height) -lt 60 ]'
put 'pasted bit'; at 450 20; sleep 1; click 380 110; key ctrl+u ctrl+v; key Return
ok "ctrl+v pastes into a note"        'grep -q "  pasted bit$" "$NOTES"'
click 602 110;                        ok "notes button opens the file" 'grep -q quick-notes "$OUT/open.log"'
away 4

echo data > "$D/report.pdf.crdownload"; sleep 1
ok "partial download is quiet"        '[ $(height) -lt 60 ]'
mv "$D/report.pdf.crdownload" "$D/report.pdf"; sleep 1.5; shot 10-download
ok "finished download pops up"        '[ $(height) -gt 70 ]'
click 570 75;                         ok "open button"                'grep -q "dl/report.pdf" "$OUT/open.log"'
away
mv "$D/report.pdf" "$D/renamed.pdf"; echo more >> "$D/renamed.pdf"; sleep 1.2
ok "renames and edits are quiet"      '[ $(height) -lt 60 ]'
: > "$D/fox.zip"; echo x > "$D/fox.AbC.zip.part"; mv -f "$D/fox.AbC.zip.part" "$D/fox.zip"; sleep 1.5
click 490 75;                         ok "folder button"              'grep -q "ShowItems.*fox.zip" "$OUT/player.log"'
away
for i in 1 2 3 4 5; do echo $i > "$D/f$i"; done; sleep 1.5; shot 11-many
click 340 40; away

cat > "$OUT/rc" <<RC
PS1='$ '; HISTCONTROL=ignoreboth; HOVERPILL_SLOW=1; PROMPT_COMMAND='LAST=\$?'
. "$PWD/shell/hoverpill.bash"
RC
printf '#!/bin/sh\nprintf "%%s|" "$@" >> "%s/done.log"; echo >> "%s/done.log"\nexec "%s/hoverpill" "$@"\n' "$OUT" "$OUT" "$PWD" > "$OUT/bin/hoverpill"
chmod +x "$OUT/bin/hoverpill"; : > "$OUT/done.log"
printf '%s\n' 'true' 'sleep 2.2; (exit 3)' 'echo kept=$LAST' 'echo quick' |
    bash --rcfile "$OUT/rc" -i > "$OUT/shell.log" 2>&1
sleep 1.2; shot 12-command
ok "only the slow command is reported" '[ $(wc -l < "$OUT/done.log") = 1 ] && grep -qE "^--done\|3\|[0-9]+\|sleep 2.2; \(exit 3\)\|" "$OUT/done.log"'
ok "exit code still reaches prompt"   'grep -q "kept=3" "$OUT/shell.log"'
ok "finished command pops up"         '[ $(height) -gt 45 ]'
click 340 40; away

hogtest > /dev/null & HOG=$!; sleep 11.5; shot 13-hog
click 570 75; shot 14-sure
ok "close asks first"                 'kill -0 $HOG 2>/dev/null'
click 570 75;                         ok "second click closes it"     '! kill -0 $HOG 2>/dev/null'
away 4
xdotool mousemove 450 20 mousedown 1; sleep 0.05
for y in 200 400 600 670; do xdotool mousemove 450 $y; sleep 0.05; done
xdotool mouseup 1; sleep 0.3
ok "drag saves position"              '[ -s "$XDG_CONFIG_HOME/hoverpill/position" ]'
at 450 672; sleep 1.2; shot 7-bottom
at 100 100; sleep 4.5
state() { xwininfo -name hoverpill | grep -c IsViewable; }
xclock 2>/dev/null & CLOCK=$!; sleep 0.5; W=$(xdotool search --class xclock | tail -1)
xprop -root -f _NET_ACTIVE_WINDOW 32x -set _NET_ACTIVE_WINDOW "$W"
xprop -id "$W" -f _NET_WM_STATE 32a -set _NET_WM_STATE _NET_WM_STATE_FULLSCREEN; sleep 0.4
ok "hides for fullscreen apps"        '[ -n "$W" ] && [ $(state) = 0 ]'
xprop -id "$W" -remove _NET_WM_STATE; sleep 0.4
ok "comes back afterwards"            '[ $(state) = 1 ]'
kill $CLOCK; sleep 0.3
ok "second copy refuses to start"     './hoverpill 2>&1 | grep -q "already running"'
kill $PILL; wait $PILL 2>/dev/null; unset HOVERPILL_TEST_POLL; ./hoverpill 2>> "$OUT/stderr.log" & PILL=$!
sleep 1; at 450 672; sleep 1; shot 8-restarted
at 100 100; sleep 5
t0=$(awk '{print $14+$15}' /proc/$PILL/stat); w0=$(awk '/ctxt/{s+=$2}END{print s}' /proc/$PILL/status)
sleep 5
t1=$(awk '{print $14+$15}' /proc/$PILL/stat); w1=$(awk '/ctxt/{s+=$2}END{print s}' /proc/$PILL/status)
ok "idle: no CPU, $((w1 - w0)) wakeups in 5s" '[ $t0 = $t1 ] && [ $((w1 - w0)) -le 8 ]'
grep -E '^(Rss|Pss|Private_Dirty|Private_Clean):' /proc/$PILL/smaps_rollup
kill $PILL; wait $PILL 2>/dev/null
hogtest | sleep 8 & # exists but does nothing; any amount of free memory now counts as low
HOVERPILL_TEST_POLL=1 HOVERPILL_TEST_LOW_MEM=101 ./hoverpill 2>> "$OUT/stderr.log" & PILL=$!
sleep 3.5; shot 15-memory
ok "low memory pops up"               '[ $(import -window root -crop 1x300+450+400 +repage -depth 8 txt:- | grep -vcE "#B9C4CF|#000000|^# ") -gt 70 ]'
ok "nothing on stderr"                '[ ! -s "$OUT/stderr.log" ]'
echo "screenshots: $OUT"
exit $((fails > 0))
