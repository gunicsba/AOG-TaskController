"""Writes a copy of a pool with sample texts in the Devices rows, for vt-render. Usage: fill_demo.py <iop.py> <in.iop> <out.iop> <scenario>"""
import sys, struct, importlib.util
spec = importlib.util.spec_from_file_location('iop', sys.argv[1]); m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
b = open(sys.argv[2], 'rb').read(); objs = m.parse(b)
G, R, A, Y = 10020, 10022, 10023, 10021  # green, red, amber, grey fills
PICS = dict(tc=10036, tecu=10035, vt=10037, seeder=10038, spreader=10040, impl=10042)
scen = {
 'single': ('Devices', [
   ('tc', G, 'Task controller', 'This program · address 247 · TC version 4', 'Primary task controller'),
   ('tecu', G, 'Tractor ECU', 'This program · address 240', 'Primary Tractor ECU · sends 8.2 km/h'),
   ('seeder', G, 'Seeder', 'Connected to this task controller · address 129', 'Seeder · 1 section · software E_COM_UD_DEMO,1.1'),
   ('vt', G, 'Virtual terminal', 'Address 38 · VT version 4', 'Screen 480 × 480 · 64 soft keys')]),
 'busy1': ('Devices 1/2', [
   ('tc', R, 'Task controller', 'This program · address 128 · TC version 4', 'Not primary: the one at 247 is maker 33'),
   ('tecu', Y, 'Tractor ECU', 'This program: turned off in Settings', 'Primary: maker 33 at address 240'),
   ('seeder', G, 'Seeder', 'Connected to this task controller · address 129', 'Seeder · 6 sections · software 1.13'),
   ('spreader', G, 'Front tank', 'Connected to this task controller · address 130', 'Spreader · 1 section'),
   ('vt', G, 'Virtual terminal', 'Address 38 · VT version 4', 'Screen 480 × 480 · 64 soft keys'),
   ('tc', A, 'Other task controller', 'Address 247 · maker 33 · TC number 1', 'Primary task controller')]),
 'busy2': ('Devices 2/2', [
   ('tecu', Y, 'Other Tractor ECU', 'Address 240 · maker 33 · instance 0', 'Primary Tractor ECU'),
   ('vt', Y, 'Other virtual terminal', 'Address 39 · maker 33 · VT number 2', 'Not used by this task controller'),
   ('seeder', Y, 'Seeder', 'Address 135 · maker 89 · function 128', 'Not connected to this task controller')]),
}[sys.argv[4]]
title, rows = scen
vals = {10409: title}
ptr = {}; fill = {}; size0 = set()
for i in range(6):
    if i < len(rows):
        p, f, n, a, l = rows[i]
        vals[10552 + i] = n; vals[10558 + i] = a; vals[10564 + i] = l; ptr[10546 + i] = PICS[p]; fill[10540 + i] = f
    else:
        ptr[10546 + i] = 0xFFFF; size0.add(10540 + i)
    if i < 5 and i + 1 >= len(rows):
        size0.add(10570 + i)
out = bytearray()
for o in objs:
    r = bytearray(b[o['start']:o['end']])
    if o['id'] in vals:
        L = struct.unpack_from('<H', r, 3 + 11)[0]
        t = vals[o['id']].encode('latin1')[:L].ljust(L)
        r[3 + 13:3 + 13 + L] = t
    if o['id'] in ptr:
        struct.pack_into('<H', r, 3, ptr[o['id']])
    if o['id'] in fill:
        struct.pack_into('<H', r, 3 + 9, fill[o['id']])
    if o['id'] in size0:
        struct.pack_into('<HH', r, 3 + 2, 0, 0)
    out += r
m.parse(bytes(out))
open(sys.argv[3], 'wb').write(out)
