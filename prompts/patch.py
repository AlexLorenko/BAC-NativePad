"""PlayStation button prompts for Batman: Arkham City.

For every SwfMovie that carries both the Xbox (mXbox_*) and PS3 (mPS3_*) button icon
sets, the export names of each pair are swapped so the game's Xbox prompts show the
PlayStation artwork, and the coloured PlayStation symbols are recoloured to white.

The movie is re-deflated at level 9 into exactly its original space (zero padded), and
only the LZO blocks that changed are rewritten (as stored/literal LZO blocks), so the
package layout and every offset in it stay the same.

Usage: patch.py <in.upk> <out.upk>
"""
import sys, os, struct, zlib, colorsys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import upk, swf
from icons import Bits, skip_rect, skip_matrix, placed_ids

# ------------------------------------------------------------- shapes ----
def _recolor_bytes(buf, pos, n, changes):
    """Make a chromatic RGB(A) colour at buf[pos:pos+3] white, keep greys and alpha."""
    r, g, b = buf[pos], buf[pos + 1], buf[pos + 2]
    h, l, s = colorsys.rgb_to_hls(r / 255, g / 255, b / 255)
    if s > 0.25 and max(r, g, b) - min(r, g, b) > 40:
        buf[pos:pos + 3] = b'\xff\xff\xff'; changes.append((r, g, b))

def _gradient(buf, p, alpha, focal, changes):
    n = buf[p] & 0x0F; p += 1
    for _ in range(n):
        p += 1; _recolor_bytes(buf, p, 0, changes); p += 4 if alpha else 3
    return p + (2 if focal else 0)

def _fill_array(buf, p, ver, changes):
    cnt = buf[p]; p += 1
    if cnt == 0xFF and ver >= 2:
        cnt = struct.unpack_from('<H', buf, p)[0]; p += 2
    alpha = ver >= 3
    for _ in range(cnt):
        t = buf[p]; p += 1
        if t == 0x00:
            _recolor_bytes(buf, p, 0, changes); p += 4 if alpha else 3
        elif t in (0x10, 0x12, 0x13):
            p = skip_matrix(buf, p); p = _gradient(buf, p, alpha, t == 0x13, changes)
        elif t in (0x40, 0x41, 0x42, 0x43):
            p += 2; p = skip_matrix(buf, p)
        else:
            raise ValueError(f'unknown fill type {t:#x}')
    return p

def _line_array(buf, p, ver, changes):
    cnt = buf[p]; p += 1
    if cnt == 0xFF and ver >= 2:
        cnt = struct.unpack_from('<H', buf, p)[0]; p += 2
    for _ in range(cnt):
        p += 2  # width
        if ver == 4:
            f1, f2 = buf[p], buf[p + 1]; p += 2
            join = (f1 >> 4) & 3; has_fill = (f1 >> 3) & 1
            if join == 2: p += 2
            if has_fill:
                # single FILLSTYLE
                t = buf[p]; p += 1
                if t == 0x00: _recolor_bytes(buf, p, 0, changes); p += 4
                elif t in (0x10, 0x12, 0x13): p = skip_matrix(buf, p); p = _gradient(buf, p, True, t == 0x13, changes)
                elif t in (0x40, 0x41, 0x42, 0x43): p += 2; p = skip_matrix(buf, p)
            else:
                _recolor_bytes(buf, p, 0, changes); p += 4
        else:
            _recolor_bytes(buf, p, 0, changes); p += 4 if ver == 3 else 3
    return p

def recolor_shape(body: bytearray, code: int):
    ver = {2: 1, 22: 2, 32: 3, 83: 4}[code]
    changes = []
    p = skip_rect(body, 2)
    if ver == 4:
        p = skip_rect(body, p); p += 1
    p = _fill_array(body, p, ver, changes)
    p = _line_array(body, p, ver, changes)
    bb = Bits(body, p)
    nfill, nline = bb.u(4), bb.u(4)
    while True:
        if bb.u(1):  # edge
            straight = bb.u(1); nb = bb.u(4) + 2
            if straight:
                if bb.u(1): bb.u(nb); bb.u(nb)
                else: bb.u(1); bb.u(nb)
            else:
                bb.u(nb); bb.u(nb); bb.u(nb); bb.u(nb)
        else:
            new_styles, line_s, fill1, fill0, move = bb.u(1), bb.u(1), bb.u(1), bb.u(1), bb.u(1)
            if not (new_styles or line_s or fill1 or fill0 or move):
                break
            if move: n = bb.u(5); bb.u(n); bb.u(n)
            if fill0: bb.u(nfill)
            if fill1: bb.u(nfill)
            if line_s: bb.u(nline)
            if new_styles and ver >= 2:
                bb.align(); q = bb.byte
                q = _fill_array(body, q, ver, changes)
                q = _line_array(body, q, ver, changes)
                bb = Bits(body, q); nfill, nline = bb.u(4), bb.u(4)
    return changes

# ---------------------------------------------------------------- swf ----
def _tag_bytes(code, body, long_header=False):
    """Encode a tag, keeping the original long-header form where it was used."""
    if not long_header and len(body) < 0x3F and code not in (20, 21, 35, 36):
        return struct.pack('<H', (code << 6) | len(body)) + body
    return struct.pack('<HI', (code << 6) | 0x3F, len(body)) + body

def patch_swf(data: bytes):
    """Return (new_swf_bytes, report) or (None, reason)."""
    tags = list(swf.iter_tags(data))
    exports = {}          # name -> (tag index, entry index)
    parsed_exports = {}   # tag index -> list of [cid, name]
    chars = {}
    for ti, (code, pos, hl, body) in enumerate(tags):
        if code == 56:
            cnt = struct.unpack_from('<H', body, 0)[0]; q = 2; lst = []
            for _ in range(cnt):
                cid = struct.unpack_from('<H', body, q)[0]; q += 2
                end = body.index(b'\0', q); name = body[q:end].decode('latin-1'); q = end + 1
                exports[name] = (ti, len(lst)); lst.append([cid, name])
            parsed_exports[ti] = lst
        if code in (2, 22, 32, 83, 39, 37, 1009, 1008, 20, 21, 36, 34, 46):
            chars[struct.unpack_from('<H', body, 0)[0]] = ti
    pairs = sorted(n[6:] for n in exports if n.startswith('mXbox_') and 'mPS3_' + n[6:] in exports)
    if not pairs:
        return None, 'no icon pairs'

    def cid_of(name):
        ti, ei = exports[name]; return parsed_exports[ti][ei][0]

    def subtree(cid, seen):
        if cid in seen or cid not in chars: return
        seen.add(cid); code, pos, hl, body = tags[chars[cid]]
        if code == 39:
            for c in placed_ids(body): subtree(c, seen)

    ps_ids, other_ids = set(), set()
    for name in exports:
        target = ps_ids if name.startswith('mPS3_') else other_ids
        subtree(cid_of(name), target)
    exclusive = ps_ids - other_ids

    # 1) swap export names of each pair
    for s in pairs:
        (ta, ea), (tb, eb) = exports['mXbox_' + s], exports['mPS3_' + s]
        parsed_exports[ta][ea][1], parsed_exports[tb][eb][1] = 'mPS3_' + s, 'mXbox_' + s

    # 2) recolour PlayStation-only shapes
    new_bodies = {}
    recolored = []
    for cid in exclusive:
        ti = chars[cid]; code, pos, hl, body = tags[ti]
        if code in (2, 22, 32, 83):
            b = bytearray(body)
            ch = recolor_shape(b, code)
            if ch:
                new_bodies[ti] = bytes(b); recolored += ch

    # rebuild
    nbits = data[8] >> 3
    head_len = 8 + (5 + 4 * nbits + 7) // 8 + 4
    out = bytearray(data[:head_len])
    for ti, (code, pos, hl, body) in enumerate(tags):
        if ti in parsed_exports:
            lst = parsed_exports[ti]
            nb = struct.pack('<H', len(lst)) + b''.join(struct.pack('<H', c) + n.encode('latin-1') + b'\0' for c, n in lst)
            out += _tag_bytes(code, nb, long_header=(hl == 6))
        elif ti in new_bodies:
            # recolouring never changes the length, so the original header is reused
            out += data[pos:pos + hl] + new_bodies[ti]
        else:
            out += data[pos:pos + hl + len(body)]
    struct.pack_into('<I', out, 4, len(out))
    return bytes(out), {'pairs': len(pairs), 'recolored': sorted(set('#%02X%02X%02X' % c for c in recolored)), 'shared_skipped': len(ps_ids & other_ids)}

# ------------------------------------------------------------ package ----
def lzo_stored(data: bytes) -> bytes:
    """A valid LZO1X stream made only of literals (no compression)."""
    n = len(data)
    if n == 0:
        return b'\x11\x00\x00'
    if n <= 238:
        return bytes([17 + n]) + data + b'\x11\x00\x00'
    rem = n - 18
    k, r = divmod(rem, 255)
    if r == 0:
        k -= 1; r = 255
    return b'\x00' + b'\x00' * k + bytes([r]) + data + b'\x11\x00\x00'

def patch_movie_blob(blob: bytes):
    i = blob.find(b'CFX')
    if i < 4:
        return None, 'not a compressed GFX movie'
    arr_len = struct.unpack_from('<i', blob, i - 4)[0]
    stream_space = arr_len - 8
    d = zlib.decompressobj()
    raw = blob[:8 + i][i:i + 8] + d.decompress(blob[i + 8:i + arr_len])
    new_swf, rep = patch_swf(raw)
    if new_swf is None:
        return None, rep
    best = None
    for lvl, mem, strat in [(9, 8, 0), (9, 9, 0), (8, 9, 0), (9, 7, 0), (9, 9, 1)]:
        c = zlib.compressobj(lvl, zlib.DEFLATED, 15, mem, strat)
        z = c.compress(new_swf[8:]) + c.flush()
        if best is None or len(z) < len(best): best = z
        if len(z) <= stream_space: break
    if len(best) > stream_space:
        return None, f'recompressed movie is {len(best) - stream_space} bytes too large'
    header = b'CFX' + new_swf[3:4] + struct.pack('<I', len(new_swf))
    new_arr = header + best + b'\0' * (stream_space - len(best))
    out = blob[:i] + new_arr + blob[i + arr_len:]
    assert len(out) == len(blob)
    rep['slack'] = stream_space - len(best)
    return out, rep

def patch_package(src, dst, log=print):
    raw = open(src, 'rb').read()
    p = upk.Package(src)
    if not p.comp_flags:
        log('  package is not compressed - skipping'); return False
    buf = bytearray(p.data)
    changed = False
    for e in p.exports:
        if p.class_name(e) != 'SwfMovie':
            continue
        fn = p.full_name(e['index'])
        new_blob, rep = patch_movie_blob(p.export_data(e))
        if new_blob is None:
            if rep not in ('no icon pairs', 'not a compressed GFX movie'):
                log(f'  {fn}: SKIPPED ({rep})')
            continue
        buf[e['offset']:e['offset'] + e['size']] = new_blob
        changed = True
        log(f'  {fn}: {rep["pairs"]} prompts swapped, recoloured {rep["recolored"]}, slack {rep["slack"]} bytes')
    if not changed:
        return False

    # re-encode chunks: keep unchanged LZO blocks verbatim, store changed ones as literals
    body = bytearray()
    first_chunk_off = p.chunks[0][2]
    new_table = []
    pos = first_chunk_off
    for u_off, u_size, c_off, c_size in p.chunks:
        r = upk.Reader(raw, c_off)
        tag = r.u32(); block = r.i32(); csum = r.i32(); usum = r.i32()
        nblocks = (usum + block - 1) // block
        sizes = [(r.i32(), r.i32()) for _ in range(nblocks)]
        q = r.p; uq = u_off
        blocks = []
        for cs, us in sizes:
            orig_c = raw[q:q + cs]; q += cs
            if bytes(buf[uq:uq + us]) != p.data[uq:uq + us]:
                blocks.append((lzo_stored(bytes(buf[uq:uq + us])), us))
            else:
                blocks.append((orig_c, us))
            uq += us
        chunk = struct.pack('<Iiii', upk.TAG, block, sum(len(b) for b, _ in blocks), usum)
        chunk += b''.join(struct.pack('<ii', len(b), us) for b, us in blocks)
        chunk += b''.join(b for b, _ in blocks)
        new_table.append((u_off, u_size, pos, len(chunk)))
        body += chunk; pos += len(chunk)
    last = p.chunks[-1]
    trailing = raw[last[2] + last[3]:]
    table_pos = p.comp_flags_pos + 8
    header = bytearray(raw[:first_chunk_off])
    for k, entry in enumerate(new_table):
        struct.pack_into('<iiii', header, table_pos + 16 * k, *entry)
    with open(dst, 'wb') as f:
        f.write(header); f.write(body); f.write(trailing)
    # verify
    q = upk.Package(dst)
    assert q.data == bytes(buf), 'verification failed: re-read package differs'
    return True

if __name__ == '__main__':
    ok = patch_package(sys.argv[1], sys.argv[2])
    print('patched' if ok else 'nothing to patch')
