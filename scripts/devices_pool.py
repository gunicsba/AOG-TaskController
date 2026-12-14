"""Rebuilds the Devices mask (1002) of AOG_TC.iop as six generic device rows and updates AOG_TC.iop.h.
Usage: devices_pool.py <iop.py> <AOG_TC.iop> <AOG_TC.iop.h>"""
import sys, struct, importlib.util, re
spec = importlib.util.spec_from_file_location('iop', sys.argv[1]); m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
iop_path, h_path = sys.argv[2], sys.argv[3]
b = open(iop_path, 'rb').read()
objs = m.parse(b); by = {o['id']: o for o in objs}
raw = lambda i: b[by[i]['start']:by[i]['end']]

ROWS, ROW_H, TOP = 6, 64, 50
NAME_LEN, LINE_LEN, TITLE_LEN = 29, 47, 13
DOT, PIC, NAME, LINEA, LINEB, SEP = 10470, 10476, 10482, 10488, 10494, 10500

def out_string(oid, w, h, font, text_len, text=''):
    t = text.ljust(text_len)[:text_len].encode('latin1')
    return struct.pack('<HBHHBHBHBH', oid, 11, w, h, 1, font, 1, 0xFFFF, 0, text_len) + t + b'\x00'

def ellipse(oid):
    r = bytearray(raw(10412)); struct.pack_into('<H', r, 0, oid); return bytes(r)

def pointer(oid, target):
    return struct.pack('<HBH', oid, 27, target)

# the old fixed cards go; their pictures 10035-10037 stay (10035 is also used on other masks)
remove = set(range(10410, 10427))
new_objects = []
for i in range(ROWS):
    new_objects += [ellipse(DOT + i), pointer(PIC + i, 10042), out_string(NAME + i, 348, 20, 10003, NAME_LEN),
                    out_string(LINEA + i, 376, 14, 10002, LINE_LEN), out_string(LINEB + i, 376, 14, 10002, LINE_LEN)]
def line(oid):
    r = bytearray(raw(10028)); struct.pack_into('<H', r, 0, oid); return bytes(r)
new_objects += [line(SEP + i) for i in range(ROWS - 1)]
# page title: "Devices" or "Devices 1/2"
title = out_string(10409, 320, 28, 10000, TITLE_LEN, 'Devices')

mask = by[1002]
children = []
for cid, x, y in mask['children']:
    if cid in (10029, 10409, 10033, 10034):
        children.append((cid, x, y))
for i in range(ROWS):
    y0 = TOP + i * ROW_H
    children += [(PIC + i, 16, y0 + 4), (DOT + i, 88, y0), (NAME + i, 116, y0 + 1),
                 (LINEA + i, 88, y0 + 24), (LINEB + i, 88, y0 + 40)]
    if i < ROWS - 1:
        children.append((SEP + i, 16, y0 + ROW_H - 2))
children.append((10427, 16, TOP + ROWS * ROW_H + 4))
s = mask['start'] + 3
head = b[mask['start']:s + 3]  # id, type, bg, skm
n_macro = b[s + 4]
macros = b[s + 5 + 6 * len(mask['children']): mask['end']]
assert len(macros) == 2 * n_macro
new_mask = head + bytes([len(children), n_macro]) + b''.join(struct.pack('<Hhh', *c) for c in children) + macros

out = bytearray()
for o in objs:
    if o['id'] in remove:
        continue
    if o['id'] == 1002:
        out += new_mask
    elif o['id'] == 10409:
        out += title
    else:
        out += b[o['start']:o['end']]
out += b''.join(new_objects)
check = m.parse(bytes(out))
assert {o['id'] for o in check} == ({o['id'] for o in objs} - remove) | {DOT + i for i in range(ROWS)} | {PIC + i for i in range(ROWS)} | {NAME + i for i in range(ROWS)} | {LINEA + i for i in range(ROWS)} | {LINEB + i for i in range(ROWS)} | {SEP + i for i in range(ROWS - 1)}
open(iop_path, 'wb').write(out)

h = open(h_path, encoding='utf-8').read()
h = re.sub(r'#define Dev(Impl|Tc|Tecu|Vt)[A-Za-z0-9]*(_LEN)? \d+\n', '', h)
h = h.replace('#define PicSeeder 10038\n', '#define PicTractor 10035\n#define PicTaskController 10036\n#define PicTerminal 10037\n#define PicSeeder 10038\n')
h = h.replace('#define SetScOnConnect 10428\n', f'#define DevicesTitle 10409\n#define DevDot0 {DOT}\n#define DevPicture0 {PIC}\n#define DevName0 {NAME}\n#define DevLineA0 {LINEA}\n#define DevLineB0 {LINEB}\n#define DevSeparator0 {SEP}\n#define SetScOnConnect 10428\n')
h = h.replace('#define SetTecuDetail_LEN', f'#define DevicesTitle_LEN {TITLE_LEN}\n#define DevName0_LEN {NAME_LEN}\n#define DevLineA0_LEN {LINE_LEN}\n#define DevLineB0_LEN {LINE_LEN}\n#define SetTecuDetail_LEN')
h = h.rstrip('\n') + '\n' + ''.join(f'#define {n}_COUNT {ROWS}\n' for n in ('DevDot0', 'DevPicture0', 'DevName0', 'DevLineA0', 'DevLineB0')) + f'#define DevSeparator0_COUNT {ROWS - 1}\n'
open(h_path, 'w', encoding='utf-8', newline='\n').write(h)
print('pool', len(b), '->', len(out), 'objects', len(objs), '->', len(check))
