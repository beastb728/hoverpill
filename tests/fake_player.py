"""A pretend MPRIS player. Takes an art URL and maybe a bus name. Logs every method call to stdout."""
import sys
import time
import dbus
import dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

PLAYER = "org.mpris.MediaPlayer2.Player"
DBusGMainLoop(set_as_default=True)
bus = dbus.SessionBus()
spare = len(sys.argv) > 2
START = time.time()
name = dbus.service.BusName("org.mpris.MediaPlayer2." + (sys.argv[2] if spare else "fake"), bus)
TRACKS = [("Midnight Drive", "The Example Band"),
          ("A Really Long Song Title That Cannot Possibly Fit In A Pill", "Someone & Others"),
          ("夜に駆ける", "テスト"),
          ("Some Artist - Blue Harbour (Official Video)", "Some Channel"),
          ('Paper Lanterns On The Hill - From "Toy Film 5"', "First Singer, Second Singer")]
if spare:
    TRACKS = [("Second Song", "Other Band"), ("Third Song", "Other Band")]


class Fake(dbus.service.Object):
    i, playing = 0, True

    def props(self):
        title, artist = TRACKS[self.i]
        return dbus.Dictionary({
            "PlaybackStatus": "Playing" if self.playing else "Paused",
            "Position": dbus.Int64(int((time.time() - START) * 1e6) if spare else 60_000_000),
            "Metadata": dbus.Dictionary({
                "xesam:title": title, "xesam:artist": dbus.Array([artist], signature="s"),
                "mpris:artUrl": sys.argv[1],
                "mpris:length": dbus.UInt64(180_000_000)}, signature="sv")}, signature="sv")

    def changed(self, what):
        print(what, flush=True)
        p = self.props()
        del p["Position"]
        self.PropertiesChanged(PLAYER, p, [])

    @dbus.service.method(dbus.PROPERTIES_IFACE, "s", "a{sv}")
    def GetAll(self, iface): return self.props()

    @dbus.service.method(dbus.PROPERTIES_IFACE, "ss", "v")
    def Get(self, iface, prop):
        return "Fake Player" if prop == "Identity" and not spare else self.props()[prop]

    @dbus.service.signal(dbus.PROPERTIES_IFACE, "sa{sv}as")
    def PropertiesChanged(self, iface, changed, invalidated): pass

    @dbus.service.method(PLAYER)
    def PlayPause(self):
        self.playing = not self.playing
        self.changed("PlayPause")

    @dbus.service.method(PLAYER)
    def Pause(self):
        self.playing = False
        self.changed("Pause")

    @dbus.service.method(PLAYER)
    def Next(self):
        self.i = (self.i + 1) % len(TRACKS)
        self.changed("Next")

    @dbus.service.method(PLAYER)
    def BrowserNext(self):
        """Changes song the way Brave does: paused, new title, new artist, playing."""
        old = TRACKS[self.i]
        self.i = (self.i + 1) % len(TRACKS)
        new = TRACKS[self.i]

        def send(status, track):
            self.playing = status
            TRACKS[self.i] = track
            self.changed("piece")
            TRACKS[self.i] = new
        steps = [(False, old), (False, (new[0], old[1])), (False, new), (True, new)]
        for n, step in enumerate(steps):
            GLib.timeout_add(1 + n * 400, lambda step=step: send(*step))

    @dbus.service.method(PLAYER)
    def Previous(self):
        self.i = (self.i - 1) % len(TRACKS)
        self.changed("Previous")


class Files(dbus.service.Object):
    """Stands in for the file manager, so "Folder" opens nothing real."""
    @dbus.service.method("org.freedesktop.FileManager1", "ass")
    def ShowItems(self, uris, startup_id): print("ShowItems", uris[0], flush=True)


files_name = dbus.service.BusName("org.freedesktop.FileManager1", bus)
Files(bus, "/org/freedesktop/FileManager1")
Fake(bus, "/org/mpris/MediaPlayer2")
GLib.MainLoop().run()
