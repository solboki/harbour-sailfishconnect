# Stands in for the Telepathy channel dispatcher on a private session bus:
# records what it is asked to send instead of sending it.
import sys, dbus, dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib
DBusGMainLoop(set_as_default=True)
bus = dbus.SessionBus()
name = dbus.service.BusName('org.freedesktop.Telepathy.ChannelDispatcher', bus)
class Stub(dbus.service.Object):
    @dbus.service.method('org.freedesktop.Telepathy.ChannelDispatcher.Interface.Messages.DRAFT', in_signature='osaa{sv}u', out_signature='s')
    def SendMessage(self, account, target, message, flags):
        with open(sys.argv[1], 'a') as f:
            f.write('SendMessage account=%s target=%s flags=%d parts=%r\n' % (account, target, flags, [{str(k): (type(v).__name__, str(v)) for k, v in p.items()} for p in message]))
        return 'stub-token'
Stub(bus, '/org/freedesktop/Telepathy/ChannelDispatcher')
GLib.MainLoop().run()
