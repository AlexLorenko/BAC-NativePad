"""Minimal reader for Batman: Arkham City cooked packages (UE3 v805 / licensee 101).

- Decompresses LZO-compressed packages into a flat, uncompressed buffer.
- Parses the name, import and export tables.
"""
import struct, sys, os

# ---------------------------------------------------------------- LZO1X ----
def lzo1x_decompress(src: bytes, out_len: int) -> bytes:
    out = bytearray()
    ip = 0
    state = 0
    n = len(src)

    def copy_match(m_pos, length):
        if len(out) - m_pos >= length:
            out.extend(out[m_pos:m_pos + length])
        else:
            for k in range(length):
                out.append(out[m_pos + k])

    if src[0] > 17:
        t = src[0] - 17
        ip = 1
        if t < 4:
            out.extend(src[ip:ip + t]); ip += t
            state = t
        else:
            out.extend(src[ip:ip + t]); ip += t
            state = 4

    while ip < n:
        t = src[ip]; ip += 1
        if t < 16:
            if state == 0:
                if t == 0:
                    while src[ip] == 0:
                        t += 255; ip += 1
                    t += 15 + src[ip]; ip += 1
                t += 3
                out.extend(src[ip:ip + t]); ip += t
                state = 4
                continue
            elif state != 4:
                nxt = t & 3
                m_pos = len(out) - 1 - (t >> 2) - (src[ip] << 2); ip += 1
                copy_match(m_pos, 2)
            else:
                nxt = t & 3
                m_pos = len(out) - (1 + 0x0800) - (t >> 2) - (src[ip] << 2); ip += 1
                copy_match(m_pos, 3)
        elif t >= 64:
            nxt = t & 3
            m_pos = len(out) - 1 - ((t >> 2) & 7) - (src[ip] << 3); ip += 1
            copy_match(m_pos, (t >> 5) + 1)
        elif t >= 32:
            length = (t & 31) + 2
            if length == 2:
                while src[ip] == 0:
                    length += 255; ip += 1
                length += 31 + src[ip]; ip += 1
            v = src[ip] | (src[ip + 1] << 8); ip += 2
            m_pos = len(out) - 1 - (v >> 2)
            nxt = v & 3
            copy_match(m_pos, length)
        else:
            length = (t & 7) + 2
            if length == 2:
                while src[ip] == 0:
                    length += 255; ip += 1
                length += 7 + src[ip]; ip += 1
            v = src[ip] | (src[ip + 1] << 8); ip += 2
            m_pos = len(out) - ((t & 8) << 11) - (v >> 2)
            if m_pos == len(out):
                break  # end of stream
            m_pos -= 0x4000
            nxt = v & 3
            copy_match(m_pos, length)
        state = nxt
        if nxt:
            out.extend(src[ip:ip + nxt]); ip += nxt

    if len(out) != out_len:
        raise ValueError(f"LZO size mismatch: got {len(out)}, expected {out_len}")
    return bytes(out)

# -------------------------------------------------------------- package ----
TAG = 0x9E2A83C1

class Reader:
    def __init__(self, data, pos=0):
        self.d = data; self.p = pos
    def i32(self):
        v = struct.unpack_from('<i', self.d, self.p)[0]; self.p += 4; return v
    def u32(self):
        v = struct.unpack_from('<I', self.d, self.p)[0]; self.p += 4; return v
    def u64(self):
        v = struct.unpack_from('<Q', self.d, self.p)[0]; self.p += 8; return v
    def fstring(self):
        n = self.i32()
        if n == 0: return ''
        if n > 0:
            s = self.d[self.p:self.p + n]; self.p += n
            return s.rstrip(b'\0').decode('latin-1')
        s = self.d[self.p:self.p - 2 * n]; self.p += -2 * n
        return s.decode('utf-16-le').rstrip('\0')


class Package:
    def __init__(self, path):
        self.path = path
        raw = open(path, 'rb').read()
        r = Reader(raw)
        assert r.u32() == TAG, 'not a UE3 package'
        self.ver = struct.unpack_from('<H', raw, 4)[0]; self.lic = struct.unpack_from('<H', raw, 6)[0]; r.p = 8
        self.header_size = r.i32()
        self.folder = r.fstring()
        self.flags_pos = r.p
        self.pkg_flags = r.u32()
        self.name_count, self.name_off = r.i32(), r.i32()
        self.export_count, self.export_off = r.i32(), r.i32()
        self.import_count, self.import_off = r.i32(), r.i32()
        self.depends_off = r.i32()
        self.ie_guids_off, self.import_guids, self.export_guids, self.thumb_off = r.i32(), r.i32(), r.i32(), r.i32()
        r.p += 16                                   # package GUID
        gen_count = r.i32(); r.p += 12 * gen_count  # generations
        self.engine_ver, self.cooker_ver = r.i32(), r.i32()
        self.comp_flags_pos = r.p
        self.comp_flags = r.u32()
        nchunks = r.i32()
        self.chunks = [tuple(r.i32() for _ in range(4)) for _ in range(nchunks)]
        self.summary_end = r.p                      # end of summary incl. chunk table
        self.summary_tail = raw[r.p:self.chunks[0][0] if self.chunks else r.p]  # bytes after chunk table (if any)

        if self.comp_flags and self.chunks:
            total = max(u_off + u_size for u_off, u_size, _, _ in self.chunks)
            buf = bytearray(total)
            buf[:self.comp_flags_pos] = raw[:self.comp_flags_pos]
            for u_off, u_size, c_off, c_size in self.chunks:
                buf[u_off:u_off + u_size] = self._decompress_chunk(raw, c_off, u_size)
            self.data = bytes(buf)
        else:
            self.data = raw
        self._parse_tables()

    def _decompress_chunk(self, raw, c_off, u_size):
        r = Reader(raw, c_off)
        assert r.u32() == TAG, f'bad chunk tag at {c_off}'
        block = r.i32(); csum = r.i32(); usum = r.i32()
        nblocks = (usum + block - 1) // block
        sizes = [(r.i32(), r.i32()) for _ in range(nblocks)]
        out = bytearray(); p = r.p
        for c, u in sizes:
            out += lzo1x_decompress(raw[p:p + c], u); p += c
        assert len(out) == u_size
        return bytes(out)

    def _parse_tables(self):
        r = Reader(self.data, self.name_off)
        self.names = []
        for _ in range(self.name_count):
            self.names.append(r.fstring()); r.u64()
        r = Reader(self.data, self.import_off)
        self.imports = []
        for _ in range(self.import_count):
            cpkg = r.i32(); r.i32(); cname = r.i32(); r.i32(); outer = r.i32(); oname = r.i32(); onum = r.i32()
            self.imports.append(dict(class_pkg=self.names[cpkg], class_name=self.names[cname], outer=outer, name=self.names[oname], num=onum))
        r = Reader(self.data, self.export_off)
        self.exports = []
        for i in range(self.export_count):
            e = dict(index=i + 1, entry_pos=r.p)
            e['class'] = r.i32(); e['super'] = r.i32(); e['outer'] = r.i32()
            e['name'] = self.names[r.i32()]; e['num'] = r.i32()
            e['archetype'] = r.i32()
            e['batman_extra'] = r.i32()              # licensee-specific field (Arkham City)
            e['obj_flags'] = r.u64()
            e['size_pos'] = r.p
            e['size'] = r.i32(); e['offset'] = r.i32()
            e['export_flags'] = r.u32()
            nnet = r.i32(); r.p += 4 * nnet
            r.p += 16  # package guid
            e['pkg_flags'] = r.u32()
            self.exports.append(e)

    def obj_name(self, idx):
        if idx > 0:
            e = self.exports[idx - 1]; n = e['name'] + (f"_{e['num'] - 1}" if e['num'] else '')
            return n
        if idx < 0:
            im = self.imports[-idx - 1]; return im['name']
        return 'None'

    def full_name(self, idx):
        parts = []
        while idx:
            parts.append(self.obj_name(idx))
            idx = self.exports[idx - 1]['outer'] if idx > 0 else self.imports[-idx - 1]['outer']
        return '.'.join(reversed(parts))

    def class_name(self, e):
        c = e['class']
        return 'Class' if c == 0 else self.obj_name(c)

    def export_data(self, e):
        return self.data[e['offset']:e['offset'] + e['size']]


if __name__ == '__main__':
    pkg = Package(sys.argv[1])
    print(f"{os.path.basename(pkg.path)}: ver {pkg.ver}/{pkg.lic} names {pkg.name_count} imports {pkg.import_count} "
          f"exports {pkg.export_count} compression {pkg.comp_flags} chunks {len(pkg.chunks)} uncompressed {len(pkg.data)}")
    flt = sys.argv[2].lower() if len(sys.argv) > 2 else None
    for e in pkg.exports:
        cls = pkg.class_name(e); fn = pkg.full_name(e['index'])
        if flt and flt not in (cls + ' ' + fn).lower():
            continue
        print(f"{e['index']:5} {cls:28} {e['size']:9}  {fn}")
