#!/usr/bin/env python3
"""Independent AVR semantics model for the M1-b handler gates (T10/T11 verify).

tools/enc/engine_probe.c runs binutils-assembled code through the real
gbuc_cpu_step() handlers and prints one canonical state line per instruction.
Printing engine output checks nothing, so this file is a SECOND, INDEPENDENT
implementation of the behaviour: the flag formulas are transliterated from the
upstream Simbuino opcode handlers (the golden reference, vendor/simbuino/
AtmelProcessor.cs), the cycle costs from the ATmega328P datasheet instruction
summary (with the recorded divergences), the stack/skip/branch conventions from
plan.md §6.2. It does not read src/cpu.c.

Decode is shared with the engine on purpose (tools/enc/table_scan.py, the T7
generator): the point of this model is semantics, not decode. Decode parity is
T13's job.

Shared conventions (plan decisions, not engine details):
  - fetch-advance: PC advances by the instruction size only when the handler
    wrote PC itself;
  - skip taken = 1 + size(next) cycles (datasheet 2/3 by target size; upstream
    CPSE agrees, its SBRC/SBRS/SBIC/SBIS charge a flat 2 - not copied);
  - branches taken = 2 cycles, not taken = 1;
  - stack: SP decremented BEFORE the store (datasheet layout; upstream's
    "RAM[SP.Value--]" idiom sits one byte higher - recorded divergence),
    12-bit SP wrap, push8 low then high;
  - data space: <0x20 registers, 0x20..0xFF I/O, >=0x100 SRAM with 2 KB wrap;
    IN/OUT translate the I/O address by +0x20.

Run: python3 tools/enc/model.py words.txt [max_steps]
Output is byte-for-byte comparable with tools/enc/engine_probe.c; `diff` gates.
"""
import sys

sys.path.insert(0, "tools/enc")
import table_scan as gen  # noqa: E402

ROWS = gen.build_rows()
_, RANGES = gen.leftover_ranges(ROWS)


def decode(w):
    for mask, pat, name, mid, sz, cy, _note in ROWS:
        if (w & mask) == pat:
            return name, mid, cy, sz
    for lo, hi in RANGES:
        if lo <= w <= hi:
            return ".word", "ILLEGAL", 1, 1
    return "ILLEGAL", "ILLEGAL", 1, 1


IO_BASE = 0x20
SRAM_BASE = 0x100
SRAM_MASK = 0x7FF


def q_of(w):
    """LDD/STD 6-bit displacement (upstream OpCode_LD_Z / binutils round-trip)."""
    return ((w >> 8) & 0x20) | ((w >> 7) & 0x18) | (w & 7)


def sgn(v, bits):
    v &= (1 << bits) - 1
    return v - (1 << bits) if v & (1 << (bits - 1)) else v


class Ctx:
    def __init__(self, flash):
        self.r = [0] * 32
        self.io = [0] * 0x100
        self.sram = [0] * 0x800
        self.flash = flash
        self.pc = 0
        self.sp = 0x8FF
        self.cycles = 0
        self.spm = 0
        self.spm_buf = [0] * 256
        self.halted = 0
        self.c = self.z = self.n = self.v = self.h = self.t = self.i = 0

    # --- SREG assembly: bit order C Z N V S H T I (datasheet); S = N ^ V ---
    def sreg(self):
        s = self.n ^ self.v
        v = 0
        # datasheet SREG layout: I7 T6 H5 S4 V3 N2 Z1 C0
        for b in (self.i, self.t, self.h, s, self.v, self.n, self.z, self.c):
            v = (v << 1) | (1 if b else 0)
        return v

    def sync_io(self):
        """SPL/SPH/SREG are mirrors of the single sp/sreg values (plan.md §6.2)."""
        self.io[0x5F] = self.sreg()
        self.io[0x5D] = self.sp & 0xFF
        self.io[0x5E] = (self.sp >> 8) & 0x0F

    def rd(self, a):
        a &= 0xFFFF
        if a < IO_BASE:
            return self.r[a]
        if a < 0x100:
            if a == 0x5F:
                return self.sreg()
            if a == 0x5D:
                return self.sp & 0xFF
            if a == 0x5E:
                return (self.sp >> 8) & 0x0F
            return self.io[a]
        return self.sram[(a - SRAM_BASE) & SRAM_MASK]

    def wr(self, a, v):
        a &= 0xFFFF
        v &= 0xFF
        if a < IO_BASE:
            self.r[a] = v
        elif a < 0x100:
            if a == 0x5D:
                self.sp = (self.sp & 0x0F00) | v
            elif a == 0x5E:
                self.sp = (self.sp & 0x00FF) | ((v & 0x0F) << 8)
            elif a == 0x5F:
                self.set_sreg(v)
            else:
                self.io[a] = v
        else:
            self.sram[(a - SRAM_BASE) & SRAM_MASK] = v

    def peek(self, n=1):
        return self.flash[(self.pc + n) % len(self.flash)]

    def push8(self, v):
        self.sp = (self.sp - 1) & 0xFFF
        self.wr(SRAM_BASE + self.sp, v)

    def pop8(self):
        v = self.rd(SRAM_BASE + self.sp)
        self.sp = (self.sp + 1) & 0xFFF
        return v

    def ptr(self, n):
        return self.r[n] | (self.r[n + 1] << 8)

    def setptr(self, n, v):
        self.r[n] = v & 0xFF
        self.r[n + 1] = (v >> 8) & 0xFF

    def skip(self):
        """Taken skip: PC past the next instruction, total 1 + size(next)
        cycles (engine gbuc_skip_next; the caller returns this verbatim)."""
        _name, _mid, _cy, size = decode(self.peek(1))
        self.pc += 1 + size          # past the skip AND the skipped word
        return 1 + size

    def flags(self, **kw):
        for k, val in kw.items():
            setattr(self, k, val)
        # S is derived on every flag-formula write (upstream set_S)

    def run(self, w, name, mid):
        """Returns the cycles this instruction charges (upstream return values)."""
        Rd = (w >> 4) & 0x1F
        Rr = (((w >> 5) & 0x10) | (w & 0x0F))    # ALU Rr: bit9 + low nibble
        Rdh = 16 + ((w >> 4) & 0x0F)
        K = ((w >> 4) & 0xF0) | (w & 0x0F)
        B = w & 7
        r = self.r
        bit7 = lambda x: (x >> 7) & 1
        bit3 = lambda x: (x >> 3) & 1

        def subflags(a, b, bc, keepz, store=False, d=None):
            """Upstream SUB/CPC/CPI/SBCI shapes; R may go negative."""
            R = a - b - bc
            r3, r7 = bit3(R), bit7(R)
            a3, a7, b3, b7 = bit3(a), bit7(a), bit3(b), bit7(b)
            self.flags(c=(1 if ((1 - a7) & b7) | (b7 & r7) | (r7 & (1 - a7)) else 0),
                       z=(int(self.z) if R & 0xFF == 0 else 0) if keepz else (1 if R & 0xFF == 0 else 0),
                       n=r7,
                       v=(a7 & (1 - b7) & (1 - r7)) | ((1 - a7) & b7 & r7),
                       h=((1 - a3) & b3) | (b3 & r3) | (r3 & (1 - a3)))
            if store:
                r[d] = R & 0xFF
            return R

        if name == "nop":
            return 1
        if name in ("clc", "clz", "cln", "clv", "cls", "clh", "clt", "cli",
                    "sec", "sez", "sen", "sev", "ses", "seh", "set", "sei"):
            bit = ["c", "z", "n", "v", "s", "h", "t", "i"][(w >> 4) & 7]
            on = name[0] == "s"
            if bit == "s":
                # upstream BSET/BCLR write SREG.Value directly, S included
                setattr(self, "s", 1 if on else 0)
            else:
                setattr(self, bit, 1 if on else 0)
                self.s = self.n ^ self.v
            return 1
        if name == "ldi":
            r[Rdh] = K
            return 1
        if name == "mov":
            r[Rd] = r[Rr]
            return 1
        if name == "movw":
            d, s = ((w >> 4) & 0xF) * 2, (w & 0xF) * 2
            r[d], r[d + 1] = r[s], r[s + 1]
            return 1
        if name == "add":
            a, b = r[Rd], r[Rr]
            R = a + b
            R3, R7 = bit3(R), bit7(R)
            self.flags(c=(1 if (a & 0x80 and b & 0x80) or (b & 0x80 and not R7) or (not R7 and a & 0x80) else 0),
                       z=1 if R & 0xFF == 0 else 0, n=R7,
                       v=1 if (a & 0x80 and b & 0x80 and not R7) or (not a & 0x80 and not b & 0x80 and R7) else 0,
                       h=1 if (a & 8 and b & 8) or (b & 8 and not R3) or (not R3 and a & 8) else 0)
            r[Rd] = R & 0xFF
            return 1
        if name == "adc":
            a, b = r[Rd], r[Rr]
            c = self.c
            R = a + b + c
            R3, R7 = bit3(R), bit7(R)
            self.flags(c=1 if (a & 0x80 and b & 0x80) or (b & 0x80 and not R7) or (not R7 and a & 0x80) else 0,
                       z=1 if R & 0xFF == 0 else 0, n=R7,
                       v=1 if (a & 0x80 and b & 0x80 and not R7) or (not a & 0x80 and not b & 0x80 and R7) else 0,
                       h=1 if (a & 8 and b & 8) or (b & 8 and not R3) or (not R3 and a & 8) else 0)
            r[Rd] = R & 0xFF
            return 1
        if name == "sub":
            subflags(r[Rd], r[Rr], 0, False, True, Rd)
            return 1
        if name == "sbc":
            subflags(r[Rd], r[Rr], self.c, True, True, Rd)
            return 1
        if name == "cp":
            subflags(r[Rd], r[Rr], 0, False)
            return 1
        if name == "cpc":
            subflags(r[Rd], r[Rr], self.c, True)
            return 1
        if name == "cpi":
            subflags(r[Rdh], K, 0, False)
            return 1
        if name == "subi":
            subflags(r[Rdh], K, 0, False, True, Rdh)
            return 1
        if name == "sbci":
            subflags(r[Rdh], K, self.c, True, True, Rdh)
            return 1
        if name in ("and", "andi"):
            v = r[Rd if name == "and" else Rdh] & (r[Rr] if name == "and" else K)
            r[Rd if name == "and" else Rdh] = v
            self.flags(z=1 if v == 0 else 0, n=bit7(v), v=0)   # C,H,T untouched
            return 1
        if name in ("or", "ori", "eor"):
            if name == "or":
                v = r[Rd] | r[Rr]
            elif name == "ori":
                v = r[Rdh] | (K & 0xFF)
            else:
                v = r[Rd] ^ r[Rr]
            if name != "eor":
                r[Rd if name == "or" else Rdh] = v
            else:
                r[Rd] = v
            self.flags(z=1 if v == 0 else 0, n=bit7(v), v=0)
            return 1
        if name == "com":
            v = 0xFF - r[Rd]
            r[Rd] = v
            self.flags(c=1, v=0, z=1 if v == 0 else 0, n=bit7(v))
            return 1
        if name == "neg":
            a = r[Rd]
            v = (-a) & 0xFF
            r[Rd] = v
            self.flags(h=1 if (a & 8) or (v & 8) else 0, v=1 if v == 0x80 else 0,
                       z=1 if v == 0 else 0, n=bit7(v), c=0 if v == 0 else 1)
            return 1
        if name == "inc":
            old = r[Rd]
            v = (old + 1) & 0xFF
            r[Rd] = v
            self.flags(v=1 if old == 0x7F else 0, n=bit7(v), z=1 if v == 0 else 0)
            return 1
        if name == "dec":
            old = r[Rd]
            v = (old - 1) & 0xFF
            r[Rd] = v
            self.flags(v=1 if old == 0x80 else 0, n=bit7(v), z=1 if v == 0 else 0)
            return 1
        if name == "asr":
            a = r[Rd]
            v = (a >> 1) | (a & 0x80)
            c = a & 1
            r[Rd] = v
            self.flags(z=1 if v == 0 else 0, n=bit7(v), c=c, v=(bit7(v) ^ c))
            return 1
        if name == "lsr":
            a = r[Rd]
            v = a >> 1
            c = a & 1
            r[Rd] = v
            self.flags(z=1 if v == 0 else 0, n=0, c=c, v=c)   # V = N^C, N=0
            return 1
        if name == "ror":
            a = r[Rd]
            c0 = self.c
            v = ((c0 << 7) | (a >> 1)) & 0xFF
            c = a & 1
            r[Rd] = v
            self.flags(z=1 if v == 0 else 0, n=bit7(v), c=c, v=(bit7(v) ^ c))
            return 1
        if name == "swap":
            a = r[Rd]
            r[Rd] = ((a & 0xF0) >> 4) | ((a & 0x0F) << 4)
            return 1
        if name in ("mul", "muls", "mulsu"):
            if name == "mul":
                a, b = r[Rd], r[Rr]
            else:
                a = r[16 + ((w >> 4) & 0xF)]
                b = r[16 + (w & 0xF)]
                if name == "mulsu":
                    a = sgn(a, 8)
            R = a * sgn(b, 8) if name == "muls" else a * b
            if name == "mul":
                R = a * b
            r[0] = R & 0xFF
            r[1] = (R >> 8) & 0xFF
            self.flags(c=(R >> 15) & 1, z=1 if R == 0 else 0)
            return 2
        if name in ("adiw", "sbiw"):
            d = (w >> 4) & 3
            lo = 24 + d * 2
            Rd16 = r[lo + 1] << 8 | r[lo]
            k = (w & 0x0F) + ((w >> 2) & 0x30)
            R = Rd16 + k if name == "adiw" else Rd16 - k
            rdh7 = (Rd16 >> 15) & 1
            r15 = (R >> 15) & 1
            r[lo] = R & 0xFF
            r[lo + 1] = (R >> 8) & 0xFF
            if name == "adiw":
                self.flags(n=r15, v=(1 - rdh7) & r15, z=1 if R & 0xFFFF == 0 else 0,
                           c=(1 - r15) & rdh7)
            else:
                self.flags(n=r15, v=rdh7 & (1 - r15), z=1 if R & 0xFFFF == 0 else 0,
                           c=r15 & (1 - rdh7))
            return 2
        if name == "bst":
            self.t = (r[Rd] >> B) & 1
            self.s = self.n ^ self.v
            return 1
        if name == "bld":
            r[Rd] = (r[Rd] | (self.t << B)) if self.t else (r[Rd] & ~(1 << B))
            return 1
        if name in ("bset",):
            bit = ["c", "z", "n", "v", "s", "h", "t", "i"][(w >> 4) & 7]
            if bit == "s":
                self.s = 1
            else:
                setattr(self, bit, 1)
                self.s = self.n ^ self.v
            return 1
        if name == "bclr":
            bit = ["c", "z", "n", "v", "s", "h", "t", "i"][(w >> 4) & 7]
            if bit == "s":
                self.s = 0
            else:
                setattr(self, bit, 0)
                self.s = self.n ^ self.v
            return 1
        if name == "sbi":
            self.wr(IO_BASE + ((w >> 3) & 0x1F),
                    self.rd(IO_BASE + ((w >> 3) & 0x1F)) | (1 << B))
            return 1
        if name == "cbi":
            self.wr(IO_BASE + ((w >> 3) & 0x1F),
                    self.rd(IO_BASE + ((w >> 3) & 0x1F)) & ~(1 << B) & 0xFF)
            return 1
        if name == "sbis":
            if self.io[IO_BASE + ((w >> 3) & 0x1F)] & (1 << B):
                return self.skip()
            return 1
        if name == "sbic":
            if not self.io[IO_BASE + ((w >> 3) & 0x1F)] & (1 << B):
                return self.skip()
            return 1
        if name == "sbrs":
            if r[Rd] & (1 << B):
                return self.skip()
            return 1
        if name == "sbrc":
            if not r[Rd] & (1 << B):
                return self.skip()
            return 1
        if name == "cpse":
            if r[Rd] == r[Rr]:
                return self.skip()
            return 1
        if name == "in":
            A = (w & 0x0F) + ((w & 0x600) >> 5)
            r[Rd] = self.io[IO_BASE + A]
            return 1
        if name == "out":
            A = (w & 0x0F) + ((w & 0x600) >> 5)
            self.wr(IO_BASE + A, r[Rd])   # wr() mirrors SPL/SPH/SREG
            return 1
        if name in ("lds", "lds16"):
            r[Rd] = self.rd(self.peek(1))
            return 2
        if name in ("sts", "sts16"):
            self.wr(self.peek(1), r[Rd])
            return 2
        if name == "push":
            self.push8(r[Rd])
            return 2
        if name == "pop":
            r[Rd] = self.pop8()
            return 2
        if name in ("ld", "ldd", "ldz", "ldzb", "ldzx", "ldy", "ldyb", "ldyx",
                    "ldx", "ldxp", "ldxm"):
            return self.pointer(w, True, Rd)
        if name in ("st", "std", "stz", "stzb", "stzx", "sty", "styb", "styx",
                    "stx", "stxp", "stxm", "stq"):
            return self.pointer(w, False, Rd)
        if mid == "GBUC_OP_RJMP":
            self.pc = (self.pc + 1 + sgn(w & 0xFF, 8)) % len(self.flash)
            return 2
        if mid == "GBUC_OP_RCALL":
            nxt = (self.pc + 1) & 0xFFFF
            self.push8(nxt & 0xFF)
            self.push8(nxt >> 8)
            self.pc = (self.pc + 1 + sgn(w & 0xFF, 8)) % len(self.flash)
            return 3
        if mid == "GBUC_OP_JMP":
            self.pc = self.peek(1) % len(self.flash)
            return 3
        if mid == "GBUC_OP_CALL":
            nxt = (self.pc + 2) & 0xFFFF
            self.push8(nxt & 0xFF)
            self.push8(nxt >> 8)
            self.pc = self.peek(1) % len(self.flash)
            return 4
        if mid == "GBUC_OP_IJMP":
            self.pc = self.ptr(30) % len(self.flash)
            return 2
        if mid == "GBUC_OP_ICALL":
            nxt = (self.pc + 1) & 0xFFFF
            self.push8(nxt & 0xFF)
            self.push8(nxt >> 8)
            self.pc = self.ptr(30) % len(self.flash)
            return 3
        if mid in ("GBUC_OP_RET", "GBUC_OP_RETI"):
            # PC = stack(SP+1) | stack(SP+2)<<8, SP += 2: with the
            # decrement-first push the LOW byte sits at SP+1 (real 328P
            # layout; popping at SP/SP+1 reads the return byte-swapped, which
            # the blocks.hex corpus run caught in the engine as well)
            lo = self.rd(SRAM_BASE + ((self.sp + 1) & 0xFFF))
            hi = self.rd(SRAM_BASE + ((self.sp + 2) & 0xFFF))
            self.sp = (self.sp + 2) & 0xFFF
            self.pc = (lo | (hi << 8)) % len(self.flash)
            if mid == "GBUC_OP_RETI":
                self.i = 1
            return 4
        if mid in ("GBUC_OP_BRBS", "GBUC_OP_BRBC"):
            bit = ["c", "z", "n", "v", "s", "h", "t", "i"][w & 7]
            val = self.n ^ self.v if bit == "s" else getattr(self, bit)
            taken = bool(val) if mid == "GBUC_OP_BRBS" else not val
            if taken:
                self.pc = (self.pc + 1 + sgn((w >> 3) & 0x7F, 7)) % len(self.flash)
                return 2
            return 1
        if mid == "GBUC_OP_LPM":
            z = self.ptr(30)
            word = self.flash[(z >> 1) % len(self.flash)]
            byte = (word >> 8) if (z & 1) else (word & 0xFF)
            nib = w & 0xF                  # 8 = plain, 4 = Rd,Z, 5 = Rd,Z+
            self.r[0 if nib == 8 else Rd] = byte & 0xFF
            if nib == 5:
                self.setptr(30, (z + 1) & 0xFFFF)
            return 3
        if name == "spm":
            off = (self.ptr(30) & 0x7F) & ~1
            self.spm_buf[off] = self.r[0]
            self.spm_buf[off + 1] = self.r[1]
            self.spm += 1
            return 2
        if name in ("sleep", "wdr"):
            return 1
        if name in (".word", "ILLEGAL"):
            self.halted = 1
            return 1
        self.halted = 1                 # unimplemented id: halt loudly
        return 1

    def pointer(self, w, load, reg):
        """LD/ST pointer semantics per upstream LD_X/LD_Y/LD_Z/ST/ST_Y/ST_Z:
        X: nibble C/D/E = plain / post-inc / pre-dec; Y,Z: (w & 0x1007)
        0x1001 post-inc, 0x1002 pre-dec, else plain or q displacement.
        Discriminator is bit 12 (0x1000): 0x9x00 = update forms, 0x8x00 = q.
        Every form is 2 cycles on the 328P (datasheet; upstream's 1/2/3 mix
        is self-flagged "todo: timings need to be fixed" - recorded divergence)."""
        if w & 0x1000:
            nib = w & 0xF
            if nib == 0xC:
                p, upd = 26, 0
            elif nib == 0xD:
                p, upd = 26, 1
            elif nib == 0xE:
                p, upd = 26, 2
            elif nib == 0x1:
                p, upd = 30, 1
            elif nib == 0x2:
                p, upd = 30, 2
            elif nib == 0x9:
                p, upd = 28, 1
            elif nib == 0xA:
                p, upd = 28, 2
            else:
                self.halted = 1
                return 1
            a = self.ptr(p)
            if upd == 2:
                a = (a - 1) & 0xFFFF
                self.setptr(p, a)
            if load:
                self.r[reg] = self.rd(a)
            else:
                self.wr(a, self.r[reg])
            if upd == 1:
                self.setptr(p, (a + 1) & 0xFFFF)
        else:
            p = 28 if (w & 8) else 30
            a = (self.ptr(p) + q_of(w)) & 0xFFFF
            if load:
                self.r[reg] = self.rd(a)
            else:
                self.wr(a, self.r[reg])
        return 2

    def state(self):
        self.sync_io()
        regs = " ".join("%02X" % x for x in self.r)
        sram = "".join("%02X" % x for x in self.sram[:16])
        spb = "".join("%02X" % x for x in self.spm_buf[:16])
        return ("regs=%s sreg=%02X pc=%04X sp=%03X cyc=%d io20=%02X io44=%02X "
                "io5f=%02X sram100=%s spm=%d spb=%s halted=%d" % (
                    regs, self.sreg(), self.pc & 0xFFFF, self.sp, self.cycles,
                    self.io[0x20], self.io[0x44], self.io[0x5F], sram,
                    self.spm, spb, self.halted))


def main():
    words = [int(x, 16) for x in open(sys.argv[1]).read().split()]
    max_steps = int(sys.argv[2]) if len(sys.argv) > 2 else 400
    m = Ctx(words)
    for step in range(max_steps):
        if m.halted:
            print("STEP %d HALTED" % step)
            return
        w = words[m.pc % len(words)]
        name, mid, _cy, size = decode(w)
        if name in (".word", "ILLEGAL"):
            print("STEP %d w=%04X ILLEGAL" % (step, w))
            return
        before = m.pc
        cyc = m.run(w, name, mid)
        if m.pc == before:
            m.pc = (m.pc + size) % len(words)   # fetch-advance convention
        m.cycles += cyc
        print("STEP %d w=%04X %-7s %s" % (step, w, name, m.state()))
        if m.pc >= len(words):
            print("STEP %d END pc=%04X (past program)" % (step, m.pc))
            return


if __name__ == "__main__":
    main()
