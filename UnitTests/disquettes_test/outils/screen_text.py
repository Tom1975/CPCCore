# Text of the CPC screen from an Explore dump (EXPLORE_DUMP : 64 KB RAM, 18 CRTC registers, screen mode).
# Each character cell is matched against the font of the 6128 system ROM (&3800), pixel = pen != paper.
import sys, os
ROM = os.path.join(os.path.dirname(os.path.abspath(__file__)), '../../../../Sugarbox/ROM/Rom CPC 6128 (UK) (Rom A) (1985) (OS v3) [UTILITAIRE] [ROM].rom')
FONT = open(ROM, 'rb').read()[0x3800:0x3800 + 256 * 8]
GLYPHS = {}
for c in range(32, 128):
    GLYPHS.setdefault(bytes(FONT[c * 8:c * 8 + 8]), chr(c))

def pens(b, mode):
    if mode == 2: return [(b >> (7 - i)) & 1 for i in range(8)]
    if mode == 1: return [((b >> (7 - i)) & 1) | (((b >> (3 - i)) & 1) << 1) for i in range(4)]
    out = []
    for i in range(2):
        out.append(((b >> (7 - i)) & 1) | (((b >> (3 - i)) & 1) << 1) | (((b >> (5 - i)) & 1) << 2) | (((b >> (1 - i)) & 1) << 3))
    return out

def text(path):
    d = open(path, 'rb').read()
    ram, regs, mode = d[:0x10000], d[0x10000:0x10012], d[0x10012] & 3
    if mode == 3: mode = 0
    r1, r6, r9 = regs[1], regs[6], (regs[9] & 0x1F) + 1
    ma = ((regs[12] & 0x3F) << 8) | regs[13]
    page = (ma >> 12) & 3
    bytes_per_text = {0: 4, 1: 2, 2: 1}[mode]
    cols = r1 * 2 // bytes_per_text
    lines = []
    for row in range(r6):
        s = ''
        for col in range(cols):
            rows = []
            for l in range(min(8, r9)):
                bits = []
                for k in range(bytes_per_text):
                    off = col * bytes_per_text + k                 # byte offset in the row
                    a = page * 0x4000 + (((ma + row * r1) * 2 + off) & 0x7FF) + l * 0x800
                    bits += pens(ram[a], mode)
                rows.append(bits)
            flat = [p for r in rows for p in r]
            paper = max(set(flat), key=flat.count)
            g = bytes(int(''.join('1' if p != paper else '0' for p in r), 2) for r in rows)
            if g == bytes(8): s += ' '; continue
            ch = GLYPHS.get(g)
            if ch is None:
                inv = bytes(255 - x for x in g)
                ch = GLYPHS.get(inv, '?')
            s += ch
        lines.append(s.rstrip())
    while lines and not lines[-1]: lines.pop()
    return '\n'.join(lines)

if __name__ == '__main__':
    print(text(sys.argv[1]))
