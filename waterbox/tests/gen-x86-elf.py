#!/usr/bin/env python3
"""Generates a 100% original minimal 32-bit x86 static Linux ELF binary for
BoxedWine's test scripts (zero libc, raw int 0x80 Linux syscalls).

What the ELF exercises inside BoxedWine:
  1. 32-bit x86 CPU interpreter + softmmu
  2. Deterministic virtual clock via gettimeofday (syscall 78)
  3. Deterministic /dev/urandom via open/read/close (syscalls 5, 3, 6)
  4. Writable in-memory overlay FS: reads /tmp/seed.bin if present, and writes
     a 32-byte record [tv_sec, tv_usec, urandom[0..7], seed[0..7], iter] to
     /tmp/out.bin (exported via overlay.zip)
  5. Framebuffer output: opens /dev/fb0 and writes 64 pixels per loop iteration
     whose color depends on (iter ^ tv_sec ^ seed[0]), then sleeps 16 ms via
     nanosleep (syscall 162) and repeats.
"""
import struct
import sys

VADDR = 0x08048000
DATA_OFF = 0x0400  # read/write data segment at VADDR + 0x0400 (single RWX PT_LOAD)
DATA_VA = VADDR + DATA_OFF

# Layout inside DATA_VA:
# +0x00: "/dev/urandom\0"
# +0x10: "/tmp/seed.bin\0"
# +0x20: "/tmp/out.bin\0"
# +0x30: "/dev/fb0\0"
# +0x40: struct timeval (8 bytes)
# +0x48: urandom buf (8 bytes)
# +0x50: seed buf (8 bytes)
# +0x58: iter counter (4 bytes)
# +0x60: struct timespec {0, 16000000} (8 bytes)
# +0x80: pixel buffer (256 bytes = 64 BGRA pixels)


def build_elf() -> bytes:
    code = bytearray()
    entry_va = VADDR + 0x80

    def emit(b: bytes):
        code.extend(b)

    def mov_r32_imm32(reg: int, val: int):
        emit(bytes([0xB8 + reg]) + struct.pack("<I", val & 0xFFFFFFFF))

    def mov_m32_r32(addr: int, reg: int):
        # 89 /r with mod=00 rm=101 (disp32)
        emit(bytes([0x89, (reg << 3) | 5]) + struct.pack("<I", addr & 0xFFFFFFFF))

    def mov_r32_m32(reg: int, addr: int):
        emit(bytes([0x8B, (reg << 3) | 5]) + struct.pack("<I", addr & 0xFFFFFFFF))

    def int80():
        emit(b"\xCD\x80")

    # 1. gettimeofday(DATA_VA+0x40, NULL) -> eax=78, ebx=tv, ecx=0
    mov_r32_imm32(0, 78)
    mov_r32_imm32(3, DATA_VA + 0x40)
    mov_r32_imm32(1, 0)
    int80()

    # 2. fd = open("/dev/urandom", O_RDONLY=0, 0) -> eax=5
    mov_r32_imm32(0, 5)
    mov_r32_imm32(3, DATA_VA + 0x00)
    mov_r32_imm32(1, 0)
    mov_r32_imm32(2, 0)
    int80()
    # read(fd, DATA_VA+0x48, 8)
    emit(b"\x89\xC3")  # mov ebx, eax
    mov_r32_imm32(0, 3)
    mov_r32_imm32(1, DATA_VA + 0x48)
    mov_r32_imm32(2, 8)
    int80()
    # close(fd)
    mov_r32_imm32(0, 6)
    int80()

    # 3. Optional seed read: open("/tmp/seed.bin", O_RDONLY=0, 0)
    mov_r32_imm32(0, 5)
    mov_r32_imm32(3, DATA_VA + 0x10)
    mov_r32_imm32(1, 0)
    mov_r32_imm32(2, 0)
    int80()
    # test eax, eax; js skip_seed
    emit(b"\x85\xC0\x78\x1A")  # js +26
    emit(b"\x89\xC3")  # mov ebx, eax (2)
    mov_r32_imm32(0, 3)  # (5)
    mov_r32_imm32(1, DATA_VA + 0x50)  # (5)
    mov_r32_imm32(2, 8)  # (5)
    int80()  # (2)
    mov_r32_imm32(0, 6)  # (5)
    int80()  # (2) -> total 26 bytes!

    # 4. Open /dev/fb0 -> esi = fd (O_RDWR=2)
    mov_r32_imm32(0, 5)
    mov_r32_imm32(3, DATA_VA + 0x30)
    mov_r32_imm32(1, 2)
    mov_r32_imm32(2, 0)
    int80()
    emit(b"\x89\xC6")  # mov esi, eax

    # 5. Main frame loop: edi = iter counter
    mov_r32_imm32(7, 0)  # xor/mov edi, 0
    loop_off = len(code)

    # inc edi; store [DATA_VA+0x58] = edi
    emit(b"\x47")
    mov_m32_r32(DATA_VA + 0x58, 7)

    # Write 28-byte record to /tmp/out.bin (O_WRONLY|O_CREAT|O_TRUNC = 0x241, mode 0644)
    mov_r32_imm32(0, 5)
    mov_r32_imm32(3, DATA_VA + 0x20)
    mov_r32_imm32(1, 0x241)
    mov_r32_imm32(2, 0o644)
    int80()
    emit(b"\x89\xC3")  # mov ebx, eax
    mov_r32_imm32(0, 4)
    mov_r32_imm32(1, DATA_VA + 0x40)
    mov_r32_imm32(2, 28)
    int80()
    mov_r32_imm32(0, 6)
    int80()

    # Fill 64 BGRA pixels at DATA_VA+0x80 with 0xFF000000 | ((edi*17 + tv_sec + seed[0]) & 0xFFFFFF)
    mov_r32_m32(0, DATA_VA + 0x40)  # eax = tv_sec
    emit(b"\x03\x05" + struct.pack("<I", DATA_VA + 0x50))  # add eax, [seed]
    emit(b"\x01\xF8")  # add eax, edi
    emit(b"\xC1\xE0\x04")  # shl eax, 4
    emit(b"\x0D" + struct.pack("<I", 0xFF204060))  # or eax, 0xFF204060
    # rep stosd using push edi / pop edi
    emit(b"\x57")  # push edi
    mov_r32_imm32(7, DATA_VA + 0x80)
    mov_r32_imm32(1, 64)
    emit(b"\xF3\xAB")  # rep stosd
    emit(b"\x5F")  # pop edi

    # lseek(esi, 0, SEEK_SET=0) -> eax=19
    mov_r32_imm32(0, 19)
    emit(b"\x89\xF3")  # mov ebx, esi
    mov_r32_imm32(1, 0)
    mov_r32_imm32(2, 0)
    int80()
    # write(esi, DATA_VA+0x80, 256)
    mov_r32_imm32(0, 4)
    emit(b"\x89\xF3")
    mov_r32_imm32(1, DATA_VA + 0x80)
    mov_r32_imm32(2, 256)
    int80()

    # nanosleep(DATA_VA+0x60, NULL) -> eax=162
    mov_r32_imm32(0, 162)
    mov_r32_imm32(3, DATA_VA + 0x60)
    mov_r32_imm32(1, 0)
    int80()

    # jmp loop_off
    rel = loop_off - (len(code) + 5)
    emit(b"\xE9" + struct.pack("<i", rel))

    # Assemble image (2 KiB total)
    img = bytearray(0x800)
    # ELF32 header (52 bytes)
    ehdr = struct.pack(
        "<16sHHIIIIIHHHHHH",
        b"\x7fELF\x01\x01\x01" + b"\x00" * 9,
        2,          # ET_EXEC
        3,          # EM_386
        1,          # EV_CURRENT
        entry_va,   # e_entry
        52,         # e_phoff
        0,          # e_shoff
        0,          # e_flags
        52,         # e_ehsize
        32,         # e_phentsize
        1,          # e_phnum
        0, 0, 0,
    )
    # Single RWX PT_LOAD program header (32 bytes)
    phdr = struct.pack(
        "<IIIIIIII",
        1,          # PT_LOAD
        0,          # p_offset
        VADDR,      # p_vaddr
        VADDR,      # p_paddr
        len(img),   # p_filesz
        len(img),   # p_memsz
        7,          # PF_R | PF_W | PF_X
        0x1000,     # p_align
    )
    img[0:52] = ehdr
    img[52:84] = phdr
    assert 0x80 + len(code) <= DATA_OFF
    img[0x80:0x80 + len(code)] = code

    def put_str(off: int, s: bytes):
        img[DATA_OFF + off:DATA_OFF + off + len(s)] = s

    put_str(0x00, b"/dev/urandom\x00")
    put_str(0x10, b"/tmp/seed.bin\x00")
    put_str(0x20, b"/tmp/out.bin\x00")
    put_str(0x30, b"/dev/fb0\x00")
    struct.pack_into("<II", img, DATA_OFF + 0x60, 0, 16_000_000)  # 16 ms
    return bytes(img)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: gen-x86-elf.py <out.elf>")
    with open(sys.argv[1], "wb") as f:
        f.write(build_elf())
