"""Writes mockup copies of the Sections mask (1003) for vt-render. Usage: sections_mock.py <iop.py> <in.iop> <out.iop> <scenario>"""
import sys, struct, importlib.util
spec = importlib.util.spec_from_file_location('iop', sys.argv[1]); m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
b = open(sys.argv[2], 'rb').read(); objs = m.parse(b); by = {o['id']: o for o in objs}
GREEN, WHITE, LINE_DARK, LINE_GREY = 10020, 10024, 10013, 10017
nid = [20000]; new = []
def alloc():
    nid[0] += 1; return nid[0]
def rect(w, h, on):
    i = alloc(); new.append(struct.pack('<HBHHHBHB', i, 14, LINE_DARK if on else LINE_GREY, w, h, 0, GREEN if on else WHITE, 0)); return i
def text(s, w, h, font, just=0):
    i = alloc(); t = s.encode('latin1')
    new.append(struct.pack('<HBHHBHBHBH', i, 11, w, h, 1, font, 1, 0xFFFF, just, len(t)) + t + b'\x00'); return i
def bar_layout(n, width=445):
    gap = 5 if n <= 8 else (4 if n <= 16 else 2)
    w = (width - gap * (n - 1)) // n; x0 = (width - (n * w + (n - 1) * gap)) // 2
    return w, [x0 + i * (w + gap) for i in range(n)]

AMAZONE = [('Fertiliser', [(0, 4500, True)]),
           ('Seed', [(-1875 + 750 * i, 750, i < 4) for i in range(6)]),
           ('Micro fert.', [(-1875 + 750 * i, 750, i < 4) for i in range(6)])]
FRONT = [('Front tank', [(0, 6000, True)])]
SEEDER = [('Fertiliser', [(-1500, 3000, True), (1500, 3000, True)]),
          ('Seed', [(-2625 + 750 * i, 750, i < 5) for i in range(8)]),
          ('Micro fert.', [(-2250 + 1500 * i, 1500, i < 3) for i in range(4)])]
ARTEMIS = [('Seeder 1', [(0, 6000, True)]), ('Seeder 2', [(0, 6000, True)]), ('Seeder 3', [(0, 6000, True)])]
scen = sys.argv[4]
keep_ids = {10029, 10366, 10033, 10034, 10158, 10035, 10030, 10160, 10163, 10168, 10164, 10169, 10165, 10170, 10166, 10171, 10162, 10167, 10172, 10053, 10054, 10055, 10028, 10062, 10063, 10064, 10161}
mask = by[1003]
children = [c for c in mask['children'] if c[0] in keep_ids]
vals = {10034: '', 10055: 'On', 10161: ''}
if scen == 'current':
    states = [True] * 1 + [True] * 4 + [False] * 2 + [True] * 4 + [False] * 2
    vals.update({10158: 'Seeder + fert..', 10160: 'Working width 4.50 m', 10064: '9/13'})
    w, xs = bar_layout(len(states))
    for i, (x, on) in enumerate(zip(xs, states)):
        children.append((rect(w, 40, on), 16 + x, 166))
        children.append((text(str(i + 1), 24, 16, 10011, 1), 16 + x + w // 2 - 12, 178))
    children.append((10159, 246, 122)); children.append((10031, 239, 112))
    vals[10159] = 'Hitch to boom 1.50 m behind'
elif scen in ('aog', 'aog2'):
    n, on, sub, lines = (6, 4, '6 sections, 4.50 m, one tool', ['AOG 1-6: Seed rows 1-6, Micro fert. rows 1-6',
                                                                'AOG 1-6: Fertiliser on while any of them is on',
                                                                'AOG 1-6: Seeder 1, 2, 3 (same 6 m strip, grouped)']) if scen == 'aog' else \
                        (8, 5, '8 sections, 6.00 m, one tool', ['Seed rows 1-8: AOG 1-8',
                                                                'Micro fert. 1-4: AOG 1-2, 3-4, 5-6, 7-8 (OR)',
                                                                'Fertiliser left / right: AOG 1-4 / 5-8 (OR)',
                                                                'Front tank: on while any AOG section is on'])
    children = [c for c in children if c[0] not in (10366, 10035, 10030)]
    children.append((text('Sections 3/3', 320, 28, 10000), 12, 10))
    children.append((text('To AgOpenGPS', 300, 20, 10003), 16, 60))
    children.append((text(sub, 300, 14, 10005), 16, 86))
    vals.update({10160: '', 10064: '%d/%d' % (on, n)})
    w, xs = bar_layout(n)
    for i, x in enumerate(xs):
        children.append((rect(w, 40, i < on), 16 + x, 112))
        children.append((text(str(i + 1), 24, 16, 10011, 1), 16 + x + w // 2 - 12, 124))
    for i, l in enumerate(lines):
        children.append((text(l, 448, 14, 10005), 16, 158 + i * 18))
else:
    rows, total, title, page = {'amazone': (AMAZONE, 4500, 'Seeder + fert..', 1), 'artemis': (ARTEMIS, 6000, 'Seeder, 3 disp.', 2),
                                'front': (FRONT, 6000, 'Front tank', 1), 'seeder': (SEEDER, 6000, 'Seeder 6 m', 2)}[scen]
    children = [c for c in children if c[0] not in (10366, 10030)]
    children.append((text('Sections %d/3' % page, 320, 28, 10000), 12, 10))
    on = sum(s[2] for r in rows for s in r[1]); n = sum(len(r[1]) for r in rows)
    vals.update({10158: title, 10160: 'Working width %.2f m' % (total / 1000), 10064: '%d/%d' % (on, n)})
    BAR_X, BAR_W, TOP, PITCH, H = 136, 325, 118, 30, 24
    for r, (label, secs) in enumerate(rows):
        y = TOP + r * PITCH
        children.append((text(label, 116, 14, 10005), 16, y + 5))
        for yc, wmm, s_on in secs:
            x0 = round((yc - wmm / 2 + total / 2) / total * BAR_W); x1 = round((yc + wmm / 2 + total / 2) / total * BAR_W)
            children.append((rect(max(x1 - x0 - 3, 2), H, s_on), BAR_X + x0 + 1, y))
out = bytearray()
for o in objs:
    r = bytearray(b[o['start']:o['end']])
    if o['id'] == 1003:
        s = o['start'] + 3; nm = b[s + 4]; macros = b[s + 5 + 6 * len(o['children']): o['end']]
        r = bytearray(b[o['start']:s + 3] + bytes([len(children), nm]) + b''.join(struct.pack('<Hhh', *c) for c in children) + macros)
    elif o['id'] in vals and o['type'] == 11:
        L = struct.unpack_from('<H', r, 3 + 11)[0]; r[16:16 + L] = vals[o['id']].encode('latin1')[:L].ljust(L)
    out += r
out += b''.join(new)
m.parse(bytes(out)); open(sys.argv[3], 'wb').write(out)
