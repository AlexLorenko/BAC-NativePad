"""Map button-icon symbols in a Scaleform movie to the shapes, colours and
bitmaps they are drawn from."""
import sys, os, struct, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import swf

class Bits:
    def __init__(self, b, p): self.b = b; self.p = p * 8
    def u(self, n):
        v = 0
        for _ in range(n):
            v = (v << 1) | ((self.b[self.p >> 3] >> (7 - (self.p & 7))) & 1); self.p += 1
        return v
    def s(self, n):
        v = self.u(n)
        return v - (1 << n) if n and v & (1 << (n - 1)) else v
    def align(self): self.p = (self.p + 7) & ~7
    @property
    def byte(self): return (self.p + 7) >> 3

def skip_rect(b, p):
    bb = Bits(b, p); n = bb.u(5); bb.u(4 * n); bb.align(); return bb.byte

def skip_matrix(b, p):
    bb = Bits(b, p)
    if bb.u(1): n = bb.u(5); bb.u(2 * n)
    if bb.u(1): n = bb.u(5); bb.u(2 * n)
    n = bb.u(5); bb.u(2 * n); bb.align(); return bb.byte

def skip_gradient(b, p, alpha, focal):
    n = b[p] & 0x0F; p += 1
    p += n * (1 + (4 if alpha else 3))
    if focal: p += 2
    return p

def fill_styles(b, p, shape_ver):
    """Yield (kind, value, byte_offset_of_colour) for each fill style; returns end pos via list."""
    out = []
    cnt = b[p]; p += 1
    if cnt == 0xFF and shape_ver >= 2:
        cnt = struct.unpack_from('<H', b, p)[0]; p += 2
    alpha = shape_ver >= 3
    for _ in range(cnt):
        t = b[p]; p += 1
        if t == 0x00:
            out.append(('solid', tuple(b[p:p + (4 if alpha else 3)]), p)); p += 4 if alpha else 3
        elif t in (0x10, 0x12, 0x13):
            p = skip_matrix(b, p); start = p
            p = skip_gradient(b, p, alpha, t == 0x13)
            out.append(('gradient', start, start))
        elif t in (0x40, 0x41, 0x42, 0x43):
            bid = struct.unpack_from('<H', b, p)[0]; p += 2
            p = skip_matrix(b, p)
            out.append(('bitmap', bid, None))
        else:
            out.append(('unknown', t, None)); break
    return out, p

def shape_fills(body, code):
    ver = {2: 1, 22: 2, 32: 3, 83: 4}[code]
    p = 2
    p = skip_rect(body, p)
    if ver == 4:
        p = skip_rect(body, p); p += 1
    fills, p = fill_styles(body, p, ver)
    return fills

def placed_ids(sprite_body):
    """Character IDs placed by PlaceObject2/3 inside a DefineSprite body."""
    ids = []
    p = 4  # sprite id + frame count
    while p + 2 <= len(sprite_body):
        cl = struct.unpack_from('<H', sprite_body, p)[0]; code, ln = cl >> 6, cl & 0x3F; h = 2
        if ln == 0x3F: ln = struct.unpack_from('<I', sprite_body, p + 2)[0]; h = 6
        body = sprite_body[p + h:p + h + ln]
        if code in (26, 70):
            flags = body[0]; q = 1
            if code == 70: q += 1
            q += 2  # depth
            if code == 70 and (body[1] & 0x08):  # has class name
                q = body.index(b'\0', q) + 1
            if flags & 0x02:
                ids.append(struct.unpack_from('<H', body, q)[0])
        if code == 0: break
        p += h + ln
    return ids

def analyse(data):
    chars = {}; exports = {}; ext_images = {}
    for code, pos, hl, body in swf.iter_tags(data):
        if code in (2, 22, 32, 83, 39, 37, 1009, 1008, 20, 21, 36, 34, 46):
            cid = struct.unpack_from('<H', body, 0)[0]
            chars[cid] = (code, pos, hl, body)
            if code == 1009:
                # GFX_DefineExternalImage: id, format, width, height, name len, name
                fmt, w, h = struct.unpack_from('<HHH', body, 2)
                nl = body[8]; ext_images[cid] = (body[9:9 + nl].decode('latin-1'), w, h)
        if code == 56:
            cnt = struct.unpack_from('<H', body, 0)[0]; q = 2
            for _ in range(cnt):
                cid = struct.unpack_from('<H', body, q)[0]; q += 2
                end = body.index(b'\0', q); exports[body[q:end].decode('latin-1')] = cid; q = end + 1
    return chars, exports, ext_images

def subtree(chars, cid, seen=None):
    seen = set() if seen is None else seen
    if cid in seen or cid not in chars: return seen
    seen.add(cid)
    code, pos, hl, body = chars[cid]
    if code == 39:
        for c in placed_ids(body): subtree(chars, c, seen)
    elif code in (2, 22, 32, 83):
        for kind, val, _ in shape_fills(body, code):
            if kind == 'bitmap' and val != 0xFFFF: subtree(chars, val, seen)
    return seen

if __name__ == '__main__':
    data = open(sys.argv[1], 'rb').read()
    chars, exports, ext = analyse(data)
    for name in sys.argv[2:]:
        cid = exports.get(name)
        if cid is None: print(name, 'not exported'); continue
        ids = subtree(chars, cid)
        colours = collections.Counter(); bitmaps = []
        for i in ids:
            code = chars[i][0]
            if code in (2, 22, 32, 83):
                for kind, val, _ in shape_fills(chars[i][3], code):
                    if kind == 'solid': colours['#%02X%02X%02X' % val[:3] + (f'/{val[3]}' if len(val) == 4 else '')] += 1
                    elif kind == 'gradient': colours['gradient'] += 1
            if i in ext: bitmaps.append(ext[i])
        kinds = collections.Counter(swf.TAG_NAMES.get(chars[i][0], chars[i][0]) for i in ids)
        print(f'{name:22} id={cid:4} parts: {dict(kinds)}  colours: {dict(colours)}  bitmaps: {bitmaps}')
