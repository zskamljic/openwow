"""Minimal PE helpers for reading Wow.exe (12340) by virtual address."""
import struct


class PE:
    def __init__(self, path):
        self.data = open(path, "rb").read()
        pe = struct.unpack_from("<I", self.data, 0x3C)[0]
        nsec = struct.unpack_from("<H", self.data, pe + 6)[0]
        opt = struct.unpack_from("<H", self.data, pe + 20)[0]
        self.image_base = struct.unpack_from("<I", self.data, pe + 24 + 28)[0]
        self.sections = []
        o = pe + 24 + opt
        for i in range(nsec):
            name, vsize, va, rsize, roff = struct.unpack_from("<8sIIII", self.data, o + 40 * i)
            self.sections.append((name.rstrip(b"\0").decode(), self.image_base + va, vsize, roff, rsize))

    def offset(self, va):
        for _, start, vsize, roff, rsize in self.sections:
            if start <= va < start + max(vsize, rsize):
                rel = va - start
                return roff + rel if rel < rsize else None  # None: zero-initialised (bss)
        return None

    def va(self, offset):
        """Inverse of offset(): file offset -> virtual address, or None."""
        for _, start, _vsize, roff, rsize in self.sections:
            if roff <= offset < roff + rsize:
                return start + (offset - roff)
        return None

    def u32(self, va):
        off = self.offset(va)
        return 0 if off is None else struct.unpack_from("<I", self.data, off)[0]

    def cstr(self, va, limit=256):
        off = self.offset(va)
        if off is None:
            return None
        end = self.data.find(b"\0", off, off + limit)
        if end < 0:
            return None
        try:
            return self.data[off:end].decode("ascii")
        except UnicodeDecodeError:
            return None
