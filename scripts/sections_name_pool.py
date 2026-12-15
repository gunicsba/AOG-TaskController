"""Gives the implement name on the Sections mask (1003) a full-width line under the header and moves the rest down.
Usage: sections_name_pool.py <iop.py> <AOG_TC.iop> <AOG_TC.iop.h>"""
import sys, struct, importlib.util, re
spec = importlib.util.spec_from_file_location('iop', sys.argv[1]); m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
iop_path, h_path = sys.argv[2], sys.argv[3]
NAME, NAME_LEN, SHIFT = 10158, 40, 24
b = open(iop_path, 'rb').read(); objs = m.parse(b); by = {o['id']: o for o in objs}
mask = by[1003]
children = []
for cid, x, y in mask['children']:
    if cid == NAME:
        children.append((cid, 16, 50))
    elif y >= 50:
        children.append((cid, x, y + SHIFT))
    else:
        children.append((cid, x, y))
s = mask['start'] + 3
n_macro = b[s + 4]
macros = b[s + 5 + 6 * len(mask['children']): mask['end']]
new_mask = b[mask['start']:s + 3] + bytes([len(children), n_macro]) + b''.join(struct.pack('<Hhh', *c) for c in children) + macros
out = bytearray()
for o in objs:
    r = bytes(b[o['start']:o['end']])
    if o['id'] == 1003:
        r = new_mask
    elif o['id'] == NAME:
        old = struct.unpack_from('<H', r, 14)[0]
        r = r[:3] + struct.pack('<H', 448) + r[5:14] + struct.pack('<H', NAME_LEN) + b' ' * NAME_LEN + r[16 + old:]
    out += r
m.parse(bytes(out)); open(iop_path, 'wb').write(out)
h = open(h_path, encoding='utf-8').read()
h, n = re.subn(r'#define SectionsName_LEN \d+', f'#define SectionsName_LEN {NAME_LEN}', h)
assert n == 1
open(h_path, 'w', encoding='utf-8', newline='\n').write(h)
print('ok', len(out))
