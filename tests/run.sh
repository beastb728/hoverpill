#!/bin/bash
# End-to-end test in a nested X server with its own D-Bus, config and fake pactl.
# Needs: Xephyr xdotool xclip imagemagick python3-dbus python3-gi
# Screenshots land in $OUT (default: a temp dir).
cd "$(dirname "$0")/.." || exit 1
if [ -z "$IN_BUS" ]; then
    export OUT=${OUT:-$(mktemp -d)} IN_BUS=1
    exec dbus-run-session -- "$0" "$@"
fi
export XDG_CONFIG_HOME=$OUT/config DISPLAY=:77
rm -rf "$XDG_CONFIG_HOME"; mkdir -p "$OUT/bin" "$XDG_CONFIG_HOME"
printf '#!/bin/sh\necho "$@" >> "%s/pactl.log"\n[ "$1" = get-sink-volume ] && echo "Volume: front-left: 32768 /  50%% / -18 dB"\nexit 0\n' "$OUT" > "$OUT/bin/pactl"
chmod +x "$OUT/bin/pactl"; export PATH=$OUT/bin:$PATH; : > "$OUT/pactl.log"
DISPLAY=${HOST_DISPLAY:-:0} Xephyr :77 -screen 900x700 -ac -no-host-grab >/dev/null 2>&1 &
trap 'kill $(jobs -p) 2>/dev/null' EXIT
sleep 1.5
xsetroot -solid '#b9c4cf'
convert -size 300x300 gradient:'#ff5a36'-'#5b1fa8' "$OUT/art.png"
python3 tests/fake_player.py "${ART_URL:-file://$OUT/art.png}" > "$OUT/player.log" & sleep 1
xdotool mousemove 100 600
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

# panel is x 280..620, y 8.., rows start at y 120, 28px each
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
click 380 190;                        ok "row copies again"           '[ "$(get)" = "first copy" ]'
click 596 190;                        ok "pin is saved"               'grep -q "first copy" "$PINS"'
ok "pins file is private"             '[ $(stat -c %a "$PINS") = 600 ]'
sleep 1.5; at 400 160; shot 5-pinned
click 590 107;                        ok "clear keeps pins"           'grep -q "first copy" "$PINS"'
click 530 107; put 'while paused'; sleep 0.3; shot 6-paused
click 530 107
head -c 300000 /dev/zero | tr '\0' a | xclip -selection clipboard -i; sleep 0.5
ok "survives a huge copy"             'kill -0 $PILL'
printf '\xff\xfe' | xclip -selection clipboard -i; sleep 0.3
ok "survives invalid text"            'kill -0 $PILL'
at 100 600; sleep 1.5
xdotool mousemove 450 20 mousedown 1; sleep 0.05
for y in 200 400 600 670; do xdotool mousemove 450 $y; sleep 0.05; done
xdotool mouseup 1; sleep 0.3
ok "drag saves position"              '[ -s "$XDG_CONFIG_HOME/hoverpill/position" ]'
at 450 672; sleep 1.2; shot 7-bottom
at 100 100; sleep 4.5
state() { xwininfo -name hoverpill | grep -c IsViewable; }
xclock 2>/dev/null & sleep 0.5; W=$(xdotool search --class xclock | tail -1)
xprop -root -f _NET_ACTIVE_WINDOW 32x -set _NET_ACTIVE_WINDOW "$W"
xprop -id "$W" -f _NET_WM_STATE 32a -set _NET_WM_STATE _NET_WM_STATE_FULLSCREEN; sleep 0.4
ok "hides for fullscreen apps"        '[ -n "$W" ] && [ $(state) = 0 ]'
xprop -id "$W" -remove _NET_WM_STATE; sleep 0.4
ok "comes back afterwards"            '[ $(state) = 1 ]'
kill %%; sleep 0.3
ok "second copy refuses to start"     './hoverpill 2>&1 | grep -q "already running"'
kill $PILL; wait $PILL 2>/dev/null; ./hoverpill 2>> "$OUT/stderr.log" & PILL=$!
sleep 1; at 450 672; sleep 1; shot 8-restarted
at 100 100; sleep 5
t0=$(awk '{print $14+$15}' /proc/$PILL/stat); w0=$(awk '/ctxt/{s+=$2}END{print s}' /proc/$PILL/status)
sleep 5
t1=$(awk '{print $14+$15}' /proc/$PILL/stat); w1=$(awk '/ctxt/{s+=$2}END{print s}' /proc/$PILL/status)
ok "idle: no CPU, $((w1 - w0)) wakeups in 5s" '[ $t0 = $t1 ] && [ $((w1 - w0)) -le 1 ]'
grep -E '^(Rss|Pss|Private_Dirty|Private_Clean):' /proc/$PILL/smaps_rollup
ok "nothing on stderr"                '[ ! -s "$OUT/stderr.log" ]'
echo "screenshots: $OUT"
exit $((fails > 0))
