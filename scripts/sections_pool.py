"""Builds the Sections mask additions on a pool: boom rows (with a gap band on the left) and the mount diagram
with the tractor turned 90 degrees. Usage: sections_pool.py <iop.py> <iop> <iop.h>
Run on the pool before these additions (the script refuses ids already in use)."""
import sys, struct, importlib.util
spec = importlib.util.spec_from_file_location('iop', sys.argv[1]); m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
iop, hdr = sys.argv[2], sys.argv[3]
b = open(iop, 'rb').read(); objs = m.parse(b); by = {o['id']: o for o in objs}

FONT_SMALL, LINE_DARK, LINE_GREY2, FILL_WHITE, FILL_DARK, FILL_GREY = 10005, 10013, 10017, 10024, 10025, 10021
PIC_TRACTOR, HITCH_LINE, OFFSET_TEXT = 10035, 10031, 10159
BOOM_ROWS, LABEL0, CELL0, GAP0 = 10580, 10581, 10587, 10651
ROWS, CELLS, LABEL_LEN, GAP_LEN = 6, 64, 10, 7
MOUNT, TRACTOR_SIDE, BOX, RING, LINE1, LINE2, TEXT1, TEXT2 = 10660, 10661, 10662, 10663, 10664, 10665, 10666, 10667
used = set(range(BOOM_ROWS, CELL0 + CELLS)) | set(range(GAP0, GAP0 + ROWS - 1)) | set(range(MOUNT, TEXT2 + 1))
assert not (used & set(by)), sorted(used & set(by))


def out_string(oid, w, h, length, just=0):
    return struct.pack('<HBHHBHBHBH', oid, 11, w, h, 1, FONT_SMALL, 1, 0xFFFF, just, length) + b' ' * length + b'\x00'


def rect(oid, line, w, h, fill):
    return struct.pack('<HBHHHBHB', oid, 14, line, w, h, 0, fill, 0)


def container(oid, w, h, hidden, kids):
    return struct.pack('<HBHHBBB', oid, 3, w, h, hidden, len(kids), 0) + b''.join(struct.pack('<Hhh', *k) for k in kids)


# The tractor picture, turned so that its front points left
p = by[PIC_TRACTOR]['start'] + 3
w, aw, ah, fmt, opt, tr = struct.unpack_from('<HHHBBB', b, p)
length = struct.unpack_from('<I', b, p + 9)[0]
nm = b[p + 13]
data = b[p + 14: p + 14 + length]
assert fmt == 2 and opt & 4 and aw == ah
pixels = bytearray()
for i in range(0, len(data), 2):
    pixels += bytes([data[i + 1]]) * data[i]
assert len(pixels) == aw * ah
n = aw
turned = bytearray(n * n)
for y2 in range(n):
    for x2 in range(n):
        turned[y2 * n + x2] = pixels[x2 * n + (n - 1 - y2)]
rle = bytearray()
i = 0
while i < len(turned):
    j = i
    while j < len(turned) and turned[j] == turned[i] and j - i < 255:
        j += 1
    rle += bytes([j - i, turned[i]])
    i = j
tractor_side = struct.pack('<HBHHHBBBIB', TRACTOR_SIDE, 20, w, aw, ah, fmt, opt, tr, len(rle), 0) + bytes(rle)

new = []
kids = []
for r in range(ROWS):
    new.append(out_string(LABEL0 + r, 74, 14, LABEL_LEN))
    kids.append((LABEL0 + r, 46, r * 30))
for g in range(ROWS - 1):
    new.append(out_string(GAP0 + g, 44, 14, GAP_LEN))
    kids.append((GAP0 + g, 0, g * 30 + 20))
for c in range(CELLS):
    new.append(rect(CELL0 + c, LINE_GREY2, 0, 0, FILL_WHITE))
    kids.append((CELL0 + c, 122, 0))
new.append(container(BOOM_ROWS, 448, 96, 1, kids))

new.append(tractor_side)
new.append(rect(BOX, LINE_DARK, 36, 28, FILL_GREY))
new.append(struct.pack('<HBHHHBBBHB', RING, 15, LINE_DARK, 12, 12, 0, 0, 0, FILL_WHITE, 0))
new.append(rect(LINE1, LINE_DARK, 0, 2, FILL_DARK))
new.append(rect(LINE2, LINE_DARK, 0, 2, FILL_DARK))
new.append(out_string(TEXT1, 80, 14, 8, 1))
new.append(out_string(TEXT2, 80, 14, 8, 1))
new.append(container(MOUNT, 264, 56, 0, [(TRACTOR_SIDE, 208, 0), (BOX, 0, 14), (RING, 0, 22), (LINE1, 40, 27), (LINE2, 0, 27), (TEXT1, 82, 8), (TEXT2, 0, 8)]))

out = bytearray()
for o in objs:
    r = bytes(b[o['start']:o['end']])
    if o['id'] == 1003:
        s = o['start'] + 3
        count, nm = b[s + 3], b[s + 4]
        kids = [struct.unpack_from('<Hhh', b, s + 5 + 6 * k) for k in range(count)]
        macros = b[s + 5 + 6 * count: o['end']]
        kids = [k for k in kids if k[0] not in (PIC_TRACTOR, HITCH_LINE, OFFSET_TEXT)]
        kids += [(BOOM_ROWS, 16, 112), (MOUNT, 200, 50)]
        assert len(kids) <= 255
        r = b[o['start']:s + 3] + bytes([len(kids), nm]) + b''.join(struct.pack('<Hhh', *k) for k in kids) + macros
    out += r
out += b''.join(new)
try:
    m.parse(bytes(out))
except Exception:
    open("debug_out.iop", "wb").write(out); raise
open(iop, 'wb').write(out)

h = open(hdr, encoding='utf-8').read()


def add(after, line):
    global h
    if line.split()[1] + ' ' not in h:
        i = h.index('\n', h.index(after)) + 1
        h = h[:i] + line + '\n' + h[i:]


add('#define FillDeveloper', '#define LineDark 10013')
add('#define SectionsNumber0 ', '#define SectionsBoomLine 10030')
for line in reversed([f'#define BoomRows {BOOM_ROWS}', f'#define BoomLabel0 {LABEL0}', f'#define BoomGap0 {GAP0}', f'#define BoomCell0 {CELL0}',
                      f'#define MountDiagram {MOUNT}', f'#define MountTractor {TRACTOR_SIDE}', f'#define MountBox {BOX}', f'#define MountRing {RING}',
                      f'#define MountLine1 {LINE1}', f'#define MountLine2 {LINE2}', f'#define MountText1 {TEXT1}', f'#define MountText2 {TEXT2}']):
    add('#define SectionsBoomLine ', line)
for line in reversed([f'#define BoomLabel0_LEN {LABEL_LEN}', f'#define BoomGap0_LEN {GAP_LEN}', '#define MountText1_LEN 8', '#define MountText2_LEN 8']):
    add('#define SectionsNumber0_LEN', line)
for line in reversed([f'#define BoomLabel0_COUNT {ROWS}', f'#define BoomGap0_COUNT {ROWS - 1}', f'#define BoomCell0_COUNT {CELLS}']):
    add('#define SectionsNumber0_COUNT', line)
open(hdr, 'w', encoding='utf-8', newline='\n').write(h)
print('pool', len(b), '->', len(out))
