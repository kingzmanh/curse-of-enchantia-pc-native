"""x86-16 real-mode DOS (MZ .EXE) -> C static recompiler.

usage: recompmz.py GAME.EXE outdir [--load 0x1010] [--code-end 0xf310]

Built on recomp16.py (Robot City's 16-bit NE recompiler): the program is loaded
at a fixed paragraph (LOAD), relocations add LOAD to the segment words, and the
code is treated as one code "segment" number 1 (addresses 1:offset).  CS reads
give LOAD; ds/es/ss loads go through rt_load_seg (base = value * 16).
Extra entry points (interrupt handlers, indirect targets found at run time):
tools/extra_mz.txt, one "offset" (hex) per line.
"""
import sys, os, re, struct, collections, argparse
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from capstone import Cs, CS_ARCH_X86, CS_MODE_16
import recomp16 as R16

ap = argparse.ArgumentParser()
ap.add_argument('exe'); ap.add_argument('outdir')
ap.add_argument('--load', default='0x1010')
ap.add_argument('--code-end', default=None, help='end of the code part of the image (default: start of the data segment)')
args = ap.parse_args()
LOAD = int(args.load, 0)


class Seg:
    def __init__(self, idx, data, is_data):
        self.idx = idx; self.data = data; self.is_data = is_data; self.relocs = []; self.alloc = len(data); self.flags = 0


class FakeNE:
    pass


class MZProg:
    def __init__(self, path, code_end):
        d = open(path, 'rb').read()
        e = struct.unpack_from('<14H', d, 0)
        hdr = e[4] * 16
        size = (e[2] - 1) * 512 + (e[1] or 512)
        img = bytearray(d[hdr:size])
        self.relocs = []
        for i in range(e[3]):
            off, seg = struct.unpack_from('<HH', d, e[12] + 4 * i)
            lin = seg * 16 + off
            v = struct.unpack_from('<H', img, lin)[0]
            struct.pack_into('<H', img, lin, (v + LOAD) & 0xffff)
            self.relocs.append(lin)
        self.image = bytes(img)
        self.cs, self.ip, self.ss, self.sp = e[11], e[10], e[7], e[8]
        self.minalloc, self.maxalloc = e[5], e[6]
        # the code segment: from 0 to the first relocated data segment (or code_end)
        if code_end is None:
            segs = sorted(set(struct.unpack_from('<H', img, l)[0] - LOAD for l in self.relocs))
            code_end = min(s * 16 for s in segs if s > 0) if segs else len(img)
        self.code_end = code_end
        code = img[:min(0x10000, len(img))]
        self.md = Cs(CS_ARCH_X86, CS_MODE_16); self.md.detail = True
        n = FakeNE(); n.segs = [Seg(1, bytes(code[:code_end]), False)]
        self.ne = n
        self.code_segs = [1]
        self.img = {1: bytearray(code)}
        self.apis = []
        self.icache = {}

    def seg_of_sel(self, sel):
        return 1 if sel == LOAD else None

    def in_code(self, a):
        return (a >> 16) == 1 and (a & 0xffff) < self.code_end

    def insn(self, a):
        i = self.icache.get(a)
        if i is None and a not in self.icache:
            o = a & 0xffff
            i = None
            if (a >> 16) == 1 and o < self.code_end:
                try:
                    i = next(self.md.disasm(bytes(self.img[1][o:o + 16]), a, 1))
                except StopIteration:
                    i = None
            self.icache[a] = i
        return i

    def rd16(self, a):
        return struct.unpack_from('<H', self.img[1], a & 0xffff)[0]


# CS is the load paragraph everywhere a selector would be pushed or read
R16.SEL = lambda i: LOAD
R16.MOD = 'cu'


def main():
    p = MZProg(args.exe, int(args.code_end, 0) if args.code_end else None)
    entries = [(1 << 16) | p.ip]
    # interrupt handlers: "mov dx, imm ... mov ax, 25xxh / mov ah, 25h ... int 21h"
    md = Cs(CS_ARCH_X86, CS_MODE_16)
    code = bytes(p.img[1][:p.code_end])
    xf = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'extra_mz.txt')
    if os.path.exists(xf):
        for l in open(xf):
            l = l.split('#')[0].strip()
            if l:
                entries.append((1 << 16) | int(l, 16))
    funcs = R16.analyze(p, entries, set())
    # pass: immediate "mov dx/reg, imm" that land on code start bytes of interrupt handlers are
    # left to extra_mz.txt (the runtime logs every unknown target it is asked to run)
    of = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'override_mz.txt')
    overrides = [int(x, 16) for x in open(of).read().split()] if os.path.exists(of) else []
    g = R16.Gen16(p, funcs, {})
    g.interproc()
    os.makedirs(args.outdir, exist_ok=True)
    files = []
    groups = collections.OrderedDict()
    for e in sorted(funcs):
        groups.setdefault((e & 0xffff) >> 12, []).append(e)
    for part, chunk in groups.items():
        fn = os.path.join(args.outdir, 'gen_%02d.c' % part)
        body = []
        for e in chunk:
            body += g.gen_func(funcs[e]); body.append('')
        btxt = '\n'.join(body)
        for ov in overrides:     # tools/override_mz.txt: the runtime supplies these; the game's own stays as <name>_orig
            btxt = btxt.replace('void cu_01_%04x(void)\n{' % ov, 'void cu_01_%04x_orig(void)\n{' % ov)
        names = sorted(set(re.findall(r'\b(cu_[0-9a-f]{2}_[0-9a-f]{4})\(\);', btxt)))
        txt = '/* generated by tools/recompmz.py - do not edit */\n#include "cpu.h"\n\n' + '\n'.join('void %s(void);' % nm for nm in names) + '\n\n' + btxt + '\n'
        if not os.path.exists(fn) or open(fn).read() != txt:
            open(fn, 'w').write(txt)
        files.append(fn)
    for fn in os.listdir(args.outdir):
        full = os.path.join(args.outdir, fn)
        if fn.startswith('gen_') and fn.endswith('.c') and full not in files:
            os.remove(full)
    tab = ['/* generated */', '#include "cpu.h"']
    for e in sorted(funcs):
        tab.append('void %s(void);' % R16.fn_name(e))
    tab.append('const FuncEnt cu_functab[] = {')
    for e in sorted(funcs):
        tab.append('    {0x%xu, %s},' % (e, R16.fn_name(e)))
    tab.append('};')
    tab.append('const int cu_nfuncs = %d;' % len(funcs))
    open(os.path.join(args.outdir, 'functab.c'), 'w').write('\n'.join(tab) + '\n')
    with open(os.path.join(args.outdir, 'image.bin'), 'wb') as fo:
        fo.write(struct.pack('<HHHHHHHH', LOAD, p.cs, p.ip, p.ss, p.sp, p.minalloc, p.maxalloc, 0))
        fo.write(p.image)
    print('functions', len(funcs), 'files', len(files), 'code bytes', p.code_end, 'image', len(p.image))
    print('unimplemented:', dict(g.unimpl.most_common()))


if __name__ == '__main__':
    main()
