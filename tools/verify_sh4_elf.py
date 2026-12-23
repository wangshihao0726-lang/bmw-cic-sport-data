#!/usr/bin/env python3
"""严格校验 QNX 6.3.2 SH-4 目标文件 ELF 结构与实车符号白名单。

支持 profile:
  - cfw:     libsportdata.so (仅导出 cicfw_module_query)
  - exec:    moip_probe (ET_EXEC, PT_INTERP=/usr/lib/ldqnx.so.2)
  - sd_shim: SDPlugin.so (NOR Flash 超薄层, 仅导出 pluginAppInfo, 体积 <= 24576B)
  - sd_core: libsportdata_core.so (HDD 核心引擎, 仅导出 sd_core_bind, 零 libgcc sfuncs)
  - helper:  sdata_helper (U 盘轻量辅助工具, ET_EXEC, 仅依赖 libc.so.2, 体积 <= 32768B)
"""
import argparse
import struct
from pathlib import Path

BASE_LIBC_COMMON = {
    "memcpy", "memset",
    "close", "select", "clock_gettime", "usleep", "htons",
    "fopen", "fread", "fwrite", "fclose",
}
BASE_LIBC_THREADS = {
    "pthread_mutex_init", "pthread_mutex_lock", "pthread_mutex_unlock", "pthread_mutex_destroy",
    "pthread_create", "pthread_join", "pthread_detach", "pthread_self",
}
BASE_LIBC_FS_DL = {"access", "mkdir", "unlink", "dlopen", "dlsym", "sleep"}
BASE_LIBC_QNX_CHAN = {"name_open", "name_close", "MsgSend_r", "TimerTimeout"}
BASE_LIBSOCKET = {"socket", "connect", "send", "recv", "shutdown"}

SD_SHIM_CPP_ALLOWED = {
    "_ZN3bmw11BasicStringIcEC1EPKc",
    "_ZN3bmw11BasicStringIcED1Ev",
    "_ZN3bmw9PluginAppC1ERNS_11IDispatcherENS_11BasicStringIcEERKNS_6BundleES7_",
    "_ZN3bmw9PluginApp10addHandlerEjRKNS_8DelegateIbRKNS_6ParcelEvvvEE",
    "_ZN3bmw9PluginApp10addHandlerEjjRKNS_8DelegateIbRKNS_6ParcelEvvvEE",
    "_ZN3bmw9PluginApp11updateModelEjPKc",
    "_ZN3bmw9PluginApp12triggerEventEj",
}

PROFILES = {
    "cfw": {
        "exec": False,
        "soname": "libsportdata.so",
        "needed": {"libc.so.2", "libsocket.so.2"},
        "exports": ["cicfw_module_query"],
        "imports": BASE_LIBC_COMMON | BASE_LIBC_THREADS | BASE_LIBC_FS_DL | BASE_LIBC_QNX_CHAN | BASE_LIBSOCKET,
        "max_size": 128 * 1024,
    },
    "exec": {
        "exec": True,
        "soname": None,
        "needed": {"libc.so.2", "libsocket.so.2"},
        "exports": None,
        "imports": BASE_LIBC_COMMON | BASE_LIBC_FS_DL | BASE_LIBC_QNX_CHAN | BASE_LIBSOCKET | {"bind", "setsockopt", "sendto", "recvfrom", "_init_libc", "exit", "write"},
        "max_size": 128 * 1024,
    },
    "sd_shim": {
        "exec": False,
        "soname": "SDPlugin.so",
        "needed": {"libc.so.2", "libAppFramework.A.so", "libCoreFramework.A.so"},
        "exports": ["pluginAppInfo"],
        "imports": {"memcpy", "memset", "access", "dlopen", "dlsym", "sleep",
                    "fopen", "fwrite", "fclose",
                    "pthread_mutex_init", "pthread_mutex_lock", "pthread_mutex_unlock",
                    "pthread_create", "pthread_join", "pthread_detach", "pthread_self"} | SD_SHIM_CPP_ALLOWED,
        "max_size": 24576,
    },
    "sd_core": {
        "exec": False,
        "soname": "libsportdata_core.so",
        "needed": {"libc.so.2", "libsocket.so.2"},
        "exports": ["sd_core_bind"],
        "imports": BASE_LIBC_COMMON | BASE_LIBC_THREADS | BASE_LIBC_FS_DL | BASE_LIBC_QNX_CHAN | BASE_LIBSOCKET,
        "max_size": 128 * 1024,
    },
    "helper": {
        "exec": True,
        "soname": None,
        "needed": {"libc.so.2"},
        "exports": None,
        "imports": {
            "_init_libc", "exit", "write",
            "fopen", "fread", "fclose",
            "sync", "sleep", "sysmgr_reboot",
            "memcpy", "memset",
        },
        "max_size": 32 * 1024,
    },
}

FORBIDDEN_PREFIXES = (
    "__udivsi3", "__sdivsi3", "__umodsi3", "__modsi3",
    "__stack_chk", "__movmem", "__ashl", "__ashr", "__lshr",
)
FORBIDDEN_EXACT = {
    "fcntl", "__get_errno_ptr", "errno", "ioctl",
    "printf", "snprintf", "fprintf", "stdout", "stderr", "_Files",
}


def verify(elf_path: Path, profile_name: str):
    prof = PROFILES[profile_name]
    is_exec = prof["exec"]
    data = elf_path.read_bytes()
    if len(data) < 52 or data[:4] != b"\x7fELF":
        raise SystemExit(f"FAIL: not an ELF file: {elf_path}")

    ei_class, ei_data = data[4], data[5]
    (
        e_type, e_machine, _e_version, e_entry, e_phoff, e_shoff,
        _e_flags, _e_ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx
    ) = struct.unpack_from("<HHIIIIIHHHHHH", data, 16)

    errors = []
    if len(data) > prof["max_size"]:
        errors.append(f"size {len(data)} exceeds limit {prof['max_size']} for profile {profile_name}")
    if ei_class != 1:
        errors.append(f"expected ELF32 (1), got {ei_class}")
    if ei_data != 1:
        errors.append(f"expected little-endian (1), got {ei_data}")
    if is_exec:
        if e_type != 2:
            errors.append(f"expected ET_EXEC (2), got {e_type}")
        if e_entry < 0x08040000:
            errors.append(f"unexpected e_entry {hex(e_entry)} (< 0x08040000)")
    else:
        if e_type != 3:
            errors.append(f"expected ET_DYN (3), got {e_type}")
    if e_machine != 42:
        errors.append(f"expected EM_SH (42), got {e_machine}")

    interp = None
    gnu_stack_flags = None
    for i in range(e_phnum):
        p_type, p_off, _p_vaddr, _p_paddr, p_filesz, _p_memsz, p_flags, _p_align = struct.unpack_from(
            "<8I", data, e_phoff + i * e_phentsize
        )
        if p_type == 3:
            interp = data[p_off:p_off + p_filesz]
        elif p_type == 0x6474e551:  # PT_GNU_STACK
            gnu_stack_flags = p_flags

    if is_exec and interp != b"/usr/lib/ldqnx.so.2\x00":
        errors.append(f"expected PT_INTERP=/usr/lib/ldqnx.so.2\\0, got {interp!r}")
    if gnu_stack_flags is None:
        if not is_exec:
            errors.append("missing PT_GNU_STACK segment (must be linked with -z noexecstack)")
    elif (gnu_stack_flags & 1) != 0:
        errors.append(f"PT_GNU_STACK is executable (p_flags=0x{gnu_stack_flags:x}, PF_X must be 0)")

    shstr_off, shstr_sz = struct.unpack_from("<II", data, e_shoff + e_shstrndx * e_shentsize + 16)
    shstr = data[shstr_off:shstr_off + shstr_sz]

    def sname(tbl, off):
        end = tbl.find(b"\0", off)
        return tbl[off:end].decode("latin1", errors="replace")

    sections = {}
    sec_list = []
    for i in range(e_shnum):
        sh_name, sh_type, sh_flags, sh_addr, sh_offset, sh_size, sh_link, _sh_info, _sh_align, sh_entsize = struct.unpack_from(
            "<IIIIIIIIII", data, e_shoff + i * e_shentsize
        )
        nm = sname(shstr, sh_name)
        info = (nm, sh_type, sh_flags, sh_addr, sh_offset, sh_size, sh_link, sh_entsize)
        sections[nm] = info
        sec_list.append(info)

    if ".hash" not in sections:
        errors.append("missing SysV .hash section")
    if ".gnu.hash" in sections:
        errors.append("unexpected .gnu.hash section (QNX 6.3 loader needs SysV .hash)")

    for forbidden_sec in (".ctors", ".dtors", ".init_array", ".fini_array"):
        if forbidden_sec in sections and sections[forbidden_sec][5] > 0:
            errors.append(f"forbidden non-empty section {forbidden_sec} ({sections[forbidden_sec][5]} bytes)")

    needed = set()
    has_textrel = False
    dt_flags = 0
    soname = ""
    if ".dynamic" not in sections:
        errors.append("missing .dynamic section")
    else:
        dyn = sections[".dynamic"]
        str_sec = sec_list[dyn[6]]
        dynstr = data[str_sec[4]:str_sec[4] + str_sec[5]]
        for off in range(dyn[4], dyn[4] + dyn[5], 8):
            tag, val = struct.unpack_from("<II", data, off)
            if tag == 0:
                break
            if tag == 1:
                needed.add(sname(dynstr, val))
            elif tag == 14:
                soname = sname(dynstr, val)
            elif tag == 22:
                has_textrel = True
            elif tag == 30:  # DT_FLAGS
                dt_flags |= val

    if has_textrel or (dt_flags & 0x4) != 0:
        errors.append("DT_TEXTREL / DT_FLAGS(DF_TEXTREL) present (must have no text relocations)")
    if prof["soname"] is not None and soname != prof["soname"]:
        errors.append(f"expected DT_SONAME {prof['soname']!r}, got {soname!r}")
    if not needed.issubset(prof["needed"]):
        errors.append(f"unexpected DT_NEEDED: {sorted(needed - prof['needed'])}")

    exported = []
    imported = []
    if ".dynsym" not in sections:
        errors.append("missing .dynsym section")
    else:
        ds = sections[".dynsym"]
        str_sec = sec_list[ds[6]]
        dynstr = data[str_sec[4]:str_sec[4] + str_sec[5]]
        for off in range(ds[4], ds[4] + ds[5], ds[7]):
            st_name, _st_val, _st_sz, st_info, _st_oth, st_shndx = struct.unpack_from("<IIIBBH", data, off)
            nm = sname(dynstr, st_name)
            if not nm:
                continue
            bind = st_info >> 4
            if st_shndx == 0:
                imported.append(nm)
            elif bind in (1, 2):
                exported.append(nm)

    if prof["exports"] is not None and sorted(exported) != sorted(prof["exports"]):
        errors.append(f"expected sole export {prof['exports']}, got {sorted(exported)}")

    whitelist = prof["imports"]
    for sym in sorted(set(imported)):
        if sym in FORBIDDEN_EXACT or any(sym.startswith(p) for p in FORBIDDEN_PREFIXES):
            errors.append(f"forbidden imported symbol: {sym}")
        elif sym not in whitelist:
            errors.append(f"unapproved imported symbol (not in real-car whitelist for {profile_name}): {sym}")

    print(f"ELF CHECK ({profile_name}): {elf_path}")
    print(f"  Size:     {len(data)} bytes (limit {prof['max_size']})")
    print(f"  Entry:    {hex(e_entry)}")
    if is_exec:
        print(f"  INTERP:   {interp!r}")
    else:
        print(f"  SONAME:   {soname}")
    print(f"  STACK:    {hex(gnu_stack_flags) if gnu_stack_flags is not None else 'missing'}")
    print(f"  NEEDED:   {sorted(needed)}")
    print(f"  Exported: {sorted(exported)}")
    print(f"  Imported ({len(set(imported))}): {sorted(set(imported))}")

    if errors:
        print("FAIL:")
        for e in errors:
            print(f"  - {e}")
        raise SystemExit(1)

    print(f"PASS: SH-4 QNX 6.3.2 {profile_name} ELF verification succeeded.")


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--exec", dest="is_exec", action="store_true")
    ap.add_argument("--profile", choices=sorted(PROFILES.keys()), default=None)
    ap.add_argument("path", type=Path)
    args = ap.parse_args()
    prof = args.profile if args.profile else ("exec" if args.is_exec else "cfw")
    verify(args.path, prof)
