#!/usr/bin/env python3
# Stands in for Flatpak's system helper and for polkit on the system bus of a
# flow (see start_system_helper() in run.sh), so that the store installs for
# the whole system there. Everything is allowed and nothing is done: a call is
# answered as if it had worked, but for those of METHOD, which wait for ever,
# as a call does while polkit asks for a password.
#
# usage: system-helper.py METHOD
#
# Prints a line once it can be called, and then the method of each call.
import sys

from gi.repository import Gio, GLib

POLKIT = '''<node><interface name="org.freedesktop.PolicyKit1.Authority">
<method name="CheckAuthorization">
<arg type="(sa{sv})" direction="in"/><arg type="s" direction="in"/><arg type="a{ss}" direction="in"/>
<arg type="u" direction="in"/><arg type="s" direction="in"/><arg type="(bba{ss})" direction="out"/>
</method>
<signal name="Changed"/>
</interface></node>'''

HELPER = '''<node><interface name="org.freedesktop.Flatpak.SystemHelper">
<method name="Deploy"><arg type="ay" direction="in"/><arg type="u" direction="in"/><arg type="s" direction="in"/>
<arg type="s" direction="in"/><arg type="as" direction="in"/><arg type="as" direction="in"/><arg type="s" direction="in"/></method>
<method name="DeployAppstream"><arg type="ay" direction="in"/><arg type="u" direction="in"/><arg type="s" direction="in"/>
<arg type="s" direction="in"/><arg type="s" direction="in"/></method>
<method name="Uninstall"><arg type="u" direction="in"/><arg type="s" direction="in"/><arg type="s" direction="in"/></method>
<method name="ConfigureRemote"><arg type="u" direction="in"/><arg type="s" direction="in"/><arg type="s" direction="in"/>
<arg type="ay" direction="in"/><arg type="s" direction="in"/></method>
<method name="UpdateRemote"><arg type="u" direction="in"/><arg type="s" direction="in"/><arg type="s" direction="in"/>
<arg type="ay" direction="in"/><arg type="ay" direction="in"/></method>
<method name="PruneLocalRepo"><arg type="u" direction="in"/><arg type="s" direction="in"/></method>
<method name="RunTriggers"><arg type="u" direction="in"/><arg type="s" direction="in"/></method>
<method name="EnsureRepo"><arg type="u" direction="in"/><arg type="s" direction="in"/></method>
<method name="GetRevokefsFd"><arg type="u" direction="in"/><arg type="s" direction="in"/>
<arg type="h" direction="out"/><arg type="s" direction="out"/></method>
</interface></node>'''


def call(connection, sender, path, interface, method, parameters, invocation):
    print(method, flush=True)
    if method == 'CheckAuthorization':
        invocation.return_value(GLib.Variant('((bba{ss}))', ((True, False, {}),)))
    elif method == waits:
        waiting.append(invocation)
    elif method == 'GetRevokefsFd':
        # flatpak then downloads to a folder of its own
        invocation.return_dbus_error('org.freedesktop.DBus.Error.NotSupported', 'no revokefs')
    else:
        invocation.return_value(None)


waits = sys.argv[1]
waiting = []
bus = Gio.bus_get_sync(Gio.BusType.SYSTEM)
for path, xml in (('/org/freedesktop/PolicyKit1/Authority', POLKIT),
                  ('/org/freedesktop/Flatpak/SystemHelper', HELPER)):
    bus.register_object(path, Gio.DBusNodeInfo.new_for_xml(xml).interfaces[0], call, None, None)
for name in ('org.freedesktop.PolicyKit1', 'org.freedesktop.Flatpak.SystemHelper'):
    bus.call_sync('org.freedesktop.DBus', '/org/freedesktop/DBus', 'org.freedesktop.DBus', 'RequestName',
                  GLib.Variant('(su)', (name, 0)), None, Gio.DBusCallFlags.NONE, -1)
print('ready', flush=True)
GLib.MainLoop().run()
