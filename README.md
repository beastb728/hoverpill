# hoverpill

A small see-through pill that floats on your Linux desktop. It shows the current
song, and opens into music controls and clipboard history when you hover over it.

![hoverpill](docs/screenshot.png)

Written in C. It sleeps until something happens, so it uses no CPU when idle.
Measured on Ubuntu 22.04: about 17 MB resident, of which about 2 MB is its own
and the rest is libraries shared with other apps.

## Use

| Do this | To |
| --- | --- |
| Hover | Open the panel |
| Click the song | Play / pause |
| Double-click the song | Next track |
| Scroll on the song | System volume |
| Click a clipboard row | Copy it again |
| Click a row's pin | Keep it across restarts |
| Drag | Move the pill (it remembers where) |

Works with any player that supports MPRIS, such as Spotify and most browsers.
It hides while an app is fullscreen.

## Install

Needs an X11 session (not Wayland), plus `curl` for web album art and `pactl` for volume.

```sh
sudo apt install build-essential pkg-config libxext-dev libxfixes-dev libxrandr-dev \
  libpango1.0-dev libgdk-pixbuf-2.0-dev curl pulseaudio-utils
make install     # to ~/.local/bin
make autostart   # also start it at login
```

Quit with `pkill -x hoverpill`. Remove with `make uninstall`.

## Privacy

- Clipboard history is the last 6 text items, in memory only. **Pause** stops recording.
- Copies that a password manager marks as secret are skipped. Not all of them do this.
- Pinned snippets are saved as plain text in `~/.config/hoverpill/pins`, readable only
  by you. Don't pin passwords.
- The only network use is downloading album covers when a player gives a web link.

## Test

`tests/run.sh` runs the real program in a nested X server with a fake player.

## Plan

- [x] 0.1: pill, music, copy history, pinned snippets
- [ ] 0.2: pop-ups for resource hogs, finished commands and downloads; quick note
- [ ] 0.3: port list, app volume mixer
- [ ] 0.4: drop shelf, text from screen
