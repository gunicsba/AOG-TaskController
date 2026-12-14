"""Applies what the TC sends at runtime to a copy of the pool, for vt-render: the Sections page of one preset.
Usage: mount_mock.py <iop.py> <in.iop> <out.iop> <front|seeder|artemis>"""
import sys, struct, importlib.util
spec = importlib.util.spec_from_file_location('iop', sys.argv[1]); m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
b = bytearray(open(sys.argv[2], 'rb').read()); objs = m.parse(bytes(b)); by = {o['id']: o for o in objs}
scen = sys.argv[4]
FILL_GREEN, FILL_WHITE, LINE_DARK, LINE_GREY2 = 10020, 10024, 10013, 10017
BOOM_ROWS, LABEL0, CELL0, GAP0, MOUNT = 10580, 10581, 10587, 10651, 10660
TRACTOR, BOX, RING, LINE1, LINE2, TEXT1, TEXT2 = 10661, 10662, 10663, 10664, 10665, 10666, 10667


def fmt(mm):
    return '%.2f m' % (abs(mm) / 1000)


def set_text(oid, text):
    o = by[oid]; s = o['start']
    length = struct.unpack_from('<H', b, s + 14)[0]
    b[s + 16:s + 16 + length] = text.encode('latin1')[:length].ljust(length)


def set_rect(oid, w, h, line=None, fill=None):
    s = by[oid]['start'] + 3
    struct.pack_into('<HH', b, s + 2, w, h)
    if line is not None:
        struct.pack_into('<H', b, s, line)
    if fill is not None:
        struct.pack_into('<H', b, s + 7, fill)


def set_child(parent, child, x, y):
    o = by[parent]; s = o['start'] + 3
    t = o['type']
    if t == 3:
        n, first = b[s + 5], s + 7
    else:
        n, first = b[s + 3], s + 5
    for k in range(n):
        p = first + 6 * k
        if struct.unpack_from('<H', b, p)[0] == child:
            struct.pack_into('<hh', b, p + 2, x, y)
    # every occurrence moved


def show_container(oid, shown):
    b[by[oid]['start'] + 3 + 4] = 0 if shown else 1


def layout_mount(kind, dist):
    W, T, BX, R, G = 264, 56, 36, 12, 4
    L = dict(ring=None, l2x=0, l2w=0, t1='', t2='')
    if kind == 'front':
        L.update(box=0, tractor=W - T); L['l1x'] = BX + G; L['l1w'] = L['tractor'] - G - L['l1x']; L['t1'] = fmt(dist)
    else:
        L.update(tractor=0, box=W - BX); L['l1x'] = T + G
        if kind == 'rear':
            L['l1w'] = L['box'] - G - L['l1x']; L['t1'] = fmt(dist)
        else:
            ring = L['l1x'] + 60; L['ring'] = ring; L['l1w'] = ring - G - L['l1x']
            L['l2x'] = ring + R + G; L['l2w'] = L['box'] - G - L['l2x']; L['t2'] = fmt(dist)
    return L


def apply_mount(kind, dist):
    L = layout_mount(kind, dist)
    set_child(MOUNT, TRACTOR, L['tractor'], 0)
    set_child(MOUNT, BOX, L['box'], 14)
    set_rect(RING, 12 if L['ring'] is not None else 0, 12 if L['ring'] is not None else 0)
    set_child(MOUNT, RING, L['ring'] or 0, 22)
    set_child(MOUNT, LINE1, L['l1x'], 27); set_rect(LINE1, L['l1w'], 2)
    set_child(MOUNT, LINE2, L['l2x'], 27); set_rect(LINE2, L['l2w'], 2 if L['l2w'] else 0)
    set_child(MOUNT, TEXT1, L['l1x'] + L['l1w'] // 2 - 40, 10); set_text(TEXT1, L['t1'])
    set_child(MOUNT, TEXT2, L['l2x'] + L['l2w'] // 2 - 40, 10); set_text(TEXT2, L['t2'])


def apply_rows(rows, on):
    """rows: [(label, x_mm, [(y_mm, w_mm), ...])] front to back"""
    show_container(BOOM_ROWS, True)
    set_rect(10030, 0, 0)  # the single bar's boom line
    n = len(rows); pitch = min(30, 96 // n); h = pitch - 6 if pitch > 8 else pitch
    left = min(y * 2 - w for _, _, secs in rows for y, w in secs); right = max(y * 2 + w for _, _, secs in rows for y, w in secs)
    cell = 0
    for r, (label, x, secs) in enumerate(rows):
        y0 = r * pitch
        set_text(LABEL0 + r, label[:10]); set_child(BOOM_ROWS, LABEL0 + r, 46, y0 + (h - 14) // 2 if h > 14 else y0)
        if r + 1 < n:
            set_text(GAP0 + r, fmt(x - rows[r + 1][1])); set_child(BOOM_ROWS, GAP0 + r, 0, y0 + (h + pitch) // 2 - 7)
        for y, w in secs:
            x0 = ((y * 2 - w - left) * 323 + (right - left) // 2) // (right - left)
            x1 = ((y * 2 + w - left) * 323 + (right - left) // 2) // (right - left)
            gap = 1 if len(secs) > 16 else 3
            is_on = on(cell)
            set_rect(CELL0 + cell, max(x1 - x0 - gap, 2), h, LINE_DARK if is_on else LINE_GREY2, FILL_GREEN if is_on else FILL_WHITE)
            set_child(BOOM_ROWS, CELL0 + cell, 122 + x0 + (1 if gap > 1 else 0), y0)
            cell += 1


vals = {}
if scen == 'seeder':
    apply_mount('rear', -1500)
    apply_rows([('Fertiliser', -1500, [(-1500, 3000), (1500, 3000)]),
                ('Micro fert', -2400, [(-2250 + 1500 * i, 1500) for i in range(4)]),
                ('Seed', -2500, [(-2625 + 750 * i, 750) for i in range(8)])], lambda c: c not in (5, 12, 13))
    vals = {10366: 'Sections 2/3', 10158: 'Seeder 6 m', 10160: 'Working width 6.00 m', 10055: 'On', 10064: '11 of 14'}
elif scen == 'artemis':
    apply_mount('trailed', -6000)
    apply_rows([('Seeder 1', -2000, [(0, 6000)]), ('Seeder 2', -2000, [(0, 6000)]), ('Seeder 3', -2000, [(0, 6000)])], lambda c: c != 2)
    vals = {10366: 'Sections 3/3', 10158: 'Seeder, 3 disp', 10160: 'Working width 6.00 m', 10055: 'On', 10064: '2 of 3'}
else:
    apply_mount('front', 1500)
    apply_rows([('Front tank', 1500, [(0, 6000)])], lambda c: True)
    vals = {10366: 'Sections 1/3', 10158: 'Front tank', 10160: 'Working width 6.00 m', 10055: 'On', 10064: '1 of 1'}
for oid, text in vals.items():
    set_text(oid, text)
m.parse(bytes(b)); open(sys.argv[3], 'wb').write(b)
