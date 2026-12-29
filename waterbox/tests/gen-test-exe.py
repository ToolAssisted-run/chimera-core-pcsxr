#!/usr/bin/env python3
"""Generate free, deterministic PlayStation test artifacts with zero external tools:

1. Standalone PS-X EXE (default / --exe <out.exe>):
   A MIPS R3000A program that on every VBlank increments a frame counter at
   0x80020000, polls Controller Port 1 via SIO0 (recording pressed buttons at
   0x80020004 and a rotating fingerprint at 0x80020008), modulates an SPU ADPCM
   voice, and draws an animated square plus an input indicator bar via GP0.

2. PlayStation Mode 2 / 2352-byte CD-ROM image (--disc <out.cue>):
   Creates <out>.bin + <out>.cue with a valid ISO9660 filesystem (PVD at LBA 16,
   root directory at LBA 18, SYSTEM.CNF;1, SLUS_000.01;1 holding the PS-X EXE)
   plus a second CD-DA audio track (TRACK 02 AUDIO) to exercise cue parsing,
   CheckCdrom, LoadCdrom, CD drive activity, and multi-file project mounting.

3. Synthetic 512 KiB PlayStation BIOS (--bios <out.bin>):
   Boots at 0xBFC00000, writes a marker ("REAL") at 0x80020100, copies the
   PS-X EXE body into 0x80010000, installs a slow-boot marker ("SLOW" at
   0x80020104) at 0x80030000, sets RA = 0x80010000, and jumps to 0x80030000
   so PCSX-Reloaded's psxExecuteBios() and fast_boot setting are exercised.
"""
import argparse
import struct
import sys
from pathlib import Path

# MIPS R3000A registers
ZERO = 0
AT = 1
V0, V1 = 2, 3
A0, A1, A2, A3 = 4, 5, 6, 7
T0, T1, T2, T3, T4, T5, T6, T7 = 8, 9, 10, 11, 12, 13, 14, 15
S0, S1, S2, S3, S4, S5, S6, S7 = 16, 17, 18, 19, 20, 21, 22, 23
RA = 31


class MipsAsm:
    def __init__(self, base_addr=0x80010000):
        self.base = base_addr
        self.words = []
        self.labels = {}
        self.fixups = []

    def emit(self, word):
        self.words.append(word & 0xFFFFFFFF)

    def label(self, name):
        self.labels[name] = len(self.words)

    def nop(self):
        self.emit(0)

    def lui(self, rt, imm):
        self.emit((0x0F << 26) | (rt << 16) | (imm & 0xFFFF))

    def ori(self, rt, rs, imm):
        self.emit((0x0D << 26) | (rs << 21) | (rt << 16) | (imm & 0xFFFF))

    def addiu(self, rt, rs, imm):
        self.emit((0x09 << 26) | (rs << 21) | (rt << 16) | (imm & 0xFFFF))

    def andi(self, rt, rs, imm):
        self.emit((0x0C << 26) | (rs << 21) | (rt << 16) | (imm & 0xFFFF))

    def xori(self, rt, rs, imm):
        self.emit((0x0E << 26) | (rs << 21) | (rt << 16) | (imm & 0xFFFF))

    def addu(self, rd, rs, rt):
        self.emit((rs << 21) | (rt << 16) | (rd << 11) | 0x21)

    def or_(self, rd, rs, rt):
        self.emit((rs << 21) | (rt << 16) | (rd << 11) | 0x25)

    def xor(self, rd, rs, rt):
        self.emit((rs << 21) | (rt << 16) | (rd << 11) | 0x26)

    def sll(self, rd, rt, sa):
        self.emit((rt << 16) | (rd << 11) | ((sa & 31) << 6) | 0x00)

    def srl(self, rd, rt, sa):
        self.emit((rt << 16) | (rd << 11) | ((sa & 31) << 6) | 0x02)

    def lw(self, rt, off, rs):
        self.emit((0x23 << 26) | (rs << 21) | (rt << 16) | (off & 0xFFFF))
        self.nop()  # R3000A load delay slot

    def lhu(self, rt, off, rs):
        self.emit((0x25 << 26) | (rs << 21) | (rt << 16) | (off & 0xFFFF))
        self.nop()  # R3000A load delay slot

    def lbu(self, rt, off, rs):
        self.emit((0x24 << 26) | (rs << 21) | (rt << 16) | (off & 0xFFFF))
        self.nop()  # R3000A load delay slot

    def sw(self, rt, off, rs):
        self.emit((0x2B << 26) | (rs << 21) | (rt << 16) | (off & 0xFFFF))

    def sh(self, rt, off, rs):
        self.emit((0x29 << 26) | (rs << 21) | (rt << 16) | (off & 0xFFFF))

    def sb(self, rt, off, rs):
        self.emit((0x28 << 26) | (rs << 21) | (rt << 16) | (off & 0xFFFF))

    def beq(self, rs, rt, target):
        idx = len(self.words)
        self.emit((0x04 << 26) | (rs << 21) | (rt << 16))
        self.fixups.append((idx, "branch", target))
        self.nop()

    def bne(self, rs, rt, target):
        idx = len(self.words)
        self.emit((0x05 << 26) | (rs << 21) | (rt << 16))
        self.fixups.append((idx, "branch", target))
        self.nop()

    def j(self, target):
        idx = len(self.words)
        self.emit(0x02 << 26)
        self.fixups.append((idx, "jump", target))
        self.nop()

    def jr(self, rs):
        self.emit((rs << 21) | 0x08)
        self.nop()

    def li32(self, rt, val):
        hi = (val >> 16) & 0xFFFF
        lo = val & 0xFFFF
        if hi == 0:
            self.ori(rt, ZERO, lo)
        elif lo == 0:
            self.lui(rt, hi)
        else:
            self.lui(rt, hi)
            self.ori(rt, rt, lo)

    def gp1(self, val):
        self.li32(T0, val)
        self.sw(T0, 0x1814, S0)

    def gp0(self, val):
        self.li32(T0, val)
        self.sw(T0, 0x1810, S0)

    def spu_w16(self, off, val):
        self.ori(T0, ZERO, val & 0xFFFF)
        self.sh(T0, off, S0)

    def finish(self):
        for idx, kind, target in self.fixups:
            if target not in self.labels:
                raise KeyError(f"undefined label {target}")
            t = self.labels[target]
            if kind == "branch":
                rel = t - (idx + 1)
                self.words[idx] |= rel & 0xFFFF
            elif kind == "jump":
                addr = self.base + t * 4
                self.words[idx] |= (addr >> 2) & 0x03FFFFFF
        return b"".join(struct.pack("<I", w) for w in self.words)


def build_code() -> bytes:
    a = MipsAsm(0x80010000)

    # S0 = 0x1F800000 (hardware I/O base), S1 = 0x80020000 (state RAM)
    a.lui(S0, 0x1F80)
    a.lui(S1, 0x8002)
    a.ori(S2, ZERO, 0)  # frame counter
    a.ori(S3, ZERO, 0)  # button accumulator

    # Mask hardware IRQs so we poll I_STAT directly without BIOS IRQ hooks.
    a.sw(ZERO, 0x1074, S0)  # I_MASK = 0
    a.sw(ZERO, 0x1070, S0)  # I_STAT = 0

    # Initialize GPU: 320x240, 15-bit, display enabled.
    a.gp1(0x00000000)  # reset GPU
    a.gp1(0x03000000)  # enable display
    a.gp1(0x05000000)  # display start (0, 0)
    a.gp1(0x06C60260)  # horizontal display range
    a.gp1(0x07040010)  # vertical display range
    a.gp1(0x08000001)  # display mode: 320x240 15-bit NTSC
    a.gp0(0xE1000000)  # texpage
    a.gp0(0xE3000000)  # draw area top-left (0, 0)
    a.gp0(0xE403BD3F)  # draw area bottom-right (319, 239)
    a.gp0(0xE5000000)  # draw offset (0, 0)

    # Initialize SPU and upload a looping 16-byte ADPCM square-wave block at 0x1000.
    a.spu_w16(0x1DAA, 0xC000)  # SPUCNT: enable + unmute
    a.spu_w16(0x1D80, 0x3FFF)  # MVOLL
    a.spu_w16(0x1D82, 0x3FFF)  # MVOLR
    a.spu_w16(0x1DA6, 0x0200)  # SPU transfer address = 0x1000 (0x0200 * 8)
    a.spu_w16(0x1DA8, 0x0702)  # shift=2, filter=0, flags=loop_start|repeat|end
    for i in range(7):
        a.spu_w16(0x1DA8, 0x7777 if (i % 2 == 0) else 0x9999)
    a.spu_w16(0x1DAA, 0xC010)  # trigger manual RAM write transfer
    a.spu_w16(0x1DAA, 0xC000)  # return to normal mode

    # Voice 0: audible tone modulated every frame.
    a.spu_w16(0x1C00, 0x1800)  # Voice 0 Vol L
    a.spu_w16(0x1C02, 0x1800)  # Voice 0 Vol R
    a.spu_w16(0x1C04, 0x0400)  # Voice 0 Pitch
    a.spu_w16(0x1C06, 0x0200)  # Voice 0 Start Addr = 0x1000
    a.spu_w16(0x1C08, 0x000F)  # Voice 0 ADSR low
    a.spu_w16(0x1C0A, 0x0000)  # Voice 0 ADSR high
    a.spu_w16(0x1C0E, 0x0200)  # Voice 0 Repeat Addr = 0x1000
    a.spu_w16(0x1D88, 0x0001)  # KON low: key on Voice 0
    a.spu_w16(0x1D8A, 0x0000)  # KON high

    # Clear state RAM
    a.sw(ZERO, 0, S1)
    a.sw(ZERO, 4, S1)
    a.sw(ZERO, 8, S1)
    a.sw(ZERO, 0x20, S1)
    a.sw(ZERO, 0x24, S1)
    a.sw(ZERO, 0x28, S1)

    # ---- Main per-frame loop ----
    a.label("wait_vblank")
    a.lhu(T0, 0x1070, S0)
    a.andi(T0, T0, 0x0001)
    a.beq(T0, ZERO, "wait_vblank")

    # Clear VBlank IRQ flag
    a.sw(ZERO, 0x1070, S0)

    # Increment frame counter
    a.addiu(S2, S2, 1)
    a.sw(S2, 0, S1)

    # Poll Controller Port 1 via SIO0 (sets InputWasRead = 1)
    a.ori(T0, ZERO, 0x0040)
    a.sh(T0, 0x104A, S0)       # SIO_CTRL = reset
    a.ori(T0, ZERO, 0x000D)
    a.sh(T0, 0x1048, S0)       # SIO_MODE
    a.ori(T0, ZERO, 0x0088)
    a.sh(T0, 0x104E, S0)       # SIO_BAUD
    a.ori(T0, ZERO, 0x0002)
    a.sh(T0, 0x104A, S0)       # SIO_CTRL = select Port 1

    a.ori(T0, ZERO, 0x01)
    a.sb(T0, 0x1040, S0)       # byte 0: select pad
    a.lbu(T0, 0x1040, S0)

    a.ori(T0, ZERO, 0x42)
    a.sb(T0, 0x1040, S0)       # byte 1: poll command
    a.lbu(T0, 0x1040, S0)

    a.sb(ZERO, 0x1040, S0)     # byte 2: 0x5A header
    a.lbu(T0, 0x1040, S0)

    a.sb(ZERO, 0x1040, S0)     # byte 3: buttons low (active-low)
    a.lbu(T1, 0x1040, S0)

    a.sb(ZERO, 0x1040, S0)     # byte 4: buttons high (active-low)
    a.lbu(T2, 0x1040, S0)

    a.sh(ZERO, 0x104A, S0)     # deselect / reset SIO state

    # Active-high 16-bit button mask -> T3
    a.sll(T2, T2, 8)
    a.or_(T3, T1, T2)
    a.xori(T3, T3, 0xFFFF)
    a.sw(T3, 4, S1)

    # Update persistent fingerprint S3 = rotl(S3, 1) ^ T3 + S2 (never loses older presses)
    a.sll(T0, S3, 1)
    a.srl(T1, S3, 31)
    a.or_(T0, T0, T1)
    a.xor(T0, T0, T3)
    a.addu(S3, T0, S2)
    a.sw(S3, 8, S1)

    # Probe Memory Card Slot 1 over SIO0 (0x81 -> 0x52 -> sector 0) and store:
    #   0x80020020: (b0<<24) | (flag<<16) | (id1<<8) | id2  (0x00085A5D when present)
    #   0x80020024: sector 0 bytes 0..3 (little-endian)
    #   0x80020028: sector 0 bytes 4..7 (little-endian)
    a.ori(T0, ZERO, 0x0040)
    a.sh(T0, 0x104A, S0)       # SIO_CTRL = reset
    a.ori(T0, ZERO, 0x000D)
    a.sh(T0, 0x1048, S0)
    a.ori(T0, ZERO, 0x0088)
    a.sh(T0, 0x104E, S0)
    a.ori(T0, ZERO, 0x0002)
    a.sh(T0, 0x104A, S0)       # select Port 1

    a.ori(T0, ZERO, 0x81)
    a.sb(T0, 0x1040, S0)       # start memory card transaction
    a.lbu(T4, 0x1040, S0)      # b0 (0x00 present, 0xFF absent)

    a.ori(T0, ZERO, 0x52)
    a.sb(T0, 0x1040, S0)       # read sector command
    a.lbu(T5, 0x1040, S0)      # flag (0x08 freshly inserted)

    a.sb(ZERO, 0x1040, S0)
    a.lbu(T6, 0x1040, S0)      # id1 (0x5A)

    a.sb(ZERO, 0x1040, S0)
    a.lbu(T7, 0x1040, S0)      # id2 (0x5D)

    # Pack header word into S4
    a.sll(T0, T4, 24)
    a.sll(T1, T5, 16)
    a.or_(T0, T0, T1)
    a.sll(T1, T6, 8)
    a.or_(T0, T0, T1)
    a.or_(T0, T0, T7)
    a.sw(T0, 0x20, S1)

    # Check if card answered 0x5A 0x5D
    a.ori(T1, ZERO, 0x5A)
    a.bne(T6, T1, "mcd_absent")
    a.ori(T1, ZERO, 0x5D)
    a.bne(T7, T1, "mcd_absent")

    # Send sector 0 address (adrH=0, adrL=0) and trigger read response
    a.sb(ZERO, 0x1040, S0)     # adrH = 0
    a.lbu(T0, 0x1040, S0)
    a.sb(ZERO, 0x1040, S0)     # adrL = 0
    a.lbu(T0, 0x1040, S0)
    a.sb(ZERO, 0x1040, S0)     # start sector reply -> buf[0..133]
    a.lbu(T0, 0x1040, S0)      # buf[0] = 0x5C
    for _ in range(3):         # skip buf[1]=0x5D, buf[2]=adrH, buf[3]=adrL
        a.sb(ZERO, 0x1040, S0)
        a.lbu(T0, 0x1040, S0)
    # Read buf[4..11] = Mcd1Data[0..7] directly into 0x80020024..0x8002002B
    for off in range(8):
        a.sb(ZERO, 0x1040, S0)
        a.lbu(T0, 0x1040, S0)
        a.sb(T0, 0x24 + off, S1)
    a.j("mcd_done")

    a.label("mcd_absent")
    a.sw(ZERO, 0x24, S1)
    a.sw(ZERO, 0x28, S1)

    a.label("mcd_done")
    a.sh(ZERO, 0x104A, S0)     # deselect SIO

    # Modulate SPU Voice 0 pitch from frame counter + pressed buttons
    a.andi(T0, S2, 0x001F)
    a.sll(T0, T0, 4)
    a.andi(T1, T3, 0x00FF)
    a.sll(T1, T1, 2)
    a.addu(T0, T0, T1)
    a.addiu(T0, T0, 0x0300)
    a.sh(T0, 0x1C04, S0)

    # Clear background (320x240) to deep navy blue using GP0 0x02 Fill VRAM
    a.gp0(0x02382010)          # BB=0x38, GG=0x20, RR=0x10
    a.gp0(0x00000000)          # (0, 0)
    a.gp0(0x00F00140)          # (320, 240)

    # Moving colored 48x48 square
    a.sll(T4, S2, 1)
    a.addu(T4, T4, S2)         # frame * 3
    a.andi(T4, T4, 0x00FF)
    a.addiu(T4, T4, 16)        # X

    a.sll(T5, S2, 1)           # frame * 2
    a.andi(T5, T5, 0x007F)
    a.addiu(T5, T5, 20)        # Y
    a.sll(T5, T5, 16)
    a.or_(T4, T4, T5)          # (Y << 16) | X

    # Color = 0x60000000 | R | (G << 8) | (B << 16)
    a.sll(T0, S2, 2)
    a.addu(T0, T0, S2)
    a.andi(T0, T0, 0x007F)
    a.addiu(T0, T0, 0x0060)    # R
    a.andi(T1, T3, 0x003F)
    a.sll(T1, T1, 10)          # G boosted by buttons
    a.ori(T1, T1, 0x4000)
    a.or_(T0, T0, T1)
    a.andi(T2, S2, 0x003F)
    a.sll(T2, T2, 18)
    a.lui(T5, 0x6040)          # opcode 0x60 + base B=0x40
    a.or_(T0, T0, T2)
    a.or_(T0, T0, T5)

    a.sw(T0, 0x1810, S0)       # GP0 color + opcode 0x60
    a.sw(T4, 0x1810, S0)       # GP0 (Y << 16) | X
    a.gp0(0x00300030)          # GP0 size 48x48

    # Input indicator bar at (40, 196), size 240x24
    a.li32(T0, 0x60484038)
    a.beq(T3, ZERO, "draw_bar")
    a.li32(T0, 0x6020F040)     # bright green (B=0x20, G=0xF0, R=0x40)
    a.label("draw_bar")
    a.sw(T0, 0x1810, S0)
    a.gp0((196 << 16) | 40)
    a.gp0((24 << 16) | 240)

    a.j("wait_vblank")

    code = a.finish()
    t_size = ((len(code) + 0x7FF) // 0x800) * 0x800
    return code.ljust(t_size, b"\x00")


def build_exe() -> bytes:
    code_padded = build_code()
    header = bytearray(0x800)
    header[0:8] = b"PS-X EXE"
    struct.pack_into("<I", header, 0x10, 0x80010000)      # pc0
    struct.pack_into("<I", header, 0x14, 0x00000000)      # gp0
    struct.pack_into("<I", header, 0x18, 0x80010000)      # t_addr
    struct.pack_into("<I", header, 0x1C, len(code_padded))  # t_size
    struct.pack_into("<I", header, 0x30, 0x801FFF00)      # s_addr (SP)
    header[0x4C:0x7F] = b"Sony Computer Entertainment Inc. for North America area"[:0x33]
    return bytes(header) + code_padded


def _bcd(v: int) -> int:
    return ((v // 10) << 4) | (v % 10)


def _mode2_sector(lba: int, user_data: bytes) -> bytes:
    assert len(user_data) <= 2048
    sec = bytearray(2352)
    sec[0:12] = b"\x00" + b"\xff" * 10 + b"\x00"
    total_frames = lba + 150  # 00:02:00 pregap
    sec[12] = _bcd(total_frames // (60 * 75))
    sec[13] = _bcd((total_frames // 75) % 60)
    sec[14] = _bcd(total_frames % 75)
    sec[15] = 0x02  # Mode 2
    sec[16:24] = b"\x00\x00\x08\x00\x00\x00\x08\x00"  # Mode 2 Form 1 subheader
    sec[24:24 + len(user_data)] = user_data
    return bytes(sec)


def _iso_dir_record(name: bytes, lba: int, size: int, is_dir: bool) -> bytes:
    rec_len = 33 + len(name)
    if rec_len % 2:
        rec_len += 1
    r = bytearray(rec_len)
    r[0] = rec_len
    struct.pack_into("<I", r, 2, lba)
    struct.pack_into(">I", r, 6, lba)
    struct.pack_into("<I", r, 10, size)
    struct.pack_into(">I", r, 14, size)
    r[25] = 0x02 if is_dir else 0x00
    struct.pack_into("<H", r, 28, 1)
    struct.pack_into(">H", r, 30, 1)
    r[32] = len(name)
    r[33:33 + len(name)] = name
    return bytes(r)


def build_disc(cue_path: Path, serial: str = "SLUS_000.01"):
    exe = build_exe()
    sys_cnf = f"BOOT = cdrom:\\{serial};1\r\nTCB = 4\r\nEVENT = 10\r\nSTACK = 801FFFF0\r\n".encode("ascii")

    root_lba = 18
    cnf_lba = 20
    exe_lba = 22
    exe_sectors = (len(exe) + 2047) // 2048
    data_sectors = 45  # >= 45 sectors before audio track
    audio_sectors = 75  # 1 second Track 02 AUDIO

    root_dir = (
        _iso_dir_record(b"\x00", root_lba, 2048, True)
        + _iso_dir_record(b"\x01", root_lba, 2048, True)
        + _iso_dir_record(b"SYSTEM.CNF;1", cnf_lba, len(sys_cnf), False)
        + _iso_dir_record(f"{serial};1".encode("ascii"), exe_lba, len(exe), False)
    )
    root_dir = root_dir.ljust(2048, b"\x00")

    # Primary Volume Descriptor (LBA 16)
    pvd = bytearray(2048)
    pvd[0] = 0x01
    pvd[1:6] = b"CD001"
    pvd[6] = 0x01
    pvd[8:40] = b"PLAYSTATION".ljust(32, b" ")
    pvd[40:72] = serial.replace(".", "_").encode("ascii").ljust(32, b" ")
    struct.pack_into("<I", pvd, 80, data_sectors)
    struct.pack_into(">I", pvd, 84, data_sectors)
    struct.pack_into("<H", pvd, 120, 1)
    struct.pack_into(">H", pvd, 122, 1)
    struct.pack_into("<H", pvd, 124, 1)
    struct.pack_into(">H", pvd, 126, 1)
    struct.pack_into("<H", pvd, 128, 2048)
    struct.pack_into(">H", pvd, 130, 2048)
    root_entry = _iso_dir_record(b"\x00", root_lba, 2048, True)
    pvd[156:156 + len(root_entry)] = root_entry

    # Volume Descriptor Set Terminator (LBA 17)
    vdst = bytearray(2048)
    vdst[0] = 0xFF
    vdst[1:6] = b"CD001"
    vdst[6] = 0x01

    sector_map = {
        16: bytes(pvd),
        17: bytes(vdst),
        root_lba: root_dir,
        cnf_lba: sys_cnf.ljust(2048, b"\x00"),
    }
    for i in range(exe_sectors):
        chunk = exe[i * 2048:(i + 1) * 2048].ljust(2048, b"\x00")
        sector_map[exe_lba + i] = chunk

    bin_path = cue_path.with_suffix(".bin")
    bin_path.parent.mkdir(parents=True, exist_ok=True)
    with bin_path.open("wb") as bf:
        for lba in range(data_sectors):
            bf.write(_mode2_sector(lba, sector_map.get(lba, b"\x00" * 2048)))
        # Track 02 AUDIO: deterministic low-amplitude PCM pattern
        bf.write(b"\x00" * (audio_sectors * 2352))

    # Track 02 starts at LBA data_sectors -> 00:00:45 in file time
    m = data_sectors // (60 * 75)
    s = (data_sectors // 75) % 60
    f = data_sectors % 75
    cue_text = (
        f'FILE "{bin_path.name}" BINARY\n'
        f"  TRACK 01 MODE2/2352\n"
        f"    INDEX 01 00:00:00\n"
        f"  TRACK 02 AUDIO\n"
        f"    INDEX 01 {m:02d}:{s:02d}:{f:02d}\n"
    )
    cue_path.write_text(cue_text, encoding="ascii")


def build_bios() -> bytes:
    """Build a deterministic 512 KiB synthetic PlayStation BIOS (0xBFC00000)."""
    code = build_code()
    bios = bytearray(524288)
    code_offset = 0x1000
    bios[code_offset:code_offset + len(code)] = code

    # Trampoline installed at 0x80030000 (runs when fast_boot == false):
    # 1. Writes 0x534C4F57 ("SLOW") to 0x80020104.
    # 2. Exercises real PS1 BIOS CD-ROM startup queries via hardware I/O
    #    (0x1F801800..0x1F801803):
    #      - CdlID (0x1A): saves 8-byte response to 0x80020110..0x80020117
    #        and second-response IRQ type (2=Complete, 5=DiskError) at 0x80020118.
    #      - CdlTest (0x19, 0x22): saves region string bytes to 0x80020120..0x80020129.
    # 3. Jumps to 0x80010000.
    tramp = MipsAsm(0x80030000)
    tramp.lui(S0, 0x1F80)
    tramp.lui(T0, 0x8002)
    tramp.li32(T1, 0x534C4F57)
    tramp.sw(T1, 0x0104, T0)

    # Clear pending CD-ROM IRQ / param FIFO and enable CD-ROM IRQs
    tramp.ori(T1, ZERO, 1)
    tramp.sb(T1, 0x1800, S0)       # index = 1
    tramp.ori(T1, ZERO, 0x1F)
    tramp.sb(T1, 0x1802, S0)       # Reg2 = 0x1F
    tramp.ori(T1, ZERO, 0x47)
    tramp.sb(T1, 0x1803, S0)       # ack IRQ + clear param FIFO

    # Issue CdlID (0x1A)
    tramp.sb(ZERO, 0x1800, S0)     # index = 0
    tramp.ori(T1, ZERO, 0x1A)
    tramp.sb(T1, 0x1801, S0)       # cmd = CdlID
    tramp.ori(T1, ZERO, 1)
    tramp.sb(T1, 0x1800, S0)       # index = 1

    # Wait for INT3 (Acknowledge), consume 1st response byte, ack IRQ
    tramp.label("wait_id_ack")
    tramp.lbu(T2, 0x1803, S0)
    tramp.andi(T2, T2, 0x07)
    tramp.beq(T2, ZERO, "wait_id_ack")
    tramp.lbu(T3, 0x1801, S0)
    tramp.ori(T1, ZERO, 0x07)
    tramp.sb(T1, 0x1803, S0)

    # Wait for 2nd response (INT2 Complete or INT5 DiskError), read 8 bytes
    tramp.label("wait_id_done")
    tramp.lbu(T2, 0x1803, S0)
    tramp.andi(T2, T2, 0x07)
    tramp.beq(T2, ZERO, "wait_id_done")
    tramp.sb(T2, 0x0118, T0)
    for i in range(8):
        tramp.lbu(T3, 0x1801, S0)
        tramp.sb(T3, 0x0110 + i, T0)
    tramp.ori(T1, ZERO, 0x07)
    tramp.sb(T1, 0x1803, S0)

    # Issue CdlTest (0x19) subcommand 0x22 (region string)
    tramp.sb(ZERO, 0x1800, S0)     # index = 0
    tramp.ori(T1, ZERO, 0x22)
    tramp.sb(T1, 0x1802, S0)       # param[0] = 0x22
    tramp.ori(T1, ZERO, 0x19)
    tramp.sb(T1, 0x1801, S0)       # cmd = CdlTest
    tramp.ori(T1, ZERO, 1)
    tramp.sb(T1, 0x1800, S0)       # index = 1
    tramp.label("wait_test22")
    tramp.lbu(T2, 0x1803, S0)
    tramp.andi(T2, T2, 0x07)
    tramp.beq(T2, ZERO, "wait_test22")
    for i in range(10):
        tramp.lbu(T3, 0x1801, S0)
        tramp.sb(T3, 0x0120 + i, T0)
    tramp.ori(T1, ZERO, 0x07)
    tramp.sb(T1, 0x1803, S0)
    tramp.sb(ZERO, 0x1800, S0)

    tramp.li32(T2, 0x80010000)
    tramp.jr(T2)
    tramp_bytes = tramp.finish()
    tramp_offset = 0x0800
    assert len(tramp_bytes) <= 0x800, f"trampoline too large: {len(tramp_bytes)}"
    bios[tramp_offset:tramp_offset + len(tramp_bytes)] = tramp_bytes

    # Bootstrap at 0xBFC00000:
    # 1. Write 0x5245414C ("REAL") to 0x80020100 and clear 0x80020104.
    # 2. Copy payload from 0xBFC01000.. to 0x80010000..
    # 3. Copy trampoline from 0xBFC00800.. to 0x80030000..
    # 4. Set RA = 0x80010000 (fast_boot entry) and jump to 0x80030000 so
    #    PCSX-Reloaded's psxExecuteBios() completes cleanly.
    b = MipsAsm(0xBFC00000)
    b.lui(T0, 0x8002)
    b.li32(T1, 0x5245414C)
    b.sw(T1, 0x0100, T0)
    b.sw(ZERO, 0x0104, T0)

    # Copy test payload (len(code) bytes) from 0xBFC01000 -> 0x80010000
    b.li32(T0, 0xBFC00000 + code_offset)
    b.li32(T1, 0x80010000)
    b.li32(T2, len(code))
    b.label("copy_code")
    b.lw(T3, 0, T0)
    b.sw(T3, 0, T1)
    b.addiu(T0, T0, 4)
    b.addiu(T1, T1, 4)
    b.addiu(T2, T2, -4)
    b.bne(T2, ZERO, "copy_code")

    # Copy slow-boot trampoline (len(tramp_bytes) bytes) from 0xBFC00800 -> 0x80030000
    b.li32(T0, 0xBFC00000 + tramp_offset)
    b.li32(T1, 0x80030000)
    b.li32(T2, len(tramp_bytes))
    b.label("copy_tramp")
    b.lw(T3, 0, T0)
    b.sw(T3, 0, T1)
    b.addiu(T0, T0, 4)
    b.addiu(T1, T1, 4)
    b.addiu(T2, T2, -4)
    b.bne(T2, ZERO, "copy_tramp")

    b.li32(RA, 0x80010000)
    b.li32(T0, 0x80030000)
    b.jr(T0)

    boot = b.finish()
    assert len(boot) <= tramp_offset
    bios[0:len(boot)] = boot
    return bytes(bios)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--disc", metavar="OUT.cue", help="write a Mode 2/2352 .bin + .cue test disc")
    p.add_argument("--serial", default="SLUS_000.01", help="disc serial in SYSTEM.CNF (with --disc)")
    p.add_argument("--bios", metavar="OUT.bin", help="write a 512 KiB synthetic test BIOS")
    p.add_argument("exe", nargs="?", help="write a standalone PS-X EXE")
    args = p.parse_args()

    if not args.disc and not args.bios and not args.exe:
        p.error("specify an output .exe path, --disc <out.cue>, or --bios <out.bin>")
    if args.exe:
        out = Path(args.exe)
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_bytes(build_exe())
    if args.disc:
        build_disc(Path(args.disc), serial=args.serial)
    if args.bios:
        out = Path(args.bios)
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_bytes(build_bios())


if __name__ == "__main__":
    main()
