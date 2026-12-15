"""Adds the generic settings editor to the Settings mask (1001) of AOG_TC.iop and updates AOG_TC.iop.h.
Usage: settings_pool.py <iop.py> <AOG_TC.iop> <AOG_TC.iop.h>"""
import sys, struct, importlib.util
spec = importlib.util.spec_from_file_location('iop', sys.argv[1]); m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
iop_path, h_path = sys.argv[2], sys.argv[3]
b = open(iop_path, 'rb').read()
objs = m.parse(b); by = {o['id']: o for o in objs}

ITEMS, ITEM_LEN, VALUE_LEN, DETAIL_LEN = 24, 30, 16, 25
BASE = 10700  # clear of the rate sources page (#168), which uses 10450-10539
TITLE, LIST, BOOL_G, BOOL, NUM_G, NUM, STR_G, STR, SAVE, SAVE_LABEL, DETAIL1, DETAIL2, ITEM0 = range(BASE, BASE + 13)
assert not any(i in by for i in range(BASE, ITEM0 + ITEMS)), 'IDs already used'
GREY_BG, F_BIG, F_SMALL, F_HEAD = 0xBC, 10003, 10002, 10009

def out_string(oid, w, h, font, text_len, text='', just=0):
    t = text.ljust(text_len)[:text_len].encode('latin1')
    return struct.pack('<HBHHBHBHBH', oid, 11, w, h, 1, font, 1, 0xFFFF, just, text_len) + t + b'\x00'

def container(oid, w, h, hidden, children):
    return struct.pack('<HBHHBBB', oid, 3, w, h, hidden, len(children), 0) + b''.join(struct.pack('<Hhh', *c) for c in children)

input_list = struct.pack('<HBHHHBBBB', LIST, 10, 448, 28, 0xFFFF, 0, ITEMS, 1, 0) + b''.join(struct.pack('<H', ITEM0 + i) for i in range(ITEMS))
input_bool = struct.pack('<HBBHHHBBB', BOOL, 7, GREY_BG, 28, F_BIG, 0xFFFF, 0, 1, 0)
input_number = struct.pack('<HBHHBHBHIIIifBBBBB', NUM, 9, 156, 28, GREY_BG, F_BIG, 0, 0xFFFF, 0, 0, 65535, 0, 1.0, 0, 0, 2, 1, 0)
input_string = struct.pack('<HBHHBHHBHBB', STR, 8, 156, 28, GREY_BG, F_BIG, 0xFFFF, 0, 0xFFFF, 0, VALUE_LEN) + b' ' * VALUE_LEN + b'\x01\x00'
button = struct.pack('<HBHHBBBBBB', SAVE, 6, 80, 30, GREY_BG, 0, 1, 0, 1, 0) + struct.pack('<Hhh', SAVE_LABEL, 0, 3)
new_objects = [
    out_string(TITLE, 448, 14, F_HEAD, 24, 'Advanced (settings.json)'),
    input_list,
    container(BOOL_G, 156, 30, 1, [(BOOL, 0, 0)]), input_bool,
    container(NUM_G, 156, 30, 1, [(NUM, 0, 0)]), input_number,
    container(STR_G, 156, 30, 1, [(STR, 0, 0)]), input_string,
    button, out_string(SAVE_LABEL, 72, 16, F_BIG, 4, 'Save', just=1),
    out_string(DETAIL1, 200, 14, F_SMALL, DETAIL_LEN), out_string(DETAIL2, 200, 14, F_SMALL, DETAIL_LEN),
] + [out_string(ITEM0 + i, 440, 20, F_BIG, ITEM_LEN) for i in range(ITEMS)]

# New layout below the NMEA row: the About header goes, About, the hint and the developer group move down
moves = {10433: (16, 370), 10434: (16, 390), 10444: (16, 404), 10450: (16, 418)}
mask = by[1001]
children = []
for cid, x, y in mask['children']:
    if cid == 10443:
        continue
    children.append((cid, *moves.get(cid, (x, y))))
children += [(TITLE, 16, 288), (LIST, 16, 306), (BOOL_G, 16, 338), (NUM_G, 16, 338), (STR_G, 16, 338),
             (DETAIL1, 180, 340), (DETAIL2, 180, 354), (SAVE, 384, 338)]
s = mask['start'] + 3
head = b[mask['start']:s + 3]
n_macro = b[s + 4]
macros = b[s + 5 + 6 * len(mask['children']): mask['end']]
assert len(macros) == 2 * n_macro
new_mask = head + bytes([len(children), n_macro]) + b''.join(struct.pack('<Hhh', *c) for c in children) + macros

out = bytearray()
for o in objs:
    if o['id'] == 10443:
        continue
    out += new_mask if o['id'] == 1001 else b[o['start']:o['end']]
    if o['id'] == 1001:
        pass
out += b''.join(new_objects)
m.parse(bytes(out))
open(iop_path, 'wb').write(out)

h = open(h_path, encoding='utf-8').read()
defines = {'SetKeyList': LIST, 'SetValueBoolGroup': BOOL_G, 'SetValueBool': BOOL, 'SetValueNumberGroup': NUM_G,
           'SetValueNumber': NUM, 'SetValueStringGroup': STR_G, 'SetValueString': STR, 'SetSave': SAVE,
           'SetValueDetail1': DETAIL1, 'SetValueDetail2': DETAIL2, 'SetKeyItem0': ITEM0}
h = h.replace('#define TestSpeed 10445\n', '#define TestSpeed 10445\n' + ''.join(f'#define {k} {v}\n' for k, v in defines.items()), 1)
h = h.replace('#define SetHint_LEN 56\n', '#define SetHint_LEN 56\n' + f'#define SetValueDetail1_LEN {DETAIL_LEN}\n#define SetValueDetail2_LEN {DETAIL_LEN}\n#define SetKeyItem0_LEN {ITEM_LEN}\n', 1)
h = h.replace('#define TapButton0_COUNT 64\n', f'#define TapButton0_COUNT 64\n#define SetKeyItem0_COUNT {ITEMS}\n', 1)
assert h.count('SetKeyList') == 1 and h.count('SetKeyItem0_COUNT') == 1
open(h_path, 'w', encoding='utf-8', newline='\n').write(h)
print('pool size', len(out))
