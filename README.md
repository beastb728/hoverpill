# hoverpill

A small see-through pill that lives on your Linux desktop, with a blob inside. It shows the
song that's playing, and opens into music controls, notes, copy history and a drop shelf when
you hover over it. You can also throw it.

![The pill opening, doing a sum, eating a picture, riding on a window, falling off and being thrown](docs/demo.gif)

**It needs an X11 session.** It isn't made for Wayland, which many desktops now use by default.
On those that still offer it, you can pick an Xorg session from the gear on the login screen.

- **Music:** controls for any player, switching between apps, volume per app, lyrics, a sleep timer
- **Copying:** search your last 50 copies, pin some, paste several in order, copy text off the screen
- **Files:** drop them on the pill for later, send them to your phone or get them from it
- **One box:** Ctrl+Alt+B for sums, opening apps, timers and notes
- **Focus:** a timer, and a blob that glares at you when you open YouTube
- **The blob:** hats, moods, sitting on windows. One right-click turns all of it off.

It is one small C program. It uses well under 1% of one CPU core when left alone, about 1% while
the mouse moves right next to it, and 11 to 17 MB of memory, most of it shared with other apps.

## Install

**Ubuntu 22.04 or newer, Debian 12 or newer:** download the `.deb` from the
[releases page](https://github.com/beastb728/hoverpill/releases), then:

```sh
sudo apt install ./hoverpill_*.deb
```

Open Hoverpill from your apps menu. It also starts when you log in, unless you turn it off with
the power button in its panel. Remove it with `sudo apt remove hoverpill`.

**From source:** this also needs `curl` for album covers and `pactl` for volume.

```sh
sudo apt install build-essential pkg-config libxext-dev libxfixes-dev libxrandr-dev \
  libpango1.0-dev libgdk-pixbuf-2.0-dev curl pulseaudio-utils \
  tesseract-ocr imagemagick poppler-utils zip
make install     # to ~/.local/bin
make autostart   # also start it at login
```

Remove that one with `make uninstall`. `make deb` builds the package.

## Use

| Do this | To |
| --- | --- |
| Hover | Open the panel |
| Click the song | Play / pause |
| Double-click the song | Next track |
| Scroll on the song | System volume |
| Click an app's name above the song | Switch to what that app is playing |
| Click a clipboard row | Copy it again |
| Click a row's pin | Keep it across restarts |
| Click "Write a note…" | Type a line; Enter saves, Esc stops, Ctrl+V pastes |
| Click Notes | Open `quick-notes.txt` in your Documents folder |
| Sound tab | Set each app's volume; click a name to mute it |
| Ports tab | See your local servers; click to open in the browser, or Stop |
| Drag files, links or text onto the pill | Keep them on the Shelf tab for later |
| Drag a shelf row out | Drop it into another app; click a row to open or copy it |
| Click the T button, then drag a box | Copy the text in that part of the screen |
| Drag anywhere else | Move the pill (it remembers where) |

Works with any player that supports MPRIS, such as Spotify and most browsers. When two or more
have something on, their names appear above the song. The one you pick stays until it stops and
another starts. A browser usually counts as one app, because it reports one tab at a time.
It hides while an app is fullscreen.

The Ports tab hides the random high ports that apps use privately. Databases and other
servers run by the system are listed without Stop, and clicking one copies its address.
Stop asks twice, then asks the program to quit.

The shelf holds up to 12 items, and keeps them when hoverpill restarts. It remembers where files are and
never moves or deletes them, so an item stops working if you move its file. An item leaves
the shelf once another app takes it.

Text from screen works offline and needs `tesseract-ocr`. It reads English unless you change
the `tesseract` call in the source. Esc or right-click cancels.

## Settings

The gear in the panel has four short pages: **Look** (colour, outfits, size, see-through),
**Fun**, **Panel** (which tabs there are, and the shortcut) and **Alerts**. Switching something
off also stops its background work. Type `tips` in the note box to see the first-run tips again.

## Focus timer

Click the stopwatch in the panel to start 25 minutes of focus. Scroll on it first to change
the length. The pill's border drains as time passes, then a pop-up offers a break of 5 minutes
(10 after a session of 50 minutes or more). Click the stopwatch again to stop.

**Focus guard:** if the window you're using is on its list during a focus session, the blob
glares after 3 seconds, even over a fullscreen video, and stomps about if you stay. It looks for
words like `youtube` or `reddit` in the window's title and program name. Titles are only checked,
never stored. The list is in `~/.config/hoverpill/distractions` once you change it.

## Guess the song

Off until you switch it on in settings. Each new song hides its title and cover for 10
seconds. To change that, click the seconds in settings, or scroll on that row (5 to 120).
Type your guess in the note box. Spelling mistakes, missing small words, another word order
and about half of the title are all fine. Click the cover to give up.

## Lyrics

Off until you switch it on in settings. The pill shows each line as it's sung, for songs that
[lrclib.net](https://lrclib.net) has timed lyrics for. To find them, the title and artist of
everything you play for more than a second is sent there, videos in the browser included
(unless they're over 12 minutes). Nothing else is sent.

## The blob

![Some of its colours and pages](docs/screenshot.png)

The pill is alive. It watches your mouse when it's near, bobs along for a few beats when a
song starts, naps when things are quiet, sweats when the CPU is busy, faints when a command
fails, and eats what you drop on it.

- **Throw it:** drag and let go while moving. It bounces off the screen edges.
- **Tickle it:** rub the mouse back and forth over its face.
- **Colours:** pick slime, lava, galaxy, ocean or candy in settings.
- **Poke it:** click its face. Five quick pokes and it storms off for a moment.
- **Confetti:** when a command that took a minute or more works, or one works after a failure.
- **Outfits:** headphones while music plays, glasses while you focus, a nightcap for naps, a
  Santa hat in December. Type `birthday 14 march` in the note box for a party hat that day.
  It also wears a hard hat while a local server of yours runs, a cape for half an hour after 45
  minutes of focus, and pyjamas from 1 to 5 am. Click Outfits in settings to pick a wizard,
  pirate, crown, chef, cowboy or detective hat, or a surprise one each day.
- **Windows:** let go of it on the top edge of a window and it sits there, riding along when the
  window moves. When the window closes or hides, it falls off and goes back where it lives.
- **Picky eater:** pictures make it starry-eyed, archives fill its cheeks, and anything over
  500 MB makes it burp.
- **A friend:** when two apps play at once, a second blob stands next to it. Click the friend to
  switch to the other app.
- **Serious mode:** right-click the pill, or the song in the panel, to turn all of this off.
  Right-click again to bring it back.

## Turning it off and on

Off means the program quits. Nothing keeps running, and it stays off after a restart until
you turn it on again. The copy history is emptied; the shelf, pins and notes are kept.

- **Off:** the power button in the corner of the panel, or `hoverpill --off`
- **On:** open Hoverpill from your apps menu, or `hoverpill --on`
- **Either:** the apps menu entry and `hoverpill --toggle` switch between the two. Bind
  `hoverpill --toggle` to a key in your keyboard settings for a shortcut.

Hover over a shelf row and click its dots for things to do with it:

- **Send to phone:** shows a QR code to scan on the same Wi-Fi. A small web server runs only
  while the code is up (5 minutes at most) and only answers that code's random address. It is
  plain HTTP, so on a network you don't trust, someone could watch what is sent.
- **Make smaller, convert to JPG or PNG:** for pictures. Smaller also removes location data.
- **Merge the PDFs on the shelf,** oldest first, and **zip it up.**

Results are new files next to the originals, and land on the shelf. Nothing is overwritten.

**From phone** on the Shelf tab goes the other way: scan the code, choose photos or files on the
phone, and they land on the shelf. They are saved in `From phone` in your downloads folder. The
same small server does this, only while the code is up.

## One box

Press Ctrl+Alt+B, or run `hoverpill --type`, and type. Other shortcuts are in settings, which
also says if another app already has the one you picked. A line below the box says what
Enter will do:

| Type | To |
| --- | --- |
| `(23+2)*47` | Copy the answer |
| `firefox` | Open an app |
| `25m` or `1h` | Start a focus timer |
| `sleep 30m`, `sleep off` | Fade the music out and pause it after a while |
| `paste 3`, `paste off` | Paste the last 3 copies one after another, in the order you copied them |
| `tips` | See the first-run tips again |
| `block steam`, `unblock reddit` | Change what the focus guard watches for |
| `birthday 14 march` | Get a party hat that day |
| Anything else, or `note ...` | Save a note |

Typing also searches the last 50 things you copied, while the Clipboard tab is open. Press the down
arrow to pick one and Enter to copy it, or click it.

With `paste 3`, each paste moves on to the next copy a moment later. Leave about half a second
between pastes. Copying something new ends it.

## Pop-ups

- **Downloads:** a file finishes in your downloads folder, with Open and Folder buttons.
- **Busy apps:** a program uses about a full CPU core for 2 minutes, or free memory drops
  below 8%. Close asks twice, then asks the program to quit. Ignore lasts until hoverpill
  restarts.
- **Slow commands:** a terminal command that took 15 seconds or more finishes or fails.
  This one is bash only and needs a line in `~/.bashrc`:

  ```sh
  . /usr/share/hoverpill/hoverpill.bash            # installed from the .deb
  . ~/.local/share/hoverpill/hoverpill.bash        # or from source
  ```

Click a pop-up to dismiss it. Pop-ups wait while an app is fullscreen.

While you type a note, hoverpill holds the keyboard, so other shortcuts pause. It lets go
when you finish, click elsewhere, or stop typing for a minute.

## Privacy

- Clipboard history is the last 50 text items, in memory only. The panel shows 6. **Pause** stops recording.
- Copies that a password manager marks as secret are skipped. Not all of them do this.
- Pinned snippets are saved as plain text in `~/.config/hoverpill/pins`, readable only
  by you. Don't pin passwords.
- The shelf is saved in `~/.config/hoverpill/shelf`, readable only by you. That includes text you
  drop on it. Scanned text goes to the clipboard and its history; the
  picture is never saved.
- Notes are plain text, in a file only you can read.
- Network use: downloading album covers when a player gives a web link, sending files to or from
  your phone while a QR code is up, and looking up lyrics if you switch that on. Nothing else.

## Test

`tests/run.sh` runs the real program in a nested X server with a fake player. All of it takes
about 20 minutes; `PART=1`, `2` or `3` runs a part.

## Versions

- 0.1: pill, music, copy history, pinned snippets
- 0.2: pop-ups for resource hogs, finished commands and downloads; quick note
- 0.3: port list, app volume mixer
- 0.4: drop shelf, text from screen
- 0.5: turn it off and on
- 0.6: the blob, throwing, wobble, confetti
- 0.7: settings, focus timer, outfits, guess the song
- 0.8: send to phone, file actions, one box, focus guard, colours, tickling
- 0.9: switch between players, forgiving guesses, choose the seconds
- 0.10: lyrics, sleep timer, copy search, paste in order, from phone, hats, sitting on windows, a friend
- 0.11: settings in four pages, a hello on first run
- 1.0: a package, an icon, a licence

## Licence

[MIT](LICENSE)
