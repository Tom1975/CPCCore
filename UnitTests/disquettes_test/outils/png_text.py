# Text of a screenshot (CLAUDESTRAD capture : 2 png pixels per Mode 2 pixel, lines doubled) : the font of
# the 6128 ROM, the grid and the character width (mode 2 / 1 / 0 : 16 / 32 / 64 png pixels) searched.
import sys, numpy as np
from PIL import Image
from screen_text import GLYPHS

def ocr(path, ystep=2):
    a = np.asarray(Image.open(path).convert('RGB')).astype(int)
    key = a[..., 0] * 65536 + a[..., 1] * 256 + a[..., 2]
    vals, counts = np.unique(key, return_counts=True)
    bg = vals[np.argmax(counts)]
    ink = key != bg
    H, W = ink.shape
    best = None
    for cw in (16, 32, 64):
        px = cw // 8
        for oy in range(0, 8 * ystep):
            for ox in range(0, cw):
                ys = np.arange(oy, H - 8 * ystep + 1, 8 * ystep)
                xs = np.arange(ox, W - cw + 1, cw)
                if not len(ys) or not len(xs): continue
                score = 0; lines = []
                # sample the centre of each source pixel
                sub = ink[oy + ystep // 2::ystep, ox + px // 2::px]
                nr = min(len(ys), sub.shape[0] // 8); nc = min(len(xs), sub.shape[1] // 8)
                cells = sub[:nr * 8, :nc * 8].reshape(nr, 8, nc, 8).transpose(0, 2, 1, 3)
                for r in range(nr):
                    s = ''
                    for c in range(nc):
                        g = bytes(int(''.join('1' if v else '0' for v in row), 2) for row in cells[r, c])
                        if g == bytes(8): s += ' '; continue
                        ch = GLYPHS.get(g)
                        if ch: score += 1; s += ch
                        else: score -= 1; s += '?'
                    lines.append(s.rstrip())
                if best is None or score > best[0]: best = (score, lines)
    lines = best[1] if best else []
    while lines and not lines[-1]: lines.pop()
    while lines and not lines[0]: lines.pop(0)
    return '\n'.join(lines)

if __name__ == '__main__':
    print(ocr(sys.argv[1]))
