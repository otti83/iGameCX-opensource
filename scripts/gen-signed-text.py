#!/usr/bin/env python3
"""Put the code section of an ARM64 PE module into a signed Mach-O library."""
import argparse, os, struct, subprocess, sys, tempfile

EXEC = 0x20000000

def rounded(addr, size, mask): return ((addr & mask) + size + mask) & ~mask

class PE:
    def __init__(self, path):
        self.path = path
        self.data = open(path, "rb").read()
        d = self.data
        if d[:2] != b"MZ": raise ValueError("not a PE")
        pe = struct.unpack_from("<I", d, 0x3c)[0]
        if d[pe:pe+4] != b"PE\0\0": raise ValueError("bad PE signature")
        coff = pe + 4
        self.machine, count, _, _, _, opt_size, _ = struct.unpack_from("<HHIIIHH", d, coff)
        opt = coff + 20
        if struct.unpack_from("<H", d, opt)[0] != 0x20b: raise ValueError("not PE32+")
        self.alignment = struct.unpack_from("<I", d, opt + 32)[0]
        self.reloc_rva, self.reloc_size = struct.unpack_from("<II", d, opt + 112 + 40)
        self.sections = []
        for i in range(count):
            off = opt + opt_size + i * 40
            name = d[off:off+8].rstrip(b"\0").decode("ascii", "replace")
            vsize, va, rawsize, rawptr = struct.unpack_from("<IIII", d, off + 8)
            chars = struct.unpack_from("<I", d, off + 36)[0]
            self.sections.append((name, vsize, va, rawsize, rawptr, chars))

    def file_offset(self, rva):
        for _, vs, va, rs, rp, _ in self.sections:
            if va <= rva < va + max(vs, rs): return rp + rva - va
        return None

    def relocations(self):
        if not self.reloc_size: return []
        off = self.file_offset(self.reloc_rva)
        if off is None: return []
        result, end = [], off + self.reloc_size
        while off < end:
            page, size = struct.unpack_from("<II", self.data, off)
            if size < 8: break
            for pos in range(off + 8, off + size, 2):
                entry = struct.unpack_from("<H", self.data, pos)[0]
                if entry >> 12: result.append(page + (entry & 0xfff))
            off += size
        return result

    def executable_blob(self):
        sections = [s for s in self.sections if s[5] & EXEC]
        if len(sections) != 1: raise ValueError(f"expected one executable section, found {len(sections)}")
        name, vs, va, rs, rp, _ = sections[0]
        bad = [r for r in self.relocations() if va <= r < va + max(vs, rs)]
        if bad: raise ValueError(f"{len(bad)} relocation(s) in {name}; first RVA {bad[0]:#x}")
        mask, sector = self.alignment - 1, 0x1ff
        install = rounded(va, vs or rs, mask)
        file_start = rp & ~sector
        file_size = min(rounded(rp, rs, sector), rounded(0, vs or rs, mask))
        blob = bytearray(install)
        blob[:file_size] = self.data[file_start:file_start + file_size]
        return name, va, bytes(blob)

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("pe"); ap.add_argument("--sdk", choices=("iphoneos", "iphonesimulator", "macosx"), required=True)
    ap.add_argument("--out", required=True); ap.add_argument("--min", default="18.0", dest="minimum")
    a = ap.parse_args()
    pe = PE(a.pe)
    if pe.machine != 0xaa64: raise ValueError(f"not ARM64 PE: machine {pe.machine:#x}")
    if pe.alignment < 0x4000: raise ValueError(f"section alignment {pe.alignment:#x} is below 16K")
    section, rva, blob = pe.executable_blob()
    triple = f"arm64-apple-ios{a.minimum}" + ("-simulator" if a.sdk == "iphonesimulator" else "")
    if a.sdk == "macosx":
        triple = "arm64-apple-macos13.0"
    with tempfile.TemporaryDirectory() as tmp:
        binary = os.path.join(tmp, "text.bin"); asm = os.path.join(tmp, "text.S")
        open(binary, "wb").write(blob)
        open(asm, "w").write(
            f'.section __TEXT,__igxtext\n.p2align 14\n.incbin "{binary}"\n'
            '.section __DATA,__data\n.globl _igx_signed_text_marker\n.p2align 3\n'
            '_igx_signed_text_marker:\n.quad 0x3158455449474958\n')
        subprocess.run(["xcrun", "--sdk", a.sdk, "clang", "-dynamiclib", "-target", triple,
                        "-o", a.out, asm, "-Wl,-install_name,@rpath/" + os.path.basename(a.out)], check=True)
    lines = subprocess.check_output(["otool", "-l", a.out], text=True).splitlines()
    addr = offset = size = None
    for i, line in enumerate(lines):
        if line.strip() == "sectname __igxtext":
            for value in lines[i:i+12]:
                fields = value.split()
                if len(fields) == 2 and fields[0] == "addr": addr = int(fields[1], 16)
                if len(fields) == 2 and fields[0] == "size": size = int(fields[1], 16)
                if len(fields) == 2 and fields[0] == "offset": offset = int(fields[1])
            break
    if offset is None or offset % 0x4000 or not addr or addr % 0x4000: raise ValueError("Mach-O blob is not 16K aligned")
    with open(a.out, "rb") as stream:
        stream.seek(offset)
        if stream.read(len(blob)) != blob: raise ValueError("Mach-O bytes differ from mapped PE text")
    print(f"signed-text {os.path.basename(a.pe)} {section} rva={rva:#x} size={len(blob):#x} offset={offset:#x}")

if __name__ == "__main__":
    try: main()
    except Exception as exc:
        print(f"gen-signed-text: {exc}", file=sys.stderr); sys.exit(2)
