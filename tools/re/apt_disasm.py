"""Read-only disassembler for the front end's Apt scripts (BIGF archives under fe/ion).

    python tools/re/apt_disasm.py <archive.big> [--grep TEXT]

Walks the movie in entry "0" (frames, sprites, PlaceObject clip actions, InitActions) and
prints every action stream with the constant file's (entry "1") strings resolved. Opcode
names follow EA's Apt (Flash 7 actions plus EA's 0x59-0x76 and 0xA1-0xB9 shortcuts);
operands are 4-byte aligned in the absolute file position, as shared/frontend/branding_assets.cpp's Asm
writes them. Never writes files.
"""
import argparse
import pathlib
import struct
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from frontend_asset_probe import unpack  # noqa: E402

NAMES = {
    0x00: "End", 0x04: "NextFrame", 0x05: "PrevFrame", 0x06: "Play", 0x07: "Stop",
    0x0A: "Add", 0x0B: "Subtract", 0x0C: "Multiply", 0x0D: "Divide", 0x0E: "Equal",
    0x0F: "Less", 0x10: "And", 0x11: "Or", 0x12: "Not", 0x13: "StringEquals",
    0x14: "StringLength", 0x15: "SubString", 0x17: "Pop", 0x18: "ToInteger",
    0x1C: "GetVariable", 0x1D: "SetVariable", 0x20: "SetTarget2", 0x21: "StringAdd",
    0x22: "GetProperty", 0x23: "SetProperty", 0x24: "CloneSprite", 0x25: "RemoveSprite",
    0x26: "Trace", 0x27: "StartDrag", 0x28: "EndDrag", 0x29: "StringLess", 0x2A: "Throw",
    0x2B: "CastOp", 0x2C: "ImplementsOp", 0x30: "RandomNumber", 0x34: "GetTime",
    0x3A: "Delete", 0x3B: "Delete2", 0x3C: "DefineLocal", 0x3D: "CallFunction", 0x3E: "Return",
    0x3F: "Modulo", 0x40: "NewObject", 0x41: "DefineLocal2", 0x42: "InitArray",
    0x43: "InitObject", 0x44: "TypeOf", 0x45: "TargetPath", 0x46: "Enumerate", 0x47: "Add2",
    0x48: "Less2", 0x49: "Equals2", 0x4A: "ToNumber", 0x4B: "ToString", 0x4C: "PushDuplicate",
    0x4D: "StackSwap", 0x4E: "GetMember", 0x4F: "SetMember", 0x50: "Increment",
    0x51: "Decrement", 0x52: "CallMethod", 0x53: "NewMethod", 0x54: "InstanceOf",
    0x55: "Enumerate2", 0x59: "PushZero", 0x5A: "PushOne", 0x5B: "CallFunctionPop",
    0x5C: "CallFunction*", 0x5D: "CallMethodPop", 0x5E: "CallMethod*", 0x60: "BitAnd",
    0x61: "BitOr", 0x62: "BitXor", 0x63: "Shl", 0x64: "Shr", 0x65: "UShr", 0x66: "StrictEquals",
    0x67: "Greater", 0x68: "StringGreater", 0x69: "Extends", 0x70: "PushThis",
    0x71: "PushGlobal", 0x72: "ZeroVar", 0x73: "PushTrue", 0x74: "PushFalse", 0x75: "PushNull",
    0x76: "PushUndefined", 0x81: "GotoFrame", 0x83: "GetURL", 0x87: "StoreRegister",
    0x88: "ConstantPool", 0x8A: "WaitForFrame", 0x8B: "SetTarget", 0x8C: "GotoLabel",
    0x8E: "DefineFunction2", 0x94: "With", 0x96: "Push", 0x99: "Jump", 0x9A: "GetURL2",
    0x9B: "DefineFunction", 0x9D: "If", 0x9E: "Call", 0x9F: "GotoFrame2",
    0xA1: "PushString", 0xA2: "PushConst", 0xA3: "PushConstW", 0xA4: "GetStringVar",
    0xA5: "GetStringMember", 0xA6: "SetStringVar", 0xA7: "SetStringMember",
    0xAE: "PushValueOfVar", 0xAF: "GetNamedMember", 0xB0: "CallNamedFunctionPop",
    0xB1: "CallNamedFunction", 0xB2: "CallNamedMethodPop", 0xB3: "CallNamedMethod",
    0xB4: "PushFloat", 0xB5: "PushByte", 0xB6: "PushShort", 0xB7: "PushLong",
    0xB8: "IfFalse", 0xB9: "PushRegister",
}
CONST1 = {0xA2, 0xAE, 0xAF, 0xB0, 0xB1, 0xB2, 0xB3}  # one-byte constant index


def big_entries(path):
    d = pathlib.Path(path).read_bytes()
    n = struct.unpack_from(">I", d, 8)[0]
    c, out = 16, {}
    for _ in range(n):
        o, s = struct.unpack_from(">II", d, c)
        c += 8
        e = d.index(b"\0", c)
        name = d[c:e].decode()
        c = e + 1
        if s:
            out[name] = unpack(d[o:o + s])
    return out


class Apt:
    def __init__(self, data, consts):
        self.d, self.c = data, consts
        self.full = data  # self.d is cut at a function's end while its body is read
        self.count = struct.unpack_from(">I", consts, 24)[0]
        self.seen, self.blocks = set(), []
        self.raw = False
        # "Apt Data:1:8" (Versus team select...): a Push lists constant-file records itself.
        self.v18 = data.startswith(b"Apt Data:1:8")
        self.pool = None  # the ConstantPool in effect: constant-file record per index

    def u32(self, p, buf=None):
        return struct.unpack_from(">I", self.d if buf is None else buf, p)[0]

    def cstr(self, p, buf=None):
        b = self.d if buf is None else buf
        if not 0 <= p < len(b):
            return f"<bad {p:#x}>"
        return b[p:b.index(b"\0", p)].decode("latin-1")

    def lit(self, i):
        """A 1:8 Push operand: a constant-file record (1 string, 2 number, 3 undefined, 4 register,
        5 bool, 6 float, 7 int, 8 another record), each Push with records of its own."""
        if i >= self.count:
            return f"<lit {i:#x}?>"
        kind, val = struct.unpack_from(">II", self.c, 32 + i * 8)
        return {1: lambda: repr(self.cstr(val, self.c)), 2: lambda: str(val), 3: lambda: "undef",
                4: lambda: f"r{val}", 5: lambda: str(bool(val)),
                6: lambda: str(struct.unpack(">f", struct.pack(">I", val))[0]) + "f",
                7: lambda: str(struct.unpack(">i", struct.pack(">I", val))[0]),
                8: lambda: self.lit(val)}.get(kind, lambda: f"<k{kind}:{val:#x}>")()

    def const(self, i):
        if self.pool is not None:
            if i >= len(self.pool):
                return f"<pool {i:#x}?>"
            i = self.pool[i]
        if i >= self.count:
            return f"<const {i:#x}?>"
        kind, val = struct.unpack_from(">II", self.c, 32 + i * 8)
        if kind == 1:
            return repr(self.cstr(val, self.c))
        if kind == 2:
            return str(val)
        return f"<k{kind}:{val:#x}>"

    # ---- movie walk -------------------------------------------------------------------
    def walk(self):
        movie = struct.unpack_from(">I", self.c, 20)[0]
        self.character(movie, "movie")

    def frames(self, count, ptr, owner):
        for f in range(min(count, 4096)):
            items, iptr = self.u32(ptr + f * 8), self.u32(ptr + f * 8 + 4)
            for k in range(min(items, 4096)):
                item = self.u32(iptr + k * 4)
                kind = self.u32(item)
                if kind == 1:
                    self.add(self.u32(item + 4), f"{owner} frame {f}")
                elif kind == 3:
                    # PlaceObject: flags, depth, character, matrix, translate, color, ratio,
                    # ?, name (+52, flag 0x20), clip depth, clip actions (+60, flag 0x80).
                    flags = self.u32(item + 4)
                    name = self.u32(item + 52) if flags & 0x20 else 0
                    clip = self.u32(item + 60) if flags & 0x80 else 0
                    label = self.cstr(name) if name else ""
                    if 0 < clip < len(self.d) - 8:
                        n, arr = self.u32(clip), self.u32(clip + 4)
                        for j in range(min(n, 64)):
                            self.add(self.u32(arr + j * 12 + 8),
                                     f"{owner} frame {f} place {label} clip {j}")
                elif kind == 8:
                    self.add(self.u32(item + 8), f"{owner} initaction sprite {self.u32(item + 4)}")

    def character(self, ptr, owner):
        if not ptr or ptr in self.seen or ptr + 8 > len(self.d):
            return
        self.seen.add(ptr)
        kind = self.u32(ptr)
        if kind == 9:  # movie
            self.frames(self.u32(ptr + 16), self.u32(ptr + 20), owner)
            n, arr = self.u32(ptr + 28), self.u32(ptr + 32)
            for i in range(min(n, 65536)):
                ch = self.u32(arr + i * 4)
                if ch and ch != ptr:
                    self.character(ch, f"char {i}")
        elif kind == 5:  # sprite
            self.frames(self.u32(ptr + 16), self.u32(ptr + 20), owner)

    def add(self, ptr, owner):
        if 0 < ptr < len(self.d):
            self.blocks.append((ptr, owner))

    # ---- disassembly ------------------------------------------------------------------
    def disasm(self, p, out, depth=0):
        d, pad = self.d, "  " * depth
        end = len(d)
        while p < end:
            op = d[p]
            at = p
            p += 1
            name = NAMES.get(op, f"op{op:02x}")
            arg = ""
            al = lambda q: (q + 3) & ~3  # noqa: E731
            if op in CONST1:
                arg = self.const(d[p]) + (f" #{d[p]:#x}" if self.raw else ""); p += 1
            elif op == 0xA3:
                arg = self.const(d[p] << 8 | d[p + 1]) + (f" #{d[p] << 8 | d[p + 1]:#x}" if self.raw else ""); p += 2
            elif op == 0xB5:
                arg = str(struct.unpack_from(">b", d, p)[0]); p += 1
            elif op == 0xB9:
                arg = f"r{d[p]}"; p += 1
            elif op == 0xB6:
                arg = str(struct.unpack_from(">h", d, p)[0]); p += 2
            elif op in (0x99, 0x9D, 0xB8):
                p = al(p); off = struct.unpack_from(">i", d, p)[0]; p += 4
                arg = f"-> {p + off:#x}"
            elif op == 0x87:
                p = al(p); arg = f"r{self.u32(p)}"; p += 4
            elif op == 0xB7:  # EA's PushLong: not aligned
                arg = str(struct.unpack_from(">i", d, p)[0]); p += 4
            elif op == 0x81:
                p = al(p); arg = str(struct.unpack_from(">i", d, p)[0]); p += 4
            elif op == 0xB4:
                p = al(p); arg = str(struct.unpack_from(">f", d, p)[0]); p += 4
            elif op in (0xA1, 0xA4, 0xA5, 0xA6, 0xA7, 0x8C, 0x8B):
                p = al(p); arg = repr(self.cstr(self.u32(p))); p += 4
            elif op == 0x83:
                p = al(p); arg = f"{self.cstr(self.u32(p))!r} {self.cstr(self.u32(p + 4))!r}"; p += 8
            elif op == 0x96 and self.v18:  # the record list may lie past a function's end
                p = al(p); n, arr = self.u32(p), self.u32(p + 4); p += 8
                arg = ", ".join(self.lit(self.u32(arr + 4 * i, self.full)) for i in range(min(n, 64)))
                if self.raw:
                    arg += " [" + ", ".join(f"#{self.u32(arr + 4 * i, self.full)}" for i in range(min(n, 64))) + "]"
            elif op == 0x96:
                p = al(p); n, arr = self.u32(p), self.u32(p + 4); p += 8
                vals = []
                for i in range(min(n, 64)):
                    kind, val = struct.unpack_from(">II", d, arr + i * 8) if arr + i * 8 + 8 <= end else (0, 0)
                    vals.append({0: lambda v: repr(self.cstr(v)), 1: lambda v: str(struct.unpack(">f", struct.pack(">I", v))[0]),
                                 2: lambda v: "null", 3: lambda v: "undef", 4: lambda v: f"r{v}",
                                 5: lambda v: str(bool(v)), 6: lambda v: str(struct.unpack(">d", d[v:v + 8])[0]) if v + 8 <= end else "dbl?",
                                 7: lambda v: str(struct.unpack(">i", struct.pack(">I", v))[0]),
                                 8: lambda v: self.const(v), 9: lambda v: self.const(v)}.get(kind, lambda v: f"k{kind}:{v:#x}")(val))
                arg = ", ".join(vals)
            elif op == 0x88:
                p = al(p); n, arr = self.u32(p), self.u32(p + 4); p += 8
                self.pool = [self.u32(arr + 4 * i) for i in range(min(n, 65536))]
                arg = f"{n} entries" 
            elif op == 0x94:
                p = al(p); arg = str(self.u32(p)); p += 4
            elif op == 0x8A:
                p = al(p); p += 5
            elif op in (0x9B, 0x8E):
                p = al(p)
                # A function's name and arguments may lie past its enclosing body.
                fname = self.cstr(self.u32(p), self.full)
                if op == 0x8E:
                    nargs, regflags, args, size = self.u32(p + 4), self.u32(p + 8), self.u32(p + 12), self.u32(p + 16)
                    params = []
                    for i in range(min(nargs, 32)):
                        params.append(f"r{self.u32(args + i * 8, self.full)}={self.cstr(self.u32(args + i * 8 + 4, self.full), self.full)}")
                    hdr = 28
                    arg = f"{fname}({', '.join(params)}) regs={(regflags >> 16) & 0xFF} flags={regflags & 0xFFFF:#x} size={size:#x}"
                else:
                    nargs, args, size = self.u32(p + 4), self.u32(p + 8), self.u32(p + 12)
                    params = [self.cstr(self.u32(args + i * 4, self.full), self.full) for i in range(min(nargs, 32))]
                    hdr = 24
                    arg = f"{fname}({', '.join(params)}) size={size:#x}"
                out.append(f"{at:06x} {pad}{name} {arg}")
                p += hdr
                body_end = p + size
                self.disasm_range(p, body_end, out, depth + 1)
                p = body_end
                continue
            elif op >= 0x80 and op not in NAMES:
                arg = "?"
            raw = f" [{d[at:p].hex()}]" if self.raw else ""
            out.append(f"{at:06x} {pad}{name} {arg}{raw}".rstrip())
            if op == 0x00 and depth == 0:
                return

    def disasm_range(self, p, end, out, depth):
        saved = self.d
        self.d = saved[:end]
        try:
            self.disasm(p, out, depth)
        finally:
            self.d = saved


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("archive")
    ap.add_argument("--grep", help="print only blocks containing this text")
    ap.add_argument("--raw", action="store_true", help="show bytes and constant-pool indexes")
    a = ap.parse_args()
    e = big_entries(a.archive)
    apt = Apt(e["0"], e["1"])
    apt.raw = a.raw
    apt.walk()
    done = set()
    for ptr, owner in apt.blocks:
        if ptr in done:
            continue
        done.add(ptr)
        out = []
        apt.pool = None
        try:
            apt.disasm(ptr, out)
        except (struct.error, IndexError, ValueError) as ex:
            out.append(f"  <stopped: {ex}>")
        text = "\n".join(out)
        if a.grep and a.grep.lower() not in text.lower():
            continue
        print(f"== {owner} @ {ptr:#x}")
        print(text)


if __name__ == "__main__":
    main()
