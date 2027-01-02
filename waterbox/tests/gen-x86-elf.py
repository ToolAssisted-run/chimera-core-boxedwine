#!/usr/bin/env python3
"""Generates 100% original minimal 32-bit x86 static Linux ELF binaries for
BoxedWine's test scripts (zero libc, raw int 0x80 Linux syscalls).

Modes:
  gen-x86-elf.py <out.elf>
    Standalone ELF exercising x86 interpreter, gettimeofday, /dev/urandom,
    /tmp/seed.bin -> /tmp/out.bin overlay persistence, /dev/fb0, and nanosleep.

  gen-x86-elf.py --wine-probe <out.elf>
    Synthetic /bin/wine probe ELF placed inside a test rootfs .zip. Records
    launch state into /tmp/probe.txt (cwd, argv[1], WINEDLLOVERRIDES env var,
    dosdevices/c: symlink resolution, layered rootfs override DLL, companion
    msvbvm60.dll in system32, argv[1] header read relative to cwd, and patched
    user.reg), writes save_check.txt in cwd, and draws to /dev/fb0.
"""
import struct
import sys

VADDR = 0x08048000


def pack_elf32(code: bytes, data: bytes, data_off: int, total_size: int) -> bytes:
    entry_va = VADDR + 0x80
    assert 0x80 + len(code) <= data_off, f"code too large: {len(code)} > {data_off - 0x80}"
    assert data_off + len(data) <= total_size, f"data too large: {len(data)}"
    img = bytearray(total_size)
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
    phdr = struct.pack(
        "<IIIIIIII",
        1,          # PT_LOAD
        0,          # p_offset
        VADDR,      # p_vaddr
        VADDR,      # p_paddr
        total_size, # p_filesz
        total_size, # p_memsz
        7,          # PF_R | PF_W | PF_X
        0x1000,     # p_align
    )
    img[0:52] = ehdr
    img[52:84] = phdr
    img[0x80:0x80 + len(code)] = code
    img[data_off:data_off + len(data)] = data
    return bytes(img)


class Asm32:
    """Tiny relocatable x86-32 emitter for raw int 0x80 test ELFs."""

    def __init__(self, base_va: int):
        self.base_va = base_va
        self.buf = bytearray()
        self.labels = {}
        self.fixups = []  # (offset_of_disp32, target_label)

    def emit(self, b: bytes):
        self.buf.extend(b)

    def label(self, name: str):
        self.labels[name] = len(self.buf)

    def _rel32(self, target: str):
        self.fixups.append((len(self.buf), target))
        self.emit(b"\x00\x00\x00\x00")

    def jmp(self, target: str):
        self.emit(b"\xE9")
        self._rel32(target)

    def call(self, target: str):
        self.emit(b"\xE8")
        self._rel32(target)

    def jcc(self, cc_byte: int, target: str):
        # 0F <cc_byte> rel32: 0x84=je, 0x85=jne, 0x88=js, 0x89=jns, 0x8C=jl, 0x8E=jle
        self.emit(bytes([0x0F, cc_byte]))
        self._rel32(target)

    def mov_r32_imm32(self, reg: int, val: int):
        self.emit(bytes([0xB8 + reg]) + struct.pack("<I", val & 0xFFFFFFFF))

    def mov_m32_r32(self, addr: int, reg: int):
        self.emit(bytes([0x89, (reg << 3) | 5]) + struct.pack("<I", addr & 0xFFFFFFFF))

    def mov_r32_m32(self, reg: int, addr: int):
        self.emit(bytes([0x8B, (reg << 3) | 5]) + struct.pack("<I", addr & 0xFFFFFFFF))

    def int80(self):
        self.emit(b"\xCD\x80")

    def finalize(self) -> bytes:
        for off, target in self.fixups:
            rel = self.labels[target] - (off + 4)
            struct.pack_into("<i", self.buf, off, rel)
        return bytes(self.buf)


def build_elf() -> bytes:
    data_off = 0x0400
    data_va = VADDR + data_off
    a = Asm32(VADDR + 0x80)

    # 1. gettimeofday(data_va+0x40, NULL) -> eax=78
    a.mov_r32_imm32(0, 78)
    a.mov_r32_imm32(3, data_va + 0x40)
    a.mov_r32_imm32(1, 0)
    a.int80()

    # 2. open("/dev/urandom", O_RDONLY=0, 0) -> read 8 bytes -> close
    a.mov_r32_imm32(0, 5)
    a.mov_r32_imm32(3, data_va + 0x00)
    a.mov_r32_imm32(1, 0)
    a.mov_r32_imm32(2, 0)
    a.int80()
    a.emit(b"\x89\xC3")  # mov ebx, eax
    a.mov_r32_imm32(0, 3)
    a.mov_r32_imm32(1, data_va + 0x48)
    a.mov_r32_imm32(2, 8)
    a.int80()
    a.mov_r32_imm32(0, 6)
    a.int80()

    # 2b. getrandom(data_va+0x5C, 8, 0) -> eax=355
    a.mov_r32_imm32(0, 355)
    a.mov_r32_imm32(3, data_va + 0x5C)
    a.mov_r32_imm32(1, 8)
    a.mov_r32_imm32(2, 0)
    a.int80()

    # 3. Optional seed read: /tmp/seed.bin -> data_va+0x50
    a.mov_r32_imm32(0, 5)
    a.mov_r32_imm32(3, data_va + 0x10)
    a.mov_r32_imm32(1, 0)
    a.mov_r32_imm32(2, 0)
    a.int80()
    a.emit(b"\x85\xC0")  # test eax, eax
    a.jcc(0x88, "skip_seed")  # js skip_seed
    a.emit(b"\x89\xC3")
    a.mov_r32_imm32(0, 3)
    a.mov_r32_imm32(1, data_va + 0x50)
    a.mov_r32_imm32(2, 8)
    a.int80()
    a.mov_r32_imm32(0, 6)
    a.int80()
    a.label("skip_seed")

    # 4. Open /dev/fb0 -> esi = fd (O_RDWR=2)
    a.mov_r32_imm32(0, 5)
    a.mov_r32_imm32(3, data_va + 0x30)
    a.mov_r32_imm32(1, 2)
    a.mov_r32_imm32(2, 0)
    a.int80()
    a.emit(b"\x89\xC6")  # mov esi, eax

    # 5. Main frame loop: edi = iter counter
    a.mov_r32_imm32(7, 0)
    a.label("loop")
    a.emit(b"\x47")  # inc edi
    a.mov_m32_r32(data_va + 0x58, 7)

    # Write 40-byte record to /tmp/out.bin, then touch with utime(NULL) and
    # stat64("/tmp/out.bin") so data_va+0x64 captures virtual st_mtime.
    a.mov_r32_imm32(0, 5)
    a.mov_r32_imm32(3, data_va + 0x20)
    a.mov_r32_imm32(1, 0x241)
    a.mov_r32_imm32(2, 0o644)
    a.int80()
    a.emit(b"\x89\xC3")
    a.mov_r32_imm32(0, 4)
    a.mov_r32_imm32(1, data_va + 0x40)
    a.mov_r32_imm32(2, 40)
    a.int80()
    a.mov_r32_imm32(0, 6)
    a.int80()

    # utime("/tmp/out.bin", NULL) -> eax=30, ebx=path, ecx=0
    a.mov_r32_imm32(0, 30)
    a.mov_r32_imm32(3, data_va + 0x20)
    a.mov_r32_imm32(1, 0)
    a.int80()

    # stat64("/tmp/out.bin", data_va+0x180) -> eax=195; st_mtime is at +72 (0x48)
    a.mov_r32_imm32(0, 195)
    a.mov_r32_imm32(3, data_va + 0x20)
    a.mov_r32_imm32(1, data_va + 0x180)
    a.int80()
    a.mov_r32_m32(0, data_va + 0x180 + 72)
    a.mov_m32_r32(data_va + 0x64, 0)

    # Re-write record with captured st_mtime
    a.mov_r32_imm32(0, 5)
    a.mov_r32_imm32(3, data_va + 0x20)
    a.mov_r32_imm32(1, 0x241)
    a.mov_r32_imm32(2, 0o644)
    a.int80()
    a.emit(b"\x89\xC3")
    a.mov_r32_imm32(0, 4)
    a.mov_r32_imm32(1, data_va + 0x40)
    a.mov_r32_imm32(2, 40)
    a.int80()
    a.mov_r32_imm32(0, 6)
    a.int80()

    # Fill 64 BGRA pixels at data_va+0x80
    a.mov_r32_m32(0, data_va + 0x40)
    a.emit(b"\x03\x05" + struct.pack("<I", data_va + 0x50))  # add eax, [seed]
    a.emit(b"\x01\xF8")  # add eax, edi
    a.emit(b"\xC1\xE0\x04")  # shl eax, 4
    a.emit(b"\x0D" + struct.pack("<I", 0xFF204060))
    a.emit(b"\x57")  # push edi
    a.mov_r32_imm32(7, data_va + 0x80)
    a.mov_r32_imm32(1, 64)
    a.emit(b"\xF3\xAB")  # rep stosd
    a.emit(b"\x5F")  # pop edi

    # lseek(esi, 0, 0) + write(esi, data_va+0x80, 256)
    a.mov_r32_imm32(0, 19)
    a.emit(b"\x89\xF3")
    a.mov_r32_imm32(1, 0)
    a.mov_r32_imm32(2, 0)
    a.int80()
    a.mov_r32_imm32(0, 4)
    a.emit(b"\x89\xF3")
    a.mov_r32_imm32(1, data_va + 0x80)
    a.mov_r32_imm32(2, 256)
    a.int80()

    # nanosleep(16 ms)
    a.mov_r32_imm32(0, 162)
    a.mov_r32_imm32(3, data_va + 0x70)
    a.mov_r32_imm32(1, 0)
    a.int80()
    a.jmp("loop")

    data = bytearray(0x400)
    for off, s in [
        (0x00, b"/dev/urandom\x00"),
        (0x10, b"/tmp/seed.bin\x00"),
        (0x20, b"/tmp/out.bin\x00"),
        (0x30, b"/dev/fb0\x00"),
    ]:
        data[off:off + len(s)] = s
    struct.pack_into("<II", data, 0x70, 0, 16_000_000)
    return pack_elf32(a.finalize(), bytes(data), data_off, 0x800)


def build_wine_probe() -> bytes:
    """Synthetic /bin/wine probe ELF: records cwd, argv[1], WINEDLLOVERRIDES,
    symlinked C: lookup, layered rootfs override, companion DLL in system32,
    relative target exe read, and patched user.reg to /tmp/probe.txt, writes
    save_check.txt in cwd, and draws pixels to /dev/fb0."""
    data_off = 0x0600
    data_va = VADDR + data_off
    data = bytearray(0x1000)
    str_cursor = 0

    def add_str(b: bytes) -> int:
        nonlocal str_cursor
        va = data_va + str_cursor
        data[str_cursor:str_cursor + len(b)] = b
        str_cursor += len(b)
        return va

    s_probe_out = add_str(b"/tmp/probe.txt\x00")
    s_fb0 = add_str(b"/dev/fb0\x00")
    s_save_name = add_str(b"save_check.txt\x00")
    s_save_body = add_str(b"SAVED_IN_APP")
    s_nl = add_str(b"\n\x00")
    s_missing = add_str(b"MISSING\n\x00")
    s_env_prefix = add_str(b"WINEDLLOVERRIDES=")
    s_dbg_prefix = add_str(b"WINEDEBUG=")
    s_lbl_cwd = add_str(b"cwd=\x00")
    s_lbl_arg1 = add_str(b"arg1=\x00")
    s_lbl_env = add_str(b"env=\x00")
    s_lbl_dbg = add_str(b"winedebug=\x00")
    s_lbl_cbase = add_str(b"c_base=\x00")
    s_lbl_ovr = add_str(b"override=\x00")
    s_lbl_comp = add_str(b"comp=\x00")
    s_lbl_exe = add_str(b"exe_hdr=\x00")
    s_lbl_reg_b = add_str(b"---user.reg---\n\x00")
    s_lbl_reg_e = add_str(b"\n---end---\n\x00")
    s_path_cbase = add_str(b"/home/username/.wine/dosdevices/c:/windows/system32/base.txt\x00")
    s_path_ovr = add_str(b"/home/username/.wine/drive_c/windows/system32/override.dll\x00")
    s_path_comp = add_str(b"/home/username/.wine/drive_c/windows/system32/msvbvm60.dll\x00")
    s_path_reg = add_str(b"/home/username/.wine/user.reg\x00")
    assert str_cursor <= 0x400

    v_saved_esp = data_va + 0x400
    v_out_fd = data_va + 0x404
    v_tmp_fd = data_va + 0x408
    v_arg1_ptr = data_va + 0x40C
    v_ts = data_va + 0x410
    struct.pack_into("<II", data, 0x410, 0, 16_000_000)
    v_cwd_buf = data_va + 0x500      # 256 bytes
    v_read_buf = data_va + 0x600     # 1024 bytes
    v_pix_buf = data_va + 0xA00      # 256 bytes

    a = Asm32(VADDR + 0x80)

    # Save initial Linux stack pointer (argc, argv..., NULL, envp...)
    a.mov_m32_r32(v_saved_esp, 4)  # mov [v_saved_esp], esp

    # Open /tmp/probe.txt for writing
    a.mov_r32_imm32(0, 5)
    a.mov_r32_imm32(3, s_probe_out)
    a.mov_r32_imm32(1, 0x241)
    a.mov_r32_imm32(2, 0o644)
    a.int80()
    a.mov_m32_r32(v_out_fd, 0)

    # 1. cwd=<getcwd()>
    a.mov_r32_imm32(6, s_lbl_cwd)
    a.call("write_cstr")
    a.mov_r32_imm32(0, 183)  # sys_getcwd
    a.mov_r32_imm32(3, v_cwd_buf)
    a.mov_r32_imm32(1, 255)
    a.int80()
    a.mov_r32_imm32(6, v_cwd_buf)
    a.call("write_cstr")
    a.mov_r32_imm32(6, s_nl)
    a.call("write_cstr")

    # 2. arg1=<argv[1]> (and save pointer in v_arg1_ptr)
    a.mov_r32_imm32(6, s_lbl_arg1)
    a.call("write_cstr")
    a.mov_r32_m32(0, v_saved_esp)  # eax = initial esp
    a.emit(b"\x83\x38\x02")        # cmp dword [eax], 2
    a.jcc(0x8C, "no_arg1")         # jl no_arg1
    a.emit(b"\x8B\x70\x08")        # mov esi, [eax+8] (argv[1])
    a.mov_m32_r32(v_arg1_ptr, 6)
    a.call("write_cstr")
    a.mov_r32_imm32(6, s_nl)
    a.call("write_cstr")
    a.jmp("after_arg1")
    a.label("no_arg1")
    a.mov_r32_imm32(6, s_missing)
    a.call("write_cstr")
    a.label("after_arg1")

    # 3. env=<WINEDLLOVERRIDES=...>
    a.mov_r32_imm32(6, s_lbl_env)
    a.call("write_cstr")
    a.mov_r32_m32(0, v_saved_esp)        # eax = initial esp
    a.emit(b"\x8B\x08")                  # mov ecx, [eax] (argc)
    a.emit(b"\x8D\x5C\x88\x08")          # lea ebx, [eax + ecx*4 + 8] (envp)
    a.label("env_loop")
    a.emit(b"\x8B\x33")                  # mov esi, [ebx]
    a.emit(b"\x85\xF6")                  # test esi, esi
    a.jcc(0x84, "env_missing")           # je env_missing
    a.emit(b"\x56")                      # push esi
    a.mov_r32_imm32(7, s_env_prefix)     # mov edi, "WINEDLLOVERRIDES="
    a.mov_r32_imm32(1, 17)               # mov ecx, 17
    a.emit(b"\xFC\xF3\xA6")              # cld; repe cmpsb
    a.emit(b"\x5E")                      # pop esi (preserves ZF)
    a.jcc(0x84, "env_found")             # je env_found
    a.emit(b"\x83\xC3\x04")              # add ebx, 4
    a.jmp("env_loop")
    a.label("env_found")
    a.call("write_cstr")
    a.mov_r32_imm32(6, s_nl)
    a.call("write_cstr")
    a.jmp("after_env")
    a.label("env_missing")
    a.mov_r32_imm32(6, s_missing)
    a.call("write_cstr")
    a.label("after_env")

    # 3b. winedebug=<WINEDEBUG=...>
    a.mov_r32_imm32(6, s_lbl_dbg)
    a.call("write_cstr")
    a.mov_r32_m32(0, v_saved_esp)        # eax = initial esp
    a.emit(b"\x8B\x08")                  # mov ecx, [eax] (argc)
    a.emit(b"\x8D\x5C\x88\x08")          # lea ebx, [eax + ecx*4 + 8] (envp)
    a.label("dbg_loop")
    a.emit(b"\x8B\x33")                  # mov esi, [ebx]
    a.emit(b"\x85\xF6")                  # test esi, esi
    a.jcc(0x84, "dbg_missing")           # je dbg_missing
    a.emit(b"\x56")                      # push esi
    a.mov_r32_imm32(7, s_dbg_prefix)     # mov edi, "WINEDEBUG="
    a.mov_r32_imm32(1, 10)               # mov ecx, 10
    a.emit(b"\xFC\xF3\xA6")              # cld; repe cmpsb
    a.emit(b"\x5E")                      # pop esi
    a.jcc(0x84, "dbg_found")             # je dbg_found
    a.emit(b"\x83\xC3\x04")              # add ebx, 4
    a.jmp("dbg_loop")
    a.label("dbg_found")
    a.call("write_cstr")
    a.mov_r32_imm32(6, s_nl)
    a.call("write_cstr")
    a.jmp("after_dbg")
    a.label("dbg_missing")
    a.mov_r32_imm32(6, s_missing)
    a.call("write_cstr")
    a.label("after_dbg")

    # 4..7. File checks: dosdevices/c: symlink, layered override, companion DLL, relative argv[1]
    a.mov_r32_imm32(6, s_lbl_cbase)
    a.mov_r32_imm32(7, s_path_cbase)
    a.call("dump_file")

    a.mov_r32_imm32(6, s_lbl_ovr)
    a.mov_r32_imm32(7, s_path_ovr)
    a.call("dump_file")

    a.mov_r32_imm32(6, s_lbl_comp)
    a.mov_r32_imm32(7, s_path_comp)
    a.call("dump_file")

    a.mov_r32_m32(7, v_arg1_ptr)
    a.emit(b"\x85\xFF")            # test edi, edi
    a.jcc(0x84, "skip_exe_hdr")
    a.mov_r32_imm32(6, s_lbl_exe)
    a.call("dump_file")
    a.label("skip_exe_hdr")

    # 8. Dump /home/username/.wine/user.reg bounded by markers
    a.mov_r32_imm32(6, s_lbl_reg_b)
    a.mov_r32_imm32(7, s_path_reg)
    a.call("dump_file")
    a.mov_r32_imm32(6, s_lbl_reg_e)
    a.call("write_cstr")

    # Close /tmp/probe.txt
    a.mov_r32_imm32(0, 6)
    a.mov_r32_m32(3, v_out_fd)
    a.int80()

    # 9. Write save_check.txt in cwd (tests writable overlay inside mounted game dir)
    a.mov_r32_imm32(0, 5)
    a.mov_r32_imm32(3, s_save_name)
    a.mov_r32_imm32(1, 0x241)
    a.mov_r32_imm32(2, 0o644)
    a.int80()
    a.emit(b"\x85\xC0")
    a.jcc(0x88, "skip_save")
    a.emit(b"\x89\xC3")  # mov ebx, eax
    a.mov_r32_imm32(0, 4)
    a.mov_r32_imm32(1, s_save_body)
    a.mov_r32_imm32(2, 12)
    a.int80()
    a.mov_r32_imm32(0, 6)
    a.int80()
    a.label("skip_save")

    # 10. Open /dev/fb0 and run deterministic draw+sleep loop
    a.mov_r32_imm32(0, 5)
    a.mov_r32_imm32(3, s_fb0)
    a.mov_r32_imm32(1, 2)
    a.mov_r32_imm32(2, 0)
    a.int80()
    a.emit(b"\x89\xC6")  # mov esi, eax (fb0 fd)
    a.mov_r32_imm32(7, 0)
    a.label("fb_loop")
    a.emit(b"\x47")      # inc edi
    a.emit(b"\x89\xF8")  # mov eax, edi
    a.emit(b"\xC1\xE0\x05")
    a.emit(b"\x0D" + struct.pack("<I", 0xFF105090))
    a.emit(b"\x57")
    a.mov_r32_imm32(7, v_pix_buf)
    a.mov_r32_imm32(1, 64)
    a.emit(b"\xFC\xF3\xAB")  # cld; rep stosd
    a.emit(b"\x5F")
    a.mov_r32_imm32(0, 19)
    a.emit(b"\x89\xF3")
    a.mov_r32_imm32(1, 0)
    a.mov_r32_imm32(2, 0)
    a.int80()
    a.mov_r32_imm32(0, 4)
    a.emit(b"\x89\xF3")
    a.mov_r32_imm32(1, v_pix_buf)
    a.mov_r32_imm32(2, 256)
    a.int80()
    a.mov_r32_imm32(0, 162)
    a.mov_r32_imm32(3, v_ts)
    a.mov_r32_imm32(1, 0)
    a.int80()
    a.jmp("fb_loop")

    # ---- Helper subroutines ----
    # write_buf(ecx=ptr, edx=len)
    a.label("write_buf")
    a.mov_r32_imm32(0, 4)
    a.mov_r32_m32(3, v_out_fd)
    a.int80()
    a.emit(b"\xC3")

    # write_cstr(esi=cstr)
    a.label("write_cstr")
    a.emit(b"\x57")        # push edi
    a.emit(b"\x89\xF7")    # mov edi, esi
    a.emit(b"\x31\xC0")    # xor eax, eax
    a.mov_r32_imm32(1, 0xFFFFFFFF)
    a.emit(b"\xFC\xF2\xAE")  # cld; repne scasb
    a.emit(b"\x29\xF7")    # sub edi, esi
    a.emit(b"\x4F")        # dec edi
    a.emit(b"\x89\xFA")    # mov edx, edi
    a.emit(b"\x89\xF1")    # mov ecx, esi
    a.emit(b"\x5F")        # pop edi
    a.jmp("write_buf")

    # dump_file(esi=label_cstr, edi=path_cstr)
    a.label("dump_file")
    a.emit(b"\x57")        # push edi (path)
    a.call("write_cstr")   # writes label
    a.emit(b"\x5B")        # pop ebx (path)
    a.mov_r32_imm32(0, 5)  # open(path, O_RDONLY=0, 0)
    a.mov_r32_imm32(1, 0)
    a.mov_r32_imm32(2, 0)
    a.int80()
    a.emit(b"\x85\xC0")
    a.jcc(0x88, "df_missing")
    a.mov_m32_r32(v_tmp_fd, 0)
    a.emit(b"\x89\xC3")    # mov ebx, eax
    a.mov_r32_imm32(0, 3)  # read(fd, v_read_buf, 1020)
    a.mov_r32_imm32(1, v_read_buf)
    a.mov_r32_imm32(2, 1020)
    a.int80()
    a.emit(b"\x50")        # push eax (bytes read)
    a.mov_r32_imm32(0, 6)  # close
    a.mov_r32_m32(3, v_tmp_fd)
    a.int80()
    a.emit(b"\x5A")        # pop edx (bytes read)
    a.emit(b"\x85\xD2")
    a.jcc(0x8E, "df_nl")
    a.mov_r32_imm32(1, v_read_buf)
    a.call("write_buf")
    a.label("df_nl")
    a.mov_r32_imm32(6, s_nl)
    a.jmp("write_cstr")
    a.label("df_missing")
    a.mov_r32_imm32(6, s_missing)
    a.jmp("write_cstr")

    return pack_elf32(a.finalize(), bytes(data), data_off, 0x1600)


def build_gl_probe() -> bytes:
    """Synthetic /bin/wine probe ELF that queries BoxedWine's int 0x99 OpenGL
    dispatch (kGlProcAddressAvailable = 3139) for glClearColor, glGenFramebuffers,
    and a bogus name, and dumps both results and /home/username/.wine/user.reg
    into /tmp/glprobe.txt."""
    K_GL_PROC_AVAILABLE = 3139
    data_off = 0x0400
    data_va = VADDR + data_off
    data = bytearray(0x1000)
    pos = 0

    def add_str(b: bytes) -> int:
        nonlocal pos
        addr = data_va + pos
        data[pos:pos + len(b) + 1] = b + b"\x00"
        pos += len(b) + 1
        return addr

    s_out = add_str(b"/tmp/glprobe.txt")
    s_ureg = add_str(b"/home/username/.wine/user.reg")
    s_clear = add_str(b"glClearColor")
    s_fbo = add_str(b"glGenFramebuffers")
    s_bogus = add_str(b"glNonexistentChimeraFunc")
    s_res = data_va + 0x200
    # Template: "clear=0\nfbo=0\nbogus=0\n"
    tmpl = b"clear=0\nfbo=0\nbogus=0\n"
    data[0x200:0x200 + len(tmpl)] = tmpl
    v_fd = data_va + 0x240
    v_ts = data_va + 0x250
    v_buf = data_va + 0x300
    struct.pack_into("<II", data, 0x250, 0, 16_000_000)

    a = Asm32(VADDR + 0x80)

    def probe_proc(str_va: int, dst_byte_va: int) -> None:
        # push str_va; push 0; xor eax, eax; int 0x99; .long 3139; add esp, 8
        a.emit(b"\x68" + struct.pack("<I", str_va))
        a.emit(b"\x6A\x00")
        a.emit(b"\x31\xC0")
        a.emit(b"\xCD\x99" + struct.pack("<I", K_GL_PROC_AVAILABLE))
        a.emit(b"\x83\xC4\x08")
        a.emit(b"\x83\xC0\x30")  # add eax, '0'
        a.emit(b"\xA2" + struct.pack("<I", dst_byte_va))  # mov [dst], al

    probe_proc(s_clear, s_res + 6)
    probe_proc(s_fbo, s_res + 12)
    probe_proc(s_bogus, s_res + 20)

    # open("/tmp/glprobe.txt", O_WRONLY|O_CREAT|O_TRUNC, 0644)
    a.mov_r32_imm32(0, 5)
    a.mov_r32_imm32(3, s_out)
    a.mov_r32_imm32(1, 0x241)
    a.mov_r32_imm32(2, 0o644)
    a.int80()
    a.mov_m32_r32(v_fd, 0)
    a.emit(b"\x89\xC3")  # mov ebx, eax
    a.mov_r32_imm32(0, 4)
    a.mov_r32_imm32(1, s_res)
    a.mov_r32_imm32(2, len(tmpl))
    a.int80()

    # Append /home/username/.wine/user.reg if present
    a.mov_r32_imm32(0, 5)
    a.mov_r32_imm32(3, s_ureg)
    a.mov_r32_imm32(1, 0)
    a.mov_r32_imm32(2, 0)
    a.int80()
    a.emit(b"\x85\xC0")
    a.jcc(0x88, "done_reg")
    a.emit(b"\x89\xC3")
    a.mov_r32_imm32(0, 3)
    a.mov_r32_imm32(1, v_buf)
    a.mov_r32_imm32(2, 1024)
    a.int80()
    a.emit(b"\x50")
    a.mov_r32_imm32(0, 6)
    a.int80()
    a.emit(b"\x5A")
    a.emit(b"\x85\xD2")
    a.jcc(0x8E, "done_reg")
    a.mov_r32_m32(3, v_fd)
    a.mov_r32_imm32(0, 4)
    a.mov_r32_imm32(1, v_buf)
    a.int80()
    a.label("done_reg")
    a.mov_r32_m32(3, v_fd)
    a.mov_r32_imm32(0, 6)
    a.int80()

    a.label("sleep_loop")
    a.mov_r32_imm32(0, 162)
    a.mov_r32_imm32(3, v_ts)
    a.mov_r32_imm32(1, 0)
    a.int80()
    a.jmp("sleep_loop")
    return pack_elf32(a.finalize(), bytes(data), data_off, 0x1500)


def build_cpu_burn() -> bytes:
    """Tight 32-bit x86 CPU loop with zero syscalls, for verifying the per-frame
    virtual MHz instruction budget."""
    data_off = 0x0400
    a = Asm32(VADDR + 0x80)
    a.mov_r32_imm32(0, 0)
    a.label("spin")
    a.emit(b"\x40")  # inc eax
    a.emit(b"\x40")  # inc eax
    a.emit(b"\x40")  # inc eax
    a.emit(b"\x40")  # inc eax
    a.jmp("spin")
    return pack_elf32(a.finalize(), b"\x00" * 64, data_off, 0x500)


def build_unlink_probe() -> bytes:
    """Exercises POSIX unlink-while-open on the in-memory overlay filesystem:
    creates /tmp/unlinked.tmp, unlinks it while keeping the fd open, writes and
    reads back 7 bytes through the open fd, checks stat returns -ENOENT, and
    records the outcome in /tmp/unlink.bin (wr_rc, rd_rc, stat_rc, 7 bytes)."""
    data_off = 0x0400
    data_va = VADDR + data_off
    data = bytearray(0x0400)
    pos = 0

    def add_str(b: bytes) -> int:
        nonlocal pos
        addr = data_va + pos
        data[pos:pos + len(b) + 1] = b + b"\x00"
        pos += len(b) + 1
        return addr

    s_tmp = add_str(b"/tmp/unlinked.tmp")
    s_out = add_str(b"/tmp/unlink.bin")
    s_msg = add_str(b"OPENOK!")
    v_fd = data_va + 0x100
    v_res = data_va + 0x120  # [0]=wr_rc, [4]=rd_rc, [8]=stat_rc, [12..19]=readback
    v_stat = data_va + 0x180
    v_ts = data_va + 0x240
    struct.pack_into("<II", data, 0x240, 0, 16_000_000)

    a = Asm32(VADDR + 0x80)
    # open("/tmp/unlinked.tmp", O_RDWR|O_CREAT|O_TRUNC = 0x242, 0644)
    a.mov_r32_imm32(0, 5)
    a.mov_r32_imm32(3, s_tmp)
    a.mov_r32_imm32(1, 0x242)
    a.mov_r32_imm32(2, 0o644)
    a.int80()
    a.mov_m32_r32(v_fd, 0)

    # unlink("/tmp/unlinked.tmp") -> syscall 10
    a.mov_r32_imm32(0, 10)
    a.mov_r32_imm32(3, s_tmp)
    a.int80()

    # write(fd, "OPENOK!", 7) -> syscall 4
    a.mov_r32_imm32(0, 4)
    a.mov_r32_m32(3, v_fd)
    a.mov_r32_imm32(1, s_msg)
    a.mov_r32_imm32(2, 7)
    a.int80()
    a.mov_m32_r32(v_res + 0, 0)

    # lseek(fd, 0, SEEK_SET) -> syscall 19
    a.mov_r32_imm32(0, 19)
    a.mov_r32_m32(3, v_fd)
    a.mov_r32_imm32(1, 0)
    a.mov_r32_imm32(2, 0)
    a.int80()

    # read(fd, v_res + 12, 7) -> syscall 3
    a.mov_r32_imm32(0, 3)
    a.mov_r32_m32(3, v_fd)
    a.mov_r32_imm32(1, v_res + 12)
    a.mov_r32_imm32(2, 7)
    a.int80()
    a.mov_m32_r32(v_res + 4, 0)

    # open("/tmp/unlinked.tmp", O_RDONLY) -> must return -ENOENT (-2)
    a.mov_r32_imm32(0, 5)
    a.mov_r32_imm32(3, s_tmp)
    a.mov_r32_imm32(1, 0)
    a.mov_r32_imm32(2, 0)
    a.int80()
    a.mov_m32_r32(v_res + 8, 0)

    # close(fd)
    a.mov_r32_imm32(0, 6)
    a.mov_r32_m32(3, v_fd)
    a.int80()

    # open("/tmp/unlink.bin", O_WRONLY|O_CREAT|O_TRUNC, 0644) and write 20 bytes
    a.mov_r32_imm32(0, 5)
    a.mov_r32_imm32(3, s_out)
    a.mov_r32_imm32(1, 0x241)
    a.mov_r32_imm32(2, 0o644)
    a.int80()
    a.emit(b"\x89\xC3")  # mov ebx, eax
    a.mov_r32_imm32(0, 4)
    a.mov_r32_imm32(1, v_res)
    a.mov_r32_imm32(2, 20)
    a.int80()
    a.mov_r32_imm32(0, 6)
    a.int80()

    a.label("sleep_loop")
    a.mov_r32_imm32(0, 162)
    a.mov_r32_imm32(3, v_ts)
    a.mov_r32_imm32(1, 0)
    a.int80()
    a.jmp("sleep_loop")
    return pack_elf32(a.finalize(), bytes(data), data_off, 0x0900)


def build_x11_input_probe() -> bytes:
    """Connects to BoxedWine's internal X11 server via int 0x9b, selects
    keyboard/button/motion events on the root window, focuses it, and logs each
    received GuestXEvent (first 64 bytes) into /tmp/x11events.bin."""
    X11_OPEN_DISPLAY = 0
    X11_SET_INPUT_FOCUS = 14
    X11_SELECT_INPUT = 15
    X11_GET_EVENT = 32
    X11_LOCK_EVENTS = 156
    X11_UNLOCK_EVENTS = 157
    X11_REMOVE_EVENT = 158
    EVENT_MASK = 0x4F  # KeyPress|KeyRelease|ButtonPress|ButtonRelease|PointerMotion

    data_off = 0x0400
    data_va = VADDR + data_off
    data = bytearray(0x0400)
    s_out = data_va
    out_name = b"/tmp/x11events.bin\x00"
    data[0:len(out_name)] = out_name
    v_dpy = data_va + 0x040
    v_root = data_va + 0x044
    v_fd = data_va + 0x048
    v_ts = data_va + 0x050
    v_ev = data_va + 0x100
    struct.pack_into("<II", data, 0x050, 0, 8_000_000)  # 8 ms poll

    a = Asm32(VADDR + 0x80)

    def push_imm(val: int) -> None:
        a.emit(b"\x68" + struct.pack("<I", val & 0xFFFFFFFF))

    def push_mem(addr: int) -> None:
        a.emit(b"\xFF\x35" + struct.pack("<I", addr & 0xFFFFFFFF))

    def x11_call(idx: int, n_args: int) -> None:
        push_imm(idx)
        a.emit(b"\xCD\x9B")
        a.emit(b"\x83\xC4" + bytes([(n_args + 1) * 4]))

    # dpy = XOpenDisplay(NULL)
    push_imm(0)
    x11_call(X11_OPEN_DISPLAY, 1)
    a.mov_m32_r32(v_dpy, 0)

    # root = dpy->screens->root (offsets 0x8C, 0x08)
    a.emit(b"\x8B\x80" + struct.pack("<I", 0x8C))  # mov eax, [eax+0x8c]
    a.emit(b"\x8B\x40\x08")                        # mov eax, [eax+8]
    a.mov_m32_r32(v_root, 0)

    # XSelectInput(dpy, root, EVENT_MASK)
    push_imm(EVENT_MASK)
    push_mem(v_root)
    push_mem(v_dpy)
    x11_call(X11_SELECT_INPUT, 3)

    # XSetInputFocus(dpy, root, RevertToPointerRoot=2, CurrentTime=0)
    push_imm(0)
    push_imm(2)
    push_mem(v_root)
    push_mem(v_dpy)
    x11_call(X11_SET_INPUT_FOCUS, 4)

    # fd = open("/tmp/x11events.bin", O_WRONLY|O_CREAT|O_TRUNC, 0644)
    a.mov_r32_imm32(0, 5)
    a.mov_r32_imm32(3, s_out)
    a.mov_r32_imm32(1, 0x241)
    a.mov_r32_imm32(2, 0o644)
    a.int80()
    a.mov_m32_r32(v_fd, 0)

    a.label("poll_loop")
    # XLockEvents(dpy)
    push_mem(v_dpy)
    x11_call(X11_LOCK_EVENTS, 1)
    # XGetEvent(dpy, v_ev, 0)
    push_imm(0)
    push_imm(v_ev)
    push_mem(v_dpy)
    x11_call(X11_GET_EVENT, 3)
    a.emit(b"\x85\xC0")  # test eax, eax
    a.jcc(0x84, "no_event")

    # XRemoveEvent(dpy, 0)
    push_imm(0)
    push_mem(v_dpy)
    x11_call(X11_REMOVE_EVENT, 2)
    # XUnlockEvents(dpy)
    push_mem(v_dpy)
    x11_call(X11_UNLOCK_EVENTS, 1)

    # write(fd, v_ev, 64)
    a.mov_r32_imm32(0, 4)
    a.mov_r32_m32(3, v_fd)
    a.mov_r32_imm32(1, v_ev)
    a.mov_r32_imm32(2, 64)
    a.int80()
    a.jmp("poll_loop")

    a.label("no_event")
    push_mem(v_dpy)
    x11_call(X11_UNLOCK_EVENTS, 1)
    # nanosleep(8ms)
    a.mov_r32_imm32(0, 162)
    a.mov_r32_imm32(3, v_ts)
    a.mov_r32_imm32(1, 0)
    a.int80()
    a.jmp("poll_loop")
    return pack_elf32(a.finalize(), bytes(data), data_off, 0x0900)


def build_gl_draw_probe() -> bytes:
    """Synthetic 32-bit x86 ELF that creates a mapped X11 child window via
    int 0x9b, creates a double-buffered RGBA GLX context via int 0x99, checks
    glGetIntegerv(GL_FRAMEBUFFER_BINDING) == 0, clears the screen to bright
    green (0.2, 0.8, 0.4, 1.0), and swaps buffers every frame."""
    X11_OPEN_DISPLAY = 0
    X11_CREATE_WINDOW = 7
    X11_MAP_WINDOW = 22
    GL_CLEAR_COLOR = 1
    GL_CLEAR = 2
    GL_GET_INTEGERV = 32
    GL_GET_STRING = 39
    GL_X_CREATE_CONTEXT = 338
    GL_X_MAKE_CURRENT = 339
    GL_X_CHOOSE_VISUAL = 2897
    GL_X_SWAP_BUFFERS = 2920
    K_GL_PROC_AVAILABLE = 3139
    GL_COLOR_BUFFER_BIT = 0x4000
    GL_EXTENSIONS = 0x1F03
    GL_FRAMEBUFFER_BINDING = 0x8CA6

    data_off = 0x0400
    data_va = VADDR + data_off
    data = bytearray(0x0400)
    pos = 0

    def add_str(b: bytes) -> int:
        nonlocal pos
        addr = data_va + pos
        data[pos:pos + len(b) + 1] = b + b"\x00"
        pos += len(b) + 1
        return addr

    s_out = add_str(b"/tmp/gldraw.bin")
    s_ext_out = add_str(b"/tmp/glext.txt")
    s_p0 = add_str(b"glActiveTextureARB")
    s_p1 = add_str(b"glBindBufferARB")
    s_p2 = add_str(b"glGenFramebuffersEXT")
    s_p3 = add_str(b"glBlitFramebufferEXT")
    s_p4 = add_str(b"glCreateShaderObjectARB")

    v_dpy = data_va + 0x140
    v_root = data_va + 0x144
    v_win = data_va + 0x148
    v_vis = data_va + 0x14C
    v_ctx = data_va + 0x150
    v_ext_ptr = data_va + 0x154
    v_attrs = data_va + 0x160  # [GLX_RGBA=4, GLX_DOUBLEBUFFER=5, 0]
    struct.pack_into("<III", data, 0x160, 4, 5, 0)
    # [0]=magic "GLOK", [4]=fbo_binding (init 0xdeadbeef), [8]=ctx, [12..16]=5 proc avail bytes
    v_res = data_va + 0x180
    struct.pack_into("<III", data, 0x180, 0x4B4F4C47, 0xDEADBEEF, 0)
    v_ts = data_va + 0x1A0
    struct.pack_into("<II", data, 0x1A0, 0, 16_000_000)

    def f32(val: float) -> int:
        return struct.unpack("<I", struct.pack("<f", val))[0]

    a = Asm32(VADDR + 0x80)

    def push_imm(val: int) -> None:
        a.emit(b"\x68" + struct.pack("<I", val & 0xFFFFFFFF))

    def push_mem(addr: int) -> None:
        a.emit(b"\xFF\x35" + struct.pack("<I", addr & 0xFFFFFFFF))

    def x11_call(idx: int, n_args: int) -> None:
        push_imm(idx)
        a.emit(b"\xCD\x9B")
        a.emit(b"\x83\xC4" + bytes([(n_args + 1) * 4]))

    def gl_call(op: int, n_args: int) -> None:
        a.emit(b"\x6A\x00")  # dummy slot so ARG1 is at ESP+4
        a.emit(b"\xCD\x99" + struct.pack("<I", op))
        a.emit(b"\x83\xC4" + bytes([(n_args + 1) * 4]))

    # dpy = XOpenDisplay(NULL)
    push_imm(0)
    x11_call(X11_OPEN_DISPLAY, 1)
    a.mov_m32_r32(v_dpy, 0)

    # root = dpy->screens->root
    a.emit(b"\x8B\x80" + struct.pack("<I", 0x8C))
    a.emit(b"\x8B\x40\x08")
    a.mov_m32_r32(v_root, 0)

    # win = XCreateWindow(dpy, root, 0, 0, 320, 240, 0, 32, InputOutput=1, CopyFromParent=0, 0, 0)
    push_imm(0); push_imm(0); push_imm(0); push_imm(1); push_imm(32); push_imm(0)
    push_imm(240); push_imm(320); push_imm(0); push_imm(0)
    push_mem(v_root); push_mem(v_dpy)
    x11_call(X11_CREATE_WINDOW, 12)
    a.mov_m32_r32(v_win, 0)

    # XMapWindow(dpy, win)
    push_mem(v_win); push_mem(v_dpy)
    x11_call(X11_MAP_WINDOW, 2)

    # vis = glXChooseVisual(dpy, 0, v_attrs)
    push_imm(v_attrs); push_imm(0); push_mem(v_dpy)
    gl_call(GL_X_CHOOSE_VISUAL, 3)
    a.mov_m32_r32(v_vis, 0)

    # ctx = glXCreateContext(dpy, vis, NULL, True)
    push_imm(1); push_imm(0); push_mem(v_vis); push_mem(v_dpy)
    gl_call(GL_X_CREATE_CONTEXT, 4)
    a.mov_m32_r32(v_ctx, 0)
    a.mov_m32_r32(v_res + 8, 0)

    # glXMakeCurrent(dpy, win, ctx)
    push_mem(v_ctx); push_mem(v_win); push_mem(v_dpy)
    gl_call(GL_X_MAKE_CURRENT, 3)

    # glGetIntegerv(GL_FRAMEBUFFER_BINDING, v_res + 4) -> must return 0!
    push_imm(v_res + 4); push_imm(GL_FRAMEBUFFER_BINDING)
    gl_call(GL_GET_INTEGERV, 2)

    # Probe ARB/EXT proc availability (issue #900)
    for idx, s_va in enumerate((s_p0, s_p1, s_p2, s_p3, s_p4)):
        push_imm(s_va)
        gl_call(K_GL_PROC_AVAILABLE, 1)
        a.emit(b"\xA2" + struct.pack("<I", v_res + 12 + idx))

    # Write 20 bytes to /tmp/gldraw.bin
    a.mov_r32_imm32(0, 5)
    a.mov_r32_imm32(3, s_out)
    a.mov_r32_imm32(1, 0x241)
    a.mov_r32_imm32(2, 0o644)
    a.int80()
    a.emit(b"\x89\xC3")
    a.mov_r32_imm32(0, 4)
    a.mov_r32_imm32(1, v_res)
    a.mov_r32_imm32(2, 20)
    a.int80()
    a.mov_r32_imm32(0, 6)
    a.int80()

    # glGetString(GL_EXTENSIONS) -> dump filtered extension string to /tmp/glext.txt
    push_imm(GL_EXTENSIONS)
    gl_call(GL_GET_STRING, 1)
    a.mov_m32_r32(v_ext_ptr, 0)
    a.emit(b"\x85\xC0")  # test eax, eax
    a.jcc(0x84, "skip_ext")
    # edx = strlen(eax)
    a.emit(b"\x31\xD2")  # xor edx, edx
    a.label("ext_len")
    a.emit(b"\x80\x3C\x10\x00")  # cmp byte [eax+edx], 0
    a.jcc(0x84, "ext_len_done")
    a.emit(b"\x42")  # inc edx
    a.jmp("ext_len")
    a.label("ext_len_done")
    a.emit(b"\x52")  # push edx (len)
    a.mov_r32_imm32(0, 5)
    a.mov_r32_imm32(3, s_ext_out)
    a.mov_r32_imm32(1, 0x241)
    a.mov_r32_imm32(2, 0o644)
    a.int80()
    a.emit(b"\x89\xC3")  # mov ebx, eax (fd)
    a.emit(b"\x5A")      # pop edx (len)
    a.mov_r32_m32(1, v_ext_ptr)  # mov ecx, [v_ext_ptr]
    a.mov_r32_imm32(0, 4)        # write(fd, ext_ptr, len)
    a.int80()
    a.mov_r32_imm32(0, 6)        # close(fd)
    a.int80()
    a.label("skip_ext")

    # Draw loop: clear to (0.2, 0.8, 0.4, 1.0) -> RGB=(51, 204, 102) and swap
    a.label("draw_loop")
    push_imm(f32(1.0)); push_imm(f32(0.4)); push_imm(f32(0.8)); push_imm(f32(0.2))
    gl_call(GL_CLEAR_COLOR, 4)
    push_imm(GL_COLOR_BUFFER_BIT)
    gl_call(GL_CLEAR, 1)
    push_mem(v_win); push_mem(v_dpy)
    gl_call(GL_X_SWAP_BUFFERS, 2)

    # nanosleep(16 ms)
    a.mov_r32_imm32(0, 162)
    a.mov_r32_imm32(3, v_ts)
    a.mov_r32_imm32(1, 0)
    a.int80()
    a.jmp("draw_loop")
    return pack_elf32(a.finalize(), bytes(data), data_off, 0x0900)


def build_exit_group_probe() -> bytes:
    """Spawns a sibling thread via Linux clone(CLONE_THREAD|CLONE_VM|CLONE_FS|
    CLONE_FILES|CLONE_SIGHAND|CLONE_SETTLS|CLONE_PARENT_SETTID|
    CLONE_CHILD_CLEARTID|CLONE_SYSVSEM = 0x3D0F00) that stays runnable while
    the main thread calls exit_group(0), verifying multi-thread teardown does
    not dereference null KMemoryData on the sibling thread's next scheduler
    turn (issue #900)."""
    data_off = 0x0400
    data_va = VADDR + data_off
    data = bytearray(0x1000)
    v_tls = data_va + 0x020       # 16 zero bytes (struct user_desc)
    v_tid = data_va + 0x040       # ptid / ctid slot
    v_child_ran = data_va + 0x048 # set by sibling thread before yielding
    child_stack_off = 0x0F00
    child_stack_top = data_va + child_stack_off

    a = Asm32(VADDR + 0x80)
    # clone(flags=0x3D0F00, child_stack=child_stack_top, ptid=v_tid, tls=v_tls, ctid=v_tid)
    a.mov_r32_imm32(0, 120)
    a.mov_r32_imm32(3, 0x003D0F00)
    a.mov_r32_imm32(1, child_stack_top)
    a.mov_r32_imm32(2, v_tid)
    a.mov_r32_imm32(6, v_tls)
    a.mov_r32_imm32(7, v_tid)
    a.int80()

    # Parent: yield until sibling thread has executed and yielded back onto scheduledThreads
    a.label("wait_child")
    a.mov_r32_m32(0, v_child_ran)
    a.emit(b"\x85\xC0")  # test eax, eax
    a.jcc(0x85, "do_exit_group")
    a.mov_r32_imm32(0, 158)  # sched_yield
    a.int80()
    a.jmp("wait_child")

    a.label("do_exit_group")
    # Set EFLAGS.TF (0x100) right before exit_group(0) so int 0x80 executes via
    # CPU::runNextSingleOp() with debugTrapActive=true (exact path of issue #900
    # after Wine SEH / debugger trap).
    a.mov_r32_imm32(0, 252)  # exit_group(0)
    a.mov_r32_imm32(3, 0)
    a.emit(b"\x9C")                                  # pushfd
    a.emit(b"\x81\x0C\x24" + struct.pack("<I", 0x100))  # or dword [esp], 0x100 (TF)
    a.emit(b"\x9D")                                  # popfd
    a.int80()

    # Child thread (entry loaded by BoxedWine from [child_stack_top + 8]):
    # mark itself active and keep yielding so it stays on scheduledThreads
    a.label("child_spin")
    a.emit(b"\xFF\x05" + struct.pack("<I", v_child_ran))  # inc dword [v_child_ran]
    a.mov_r32_imm32(0, 158)  # sched_yield
    a.int80()
    a.jmp("child_spin")

    code = a.finalize()
    child_entry_va = a.base_va + a.labels["child_spin"]
    struct.pack_into("<I", data, child_stack_off + 8, child_entry_va)
    return pack_elf32(code, bytes(data), data_off, 0x1500)


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--wine-probe":
        out_path = sys.argv[2]
        blob = build_wine_probe()
    elif len(sys.argv) == 3 and sys.argv[1] == "--gl-probe":
        out_path = sys.argv[2]
        blob = build_gl_probe()
    elif len(sys.argv) == 3 and sys.argv[1] == "--gl-draw-probe":
        out_path = sys.argv[2]
        blob = build_gl_draw_probe()
    elif len(sys.argv) == 3 and sys.argv[1] == "--exit-group-probe":
        out_path = sys.argv[2]
        blob = build_exit_group_probe()
    elif len(sys.argv) == 3 and sys.argv[1] == "--cpu-burn":
        out_path = sys.argv[2]
        blob = build_cpu_burn()
    elif len(sys.argv) == 3 and sys.argv[1] == "--unlink-probe":
        out_path = sys.argv[2]
        blob = build_unlink_probe()
    elif len(sys.argv) == 3 and sys.argv[1] == "--x11-input-probe":
        out_path = sys.argv[2]
        blob = build_x11_input_probe()
    elif len(sys.argv) == 2 and not sys.argv[1].startswith("-"):
        out_path = sys.argv[1]
        blob = build_elf()
    else:
        sys.exit("usage: gen-x86-elf.py [--wine-probe|--gl-probe|--gl-draw-probe|--exit-group-probe|--cpu-burn|--unlink-probe|--x11-input-probe] <out.elf>")
    with open(out_path, "wb") as f:
        f.write(blob)
