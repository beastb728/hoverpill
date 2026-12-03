"""A GTK window to drag from and to: [two files] [text] [drop here]. Logs to stdout."""
import sys
import gi
gi.require_version("Gtk", "3.0")
gi.require_version("Gdk", "3.0")
from gi.repository import Gdk, Gtk

win = Gtk.Window(type=Gtk.WindowType.POPUP)
win.move(50, 450)
win.set_default_size(300, 100)
box = Gtk.Box(homogeneous=True)
win.add(box)


def cell(label):
    e = Gtk.EventBox()
    e.add(Gtk.Label(label=label))
    box.add(e)
    return e


def source(label, add_targets, fill):
    e = cell(label)
    e.drag_source_set(Gdk.ModifierType.BUTTON1_MASK, [], Gdk.DragAction.COPY | Gdk.DragAction.MOVE)
    add_targets(e)
    e.connect("drag-data-get", lambda w, c, data, i, t: fill(data))
    e.connect("drag-end", lambda *a: print("SENT", flush=True))
    e.connect("drag-data-delete", lambda *a: print("DELETE", flush=True))


source("files", lambda e: e.drag_source_add_uri_targets(), lambda d: d.set_uris(sys.argv[1:]))
source("text", lambda e: e.drag_source_add_text_targets(), lambda d: d.set_text("héllo shelf", -1))

target = cell("drop")
target.drag_dest_set(Gtk.DestDefaults.ALL, [], Gdk.DragAction.COPY)
target.drag_dest_add_uri_targets()
target.drag_dest_add_text_targets()
target.connect("drag-data-received", lambda w, c, x, y, data, i, t:
               print("GOT", data.get_uris() or data.get_text(), flush=True))
win.show_all()
Gtk.main()
