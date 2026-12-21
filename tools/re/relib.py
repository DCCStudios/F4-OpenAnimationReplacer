"""Small static RE toolkit for Fallout4 exes. Usage: from relib import Exe; e=Exe('og'|'ng'|'ae')
All addresses are VAs with the image's preferred base (0x140000000)."""
import struct, bisect, os, re
import numpy as np
from capstone import Cs, CS_ARCH_X86, CS_MODE_64
D = r"e:/Fallout 4 Modding/F4SE/PluginTemplate/Game EXEs/"
A = r"e:/Fallout 4 Modding/F4SE/PluginTemplate/BethesdaGhidraScripts-main/addresslibrary/f4/"
FILES = {'og': (D+"Fallout4_OG.unpacked.exe", A+"version-1-10-163-0.bin"),
         'ng': (D+"Fallout4_NG.exe.unpacked.exe", A+"version-1-10-984-0.bin"),
         'ae': (D+"Fallout4_AE.exe", None)}
class Exe:
    def __init__(self, tag):
        self.tag = tag; path, binp = FILES[tag]
        self.data = d = open(path, 'rb').read()
        pe = struct.unpack_from('<I', d, 0x3C)[0]
        nsec = struct.unpack_from('<H', d, pe+6)[0]; optsz = struct.unpack_from('<H', d, pe+20)[0]
        self.base = struct.unpack_from('<Q', d, pe+24+24)[0]
        self.secs = []
        for i in range(nsec):
            o = pe+24+optsz+i*40; nm = d[o:o+8].rstrip(b'\0').decode('latin1')
            vs, va, rs, rp = struct.unpack_from('<IIII', d, o+8); self.secs.append((nm, va, vs, rp, rs))
        # exception directory (.pdata) -> function starts/ends
        exc_rva, exc_sz = struct.unpack_from('<II', d, pe+24+112+3*8)
        o = self.rva2off(exc_rva); n = exc_sz//12
        arr = np.frombuffer(d, dtype='<u4', count=n*3, offset=o).reshape(n, 3)
        self.fstart = arr[:, 0].astype(np.int64); self.fend = arr[:, 1].astype(np.int64)
        self.md = Cs(CS_ARCH_X86, CS_MODE_64); self.md.detail = False
        self.id2off = {}; self.off2id = {}
        if binp and os.path.exists(binp): self._loadids(binp)
        self._xcache = None
    def _loadids(self, p):
        raw = open(p, 'rb').read()
        if self.tag == 'og':   # flat (offset,id) u64 pairs
            for i in range(len(raw)//16):
                v0, v1 = struct.unpack_from('<QQ', raw, i*16); self.id2off[v1] = v0
        else:
            try:
                for i in range(len(raw)//16):
                    v0, v1 = struct.unpack_from('<QQ', raw, i*16); self.id2off[v1] = v0
            except Exception: pass
        self.off2id = {v: k for k, v in self.id2off.items()}
    def sec(self, name):
        for s in self.secs:
            if s[0] == name: return s
    def rva2off(self, rva):
        for nm, va, vs, rp, rs in self.secs:
            if va <= rva < va+max(vs, rs):
                o = rp+(rva-va); return o if (rva-va) < rs else None
    def off2va(self, off):
        for nm, va, vs, rp, rs in self.secs:
            if rp <= off < rp+rs: return self.base+va+(off-rp)
    def va2off(self, va): return self.rva2off(va-self.base)
    def rd(self, va, n):
        o = self.va2off(va); return self.data[o:o+n] if o is not None else None
    def u64(self, va): return struct.unpack('<Q', self.rd(va, 8))[0]
    def u32(self, va): return struct.unpack('<I', self.rd(va, 4))[0]
    def cstr(self, va, maxn=200):
        b = self.rd(va, maxn)
        if not b: return None
        return b.split(b'\0')[0].decode('latin1')
    def func(self, va):
        """(start_va, end_va) of the function containing va, from .pdata."""
        rva = va-self.base; i = bisect.bisect_right(self.fstart, rva)-1
        if i >= 0 and self.fstart[i] <= rva < self.fend[i]: return self.base+int(self.fstart[i]), self.base+int(self.fend[i])
        return None
    def idof(self, va):
        return self.off2id.get(va-self.base)
    def find_bytes(self, pat, secname=None):
        out = []; rng = [(s[3], s[3]+s[4]) for s in self.secs if secname in (None, s[0])]
        for a, b in rng:
            i = self.data.find(pat, a, b)
            while i != -1:
                out.append(self.off2va(i)); i = self.data.find(pat, i+1, b)
        return out
    def find_str(self, s, exact=True):
        pat = s.encode()+(b'\0' if exact else b'')
        res = []
        for va in self.find_bytes(pat):
            if not exact or self.rd(va-1, 1) in (b'\0', None) or True: res.append(va)
        return res
    def xrefs(self, target):
        """VAs of instructions' rel32 fields (in .text) that resolve to target. Returns list of (field_va, containing_func_start)."""
        nm, va, vs, rp, rs = self.sec('.text')
        if self._xcache is None:
            buf = np.frombuffer(self.data, dtype=np.uint8, count=rs, offset=rp)
            self._xcache = buf
        buf = self._xcache; n = len(buf)-4
        b = buf.astype(np.int64)
        v = b[0:n] | (b[1:n+1] << 8) | (b[2:n+2] << 16) | (b[3:n+3] << 24)
        v = np.where(v >= 2**31, v-2**32, v)
        tgt = np.arange(n, dtype=np.int64)+self.base+va+4+v
        self._tgt = tgt
        self.xrefs = self._xrefs_fast
        return self._xrefs_fast(target)
    def _xrefs_fast(self, target):
        nm, va, vs, rp, rs = self.sec('.text')
        idx = np.nonzero(self._tgt == target)[0]
        out = []
        for i in idx:
            fva = self.base+va+int(i); f = self.func(fva); out.append((fva, f[0] if f else None))
        return out
    def ptr_refs(self, target):
        """VAs in data sections holding the absolute 64-bit pointer `target`."""
        return self.find_bytes(struct.pack('<Q', target))
    def dis(self, va, n=80, end=None, maxb=None):
        f = self.func(va)
        if end is None: end = f[1] if f else va+0x400
        o = self.va2off(va); out = []
        for k, ins in enumerate(self.md.disasm(self.data[o:o+(end-va)], va)):
            out.append(ins)
            if k+1 >= n: break
        return out
    def show(self, va, n=80, end=None):
        for ins in self.dis(va, n, end):
            note = ''
            m = re.search(r'0x([0-9a-f]{9,})', ins.op_str)
            if m:
                t = int(m.group(1), 16)
                if ins.mnemonic in ('call', 'jmp'):
                    i = self.idof(t); note = '  ; id %s' % i if i else ''
                else:
                    s = self.cstr(t, 60) if self.va2off(t) is not None else None
                    if s and len(s) >= 4 and all(32 <= ord(c) < 127 for c in s): note = '  ; "%s"' % s
            print("  %X: %-8s %s%s" % (ins.address, ins.mnemonic, ins.op_str, note))
    def calls(self, va):
        """direct call/jmp targets inside the function containing va."""
        f = self.func(va); out = []
        for ins in self.dis(f[0], 100000, f[1]):
            if ins.mnemonic in ('call',) and ins.op_str.startswith('0x'): out.append((ins.address, int(ins.op_str, 16)))
        return out
    # ---- RTTI ----
    def rtti_vtables(self, classname):
        """vtable VAs for MSVC class name like 'hkbCharacterSetup' (searches .?AV<name>@@ and .?AU)."""
        res = []
        for pre in (b'.?AV', b'.?AU'):
            for sva in self.find_bytes(pre+classname.encode()+b'@@\0'):
                td = sva-0x10; td_rva = td-self.base
                # complete object locators: signature=1, offset, cdOffset, pTypeDescriptor(rva)
                for hit in self.find_bytes(struct.pack('<I', td_rva)):
                    col = hit-0xC
                    b = self.rd(col, 4)
                    if b != b'\x01\0\0\0': continue
                    off_in_obj = self.u32(col+4)
                    for p in self.ptr_refs(col):
                        res.append((p+8, off_in_obj))
        return res
    def vfuncs(self, vt, n=40):
        out = []
        for i in range(n):
            p = self.u64(vt+i*8)
            if self.func(p) is None: break
            out.append(p)
        return out
