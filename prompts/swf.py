"""Scaleform (GFX/CFX) movie helpers: extract from SwfMovie exports and list tags/strings."""
import struct, zlib, re

def extract_gfx(export_bytes: bytes):
    """Return (offset_in_export, swf_bytes_uncompressed, was_compressed) or None."""
    for sig in (b'GFX', b'CFX', b'FWS', b'CWS'):
        i = export_bytes.find(sig)
        while i >= 0:
            ver = export_bytes[i + 3]
            size = struct.unpack_from('<I', export_bytes, i + 4)[0]
            if 5 <= ver <= 20 and 16 < size < 50_000_000:
                body = export_bytes[i:]
                if sig in (b'CFX', b'CWS'):
                    try:
                        data = body[:8] + zlib.decompress(body[8:])
                    except zlib.error:
                        i = export_bytes.find(sig, i + 1); continue
                    return i, data, True
                return i, body[:size], False
            i = export_bytes.find(sig, i + 1)
    return None


def iter_tags(swf: bytes):
    """Yield (tag_code, tag_offset, header_len, body) for a decompressed SWF/GFX."""
    nbits = swf[8] >> 3
    rect_bytes = (5 + 4 * nbits + 7) // 8
    p = 8 + rect_bytes + 4  # rect + frame rate + frame count
    while p + 2 <= len(swf):
        code_len = struct.unpack_from('<H', swf, p)[0]
        code, ln = code_len >> 6, code_len & 0x3F
        hdr = 2
        if ln == 0x3F:
            ln = struct.unpack_from('<I', swf, p + 2)[0]; hdr = 6
        yield code, p, hdr, swf[p + hdr:p + hdr + ln]
        if code == 0:
            break
        p += hdr + ln


TAG_NAMES = {0: 'End', 1: 'ShowFrame', 2: 'DefineShape', 9: 'SetBackgroundColor', 12: 'DoAction', 20: 'DefineBitsLossless',
             21: 'DefineBitsJPEG2', 22: 'DefineShape2', 26: 'PlaceObject2', 32: 'DefineShape3', 36: 'DefineBitsLossless2',
             37: 'DefineEditText', 39: 'DefineSprite', 43: 'FrameLabel', 48: 'DefineFont2', 56: 'ExportAssets',
             57: 'ImportAssets', 59: 'DoInitAction', 69: 'FileAttributes', 70: 'PlaceObject3', 71: 'ImportAssets2',
             73: 'DefineFontAlignZones', 75: 'DefineFont3', 76: 'SymbolClass', 82: 'DoABC', 83: 'DefineShape4', 88: 'DefineFontName',
             1000: 'GFX_ExporterInfo', 1001: 'GFX_FontTextureInfo', 1002: 'GFX_DefineExternalGradient', 1003: 'GFX_DefineGradientMap',
             1004: 'GFX_DefineCompactedFont', 1005: 'GFX_DefineExternalSound', 1006: 'GFX_DefineExternalStreamSound',
             1008: 'GFX_DefineSubImage', 1009: 'GFX_DefineExternalImage'}


def strings(blob: bytes, minlen=3):
    return [m.group().decode('latin-1') for m in re.finditer(rb'[\x20-\x7e]{%d,}' % minlen, blob)]
