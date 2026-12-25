#!/usr/bin/env python3
"""BMW CIC Sport Data 一键构建、测试、SH-4 交叉编译与校验脚本。

用法:
  python3 tools/build.py --all    # 执行宿主机编译 + 测试 + E2E + SH-4 编译 + ELF 校验 + receipt
  python3 tools/build.py --host   # 仅宿主机编译与测试（含工具链与脚本单测）
  python3 tools/build.py --sh4    # 仅 SH-4 QNX 6.3.2 交叉编译与 ELF 校验
"""
import argparse
import hashlib
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "out"
BUILD_HOST = OUT / "build" / "host"
BUILD_SH4 = OUT / "build" / "sh4"
STUBS_DIR = OUT / "build" / "stubs"
PKG_PLUGIN = OUT / "pkg" / "plugins" / "sport-data"

# Toolchain is discovered via --qnx-root, env QNX_ROOT / SDATA_NTO_ROOT / QNX_HOST, or ./toolchain/qnx630
CORE_SRCS = [
    "src/core/math_u32.c",
    "src/core/moip_ro.c",
    "src/core/telemetry.c",
    "src/core/statusbar_b0909.c",
    "src/core/hmi_profile.c",
    "src/core/ui_model.c",
]

# 仅用于 SH-4 链接验证的最小符号 stub（绝不打包进 out/pkg/ 或 out/usb/！）
SH4_STUBS = {
    "libc.so.2": [
        "_init_libc", "exit", "write",
        "memcpy", "memset",
        "close", "select", "clock_gettime", "usleep", "htons",
        "pthread_mutex_init", "pthread_mutex_lock", "pthread_mutex_unlock", "pthread_mutex_destroy",
        "pthread_create", "pthread_join", "pthread_detach", "pthread_self",
        "fopen", "fread", "fwrite", "fclose",
        "access", "mkdir", "unlink", "dlopen", "dlsym", "sleep",
        "sync", "sysmgr_reboot",
        "name_open", "name_close", "MsgSend_r", "TimerTimeout",
    ],
    "libsocket.so.2": [
        "socket", "connect", "send", "recv", "shutdown",
        "bind", "setsockopt", "sendto", "recvfrom",
    ],
    "libCoreFramework.A.so": [
        "_ZN3bmw11BasicStringIcEC1EPKc",
        "_ZN3bmw11BasicStringIcED1Ev",
    ],
    "libAppFramework.A.so": [
        "_ZN3bmw9PluginAppC1ERNS_11IDispatcherENS_11BasicStringIcEERKNS_6BundleES7_",
        "_ZN3bmw9PluginApp10addHandlerEjRKNS_8DelegateIbRKNS_6ParcelEvvvEE",
        "_ZN3bmw9PluginApp10addHandlerEjjRKNS_8DelegateIbRKNS_6ParcelEvvvEE",
        "_ZN3bmw9PluginApp11updateModelEjPKc",
        "_ZN3bmw9PluginApp12triggerEventEj",
    ],
}


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run(cmd, env=None, label=None):
    if label:
        print(f"==> {label}")
    r = subprocess.run([str(c) for c in cmd], env=env, text=True)
    if r.returncode != 0:
        raise SystemExit(f"FAILED ({r.returncode}): {' '.join(str(c) for c in cmd)}")


def build_and_test_host():
    BUILD_HOST.mkdir(parents=True, exist_ok=True)
    cc = shutil.which("clang") or shutil.which("gcc")
    if not cc:
        raise SystemExit("no host C compiler found (clang/gcc)")
    cflags = ["-std=c99", "-O2", "-Wall", "-Wextra", "-Werror", "-I" + str(ROOT / "include")]

    # 1. 核心单元测试
    test_core_bin = BUILD_HOST / "test_core"
    run([cc] + cflags + [str(ROOT / s) for s in CORE_SRCS] + [
        str(ROOT / "src/core/hmi_native_b0909.c"),
        str(ROOT / "src/plat/plat_posix.c"),
        str(ROOT / "tests/test_core.c"),
        "-pthread", "-o", str(test_core_bin),
    ], label="编译宿主机单元测试 test_core")
    run([str(test_core_bin)], label="运行宿主机单元测试 test_core")
    run([sys.executable, ROOT / "tests/test_native_split.py"], env={**os.environ, "CC": cc},
        label="回放四种固件的分屏菜单、焦点切换和旅程数据刷新")

    # 2. 只读探针工具 moip_probe（含 -DSDATA_NO_THREADS 编译验证）
    probe_bin = BUILD_HOST / "moip_probe"
    run([cc] + cflags + [str(ROOT / s) for s in CORE_SRCS] + [
        str(ROOT / "src/plat/plat_posix.c"),
        str(ROOT / "tools/moip_probe.c"),
        "-pthread", "-o", str(probe_bin),
    ], label="编译只读探针工具 moip_probe")

    probe_nt_bin = BUILD_HOST / "moip_probe_nothread"
    run([cc] + cflags + ["-DSDATA_NO_THREADS"] + [str(ROOT / s) for s in CORE_SRCS] + [
        str(ROOT / "src/plat/plat_posix.c"),
        str(ROOT / "tools/moip_probe.c"),
        "-o", str(probe_nt_bin),
    ], label="编译无线程探针工具 moip_probe_nothread (QNX 6.3.0 兼容校验)")

    # 2b. 只读 HSFZ 探针工具 hsfz_probe（含 -DSDATA_NO_THREADS）
    hsfz_bin = BUILD_HOST / "hsfz_probe"
    run([cc] + cflags + ["-DSDATA_NO_THREADS"] + [str(ROOT / s) for s in CORE_SRCS] + [
        str(ROOT / "src/plat/plat_posix.c"),
        str(ROOT / "tools/hsfz_probe.c"),
        "-o", str(hsfz_bin),
    ], label="编译只读 HSFZ 探针工具 hsfz_probe (F系以太网诊断探测)")

    # 3. 宿主机 CFW 模块联调测试器
    mod_test_bin = BUILD_HOST / "test_module_host"
    run([cc] + cflags + ["-DSDATA_HOST_TEST"] + [str(ROOT / s) for s in CORE_SRCS] + [
        str(ROOT / "src/plat/plat_posix.c"),
        str(ROOT / "src/plugin/cfw_sport_module.c"),
        str(ROOT / "tests/test_module_host.c"),
        "-pthread", "-o", str(mod_test_bin),
    ], label="编译宿主机模块测试器 test_module_host")

    # 3b. 宿主机原生 HmiMain 双层核心引擎联调测试器 (sd_core_main.c)
    sd_test_bin = BUILD_HOST / "test_sd_plugin_host"
    run([cc] + cflags + ["-DSDATA_HOST_TEST"] + [str(ROOT / s) for s in CORE_SRCS] + [
        str(ROOT / "src/core/hmi_native_b0909.c"),
        str(ROOT / "src/plat/plat_posix.c"),
        str(ROOT / "src/plugin/sd_core_main.c"),
        str(ROOT / "tests/test_sd_plugin_host.c"),
        "-pthread", "-o", str(sd_test_bin),
    ], label="编译宿主机原生插件测试器 test_sd_plugin_host")

    # 4. 端到端 MOIP 1.2 + B0909 GMTP v1 本地 TCP 仿真测试
    run([sys.executable, str(ROOT / "tests/test_e2e_moip.py"),
         str(probe_nt_bin), str(mod_test_bin), str(sd_test_bin)],
        label="运行端到端 MOIP / GMTP 仿真集成测试")
    run([sys.executable, str(ROOT / "tests/test_polling.py")],
        label="验证后台采集开关、页面退出和诊断连接释放")
    # 4b. 编译宿主机辅助工具 sdata_helper（dry-run sysreboot，供 test_tools.py 仿真调用）
    helper_host_bin = BUILD_HOST / "sdata_helper"
    run([cc] + cflags + [str(ROOT / "tools/sdata_helper.c"), "-o", str(helper_host_bin)],
        label="编译宿主机辅助工具 sdata_helper (dry-run sysreboot)")
    # 5. 安装/卸载/提取脚本与工具链单测
    test_tools = ROOT / "tests" / "test_tools.py"
    if test_tools.exists():
        run([sys.executable, str(test_tools)], label="运行工具链、脚本与打包回归测试 test_tools.py")
    return [probe_bin, probe_nt_bin, hsfz_bin, sd_test_bin, helper_host_bin]


def find_qnx_toolchain(qnx_root_arg: str = None):
    candidates = []
    if qnx_root_arg:
        candidates.append(Path(qnx_root_arg))
    for env_key in ("QNX_ROOT", "SDATA_NTO_ROOT"):
        val = os.environ.get(env_key)
        if val:
            candidates.append(Path(val))
    candidates.append(ROOT / "toolchain" / "qnx630")

    qnx_host_env = os.environ.get("QNX_HOST")
    target = "sh-unknown-nto-qnx6.3.0"
    prefix = None
    nto_mac = None
    for cand in candidates:
        p = cand / "prefix" if (cand / "prefix").is_dir() else cand
        if (p / "usr/bin" / f"{target}-gcc").exists():
            nto_mac = cand
            prefix = p
            break
    if prefix is None and qnx_host_env:
        p = Path(qnx_host_env)
        if (p / "usr/bin" / f"{target}-gcc").exists():
            prefix = p
            nto_mac = p.parent

    if prefix is None:
        raise SystemExit(
            f"SH-4 QNX toolchain ({target}-gcc) not found.\n"
            "Pass --qnx-root <path> or set QNX_ROOT / SDATA_NTO_ROOT / QNX_HOST env var.\n"
            "Host unit tests do not need the toolchain: run `python3 tools/build.py --host`."
        )

    target_dir = Path(os.environ.get("QNX_TARGET", str(prefix / "target")))
    mininc = (nto_mac / "mininc") if (nto_mac and (nto_mac / "mininc").is_dir()) else (ROOT / "mininc")
    gcc = prefix / "usr/bin" / f"{target}-gcc"
    libexec_base = prefix / "usr/libexec/gcc" / target
    bp = None
    if libexec_base.is_dir():
        ver_dirs = sorted(
            [d for d in libexec_base.iterdir() if d.is_dir() and ((d / "cc1").exists() or (d / "cc1.exe").exists())],
            key=lambda p: p.name,
            reverse=True,
        )
        if ver_dirs:
            bp = ver_dirs[0]
    if bp is None:
        bp = libexec_base / "4.6.3"
    env = os.environ.copy()
    env.update({
        "QNX_HOST": str(prefix),
        "QNX_TARGET": str(target_dir),
        "GCC_EXEC_PREFIX": str(prefix / "usr/libexec/gcc") + "/",
        "PATH": str(prefix / "usr/bin") + os.pathsep + env.get("PATH", ""),
        "LC_ALL": "C",
    })
    return {
        "target": target,
        "gcc": gcc,
        "as": prefix / "usr/bin" / f"{target}-as",
        "ld": prefix / "usr/bin" / f"{target}-ld",
        "bp": str(bp) + "/",
        "mininc": mininc,
        "env": env,
    }


def make_stub_so(tc, soname: str, symbols: list) -> Path:
    STUBS_DIR.mkdir(parents=True, exist_ok=True)
    asm = STUBS_DIR / f"{soname}.s"
    obj = STUBS_DIR / f"{soname}.o"
    so = STUBS_DIR / soname
    lines = [".text", ".align 2"]
    for s in symbols:
        lines.extend([f".global {s}", f".type {s},@function", f"{s}:", "    rts", "    nop"])
    asm.write_text("\n".join(lines) + "\n")
    run([tc["as"], "-little", "--isa=sh4", "-o", obj, asm], env=tc["env"])
    run([tc["ld"], "-EL", "-m", "shlelf_nto", "-shared", "-soname", soname, "--hash-style=sysv", "-o", so, obj], env=tc["env"])
    return so


def build_and_verify_sh4(qnx_root_arg: str = None):
    tc = find_qnx_toolchain(qnx_root_arg)
    BUILD_SH4.mkdir(parents=True, exist_ok=True)
    (BUILD_SH4 / "asm").mkdir(parents=True, exist_ok=True)
    PKG_PLUGIN.mkdir(parents=True, exist_ok=True)

    units = CORE_SRCS + ["src/plat/plat_qnx_sh4.c", "src/plugin/cfw_sport_module.c"]
    objs = []
    cflags = [
        f"-B{tc['bp']}", "-m4", "-ml", "-std=c99", "-O2",
        "-Wall", "-Wextra", "-Werror",
        "-fPIC", "-ffreestanding", "-fno-builtin",
        "-fno-stack-protector", "-fno-asynchronous-unwind-tables", "-fno-unwind-tables",
        "-nostdinc",
        f"-I{tc['mininc']}",
        f"-I{ROOT / 'include'}",
    ]
    for rel in units:
        base = Path(rel).stem
        asm_path = BUILD_SH4 / "asm" / f"{base}.s"
        obj_path = BUILD_SH4 / f"{base}.o"
        run([tc["gcc"]] + cflags + ["-S", str(ROOT / rel), "-o", str(asm_path)],
            env=tc["env"], label=f"SH-4 编译 {rel}")
        run([tc["as"], "-little", "--isa=sh4", "-o", str(obj_path), str(asm_path)], env=tc["env"])
        objs.append(obj_path)

    stub_map = {soname: make_stub_so(tc, soname, syms) for soname, syms in SH4_STUBS.items()}
    stub_libs = [stub_map["libc.so.2"], stub_map["libsocket.so.2"]]
    out_so = PKG_PLUGIN / "libsportdata.so"
    run([
        tc["ld"], "-EL", "-m", "shlelf_nto", "-shared", "-e", "0",
        "-z", "defs", "-z", "now", "-z", "noexecstack", "-z", "text",
        "-Bsymbolic", "--hash-style=sysv",
        "-soname", "libsportdata.so",
        f"--version-script={ROOT / 'src/plugin/exports.map'}",
        "-o", str(out_so),
    ] + [str(o) for o in objs] + [str(s) for s in stub_libs],
        env=tc["env"], label="SH-4 链接 libsportdata.so")

    # 校验 ELF 与实车符号白名单
    run([sys.executable, str(ROOT / "tools/verify_sh4_elf.py"), "--profile", "cfw", str(out_so)],
        label="校验 SH-4 libsportdata.so ELF 与符号白名单")

    # 编译原生 HmiMain 硬盘核心引擎 libsportdata_core.so (mtp03 原生直连 + 主线程顶栏/分屏桥接)
    sd_core_dir = OUT / "build" / "sh4_sd_core"
    (sd_core_dir / "asm").mkdir(parents=True, exist_ok=True)
    # Keep the disk core under the existing SH-4 limit as ECU maps grow.
    # The version script exports sd_core_bind. Drop unreachable probe/CFW helpers.
    sd_core_cflags = cflags + ["-D__QNXNTO__", "-ffunction-sections", "-fdata-sections"]
    sd_core_units = CORE_SRCS + ["src/core/hmi_native_b0909.c", "src/plat/plat_qnx_sh4.c", "src/plugin/sd_core_main.c"]
    sd_core_objs = []
    for rel in sd_core_units:
        base = Path(rel).stem
        asm_path = sd_core_dir / "asm" / f"{base}.s"
        obj_path = sd_core_dir / "asm" / f"{base}.o"
        # The disk core has a fixed 128 KiB budget. Prefer size for PID decoding
        # and leave native HMI code, the loader and all other targets unchanged.
        flags = sd_core_cflags + (["-Os"] if rel == "src/core/telemetry.c" else [])
        run([tc["gcc"]] + flags + ["-S", str(ROOT / rel), "-o", str(asm_path)],
            env=tc["env"], label=f"SH-4(SD_CORE) 编译 {rel}")
        run([tc["as"], "-little", "--isa=sh4", "-o", str(obj_path), str(asm_path)], env=tc["env"])
        sd_core_objs.append(obj_path)
    out_sd_core = sd_core_dir / "libsportdata_core.so"
    run([
        tc["ld"], "-EL", "-m", "shlelf_nto", "-shared", "-e", "0",
        "-z", "defs", "-z", "now", "-z", "noexecstack", "-z", "text",
        "-Bsymbolic", "--hash-style=sysv",
        "--gc-sections", "-soname", "libsportdata_core.so",
        f"--version-script={ROOT / 'src/plugin/sd_core_exports.map'}",
        "-o", str(out_sd_core),
    ] + [str(o) for o in sd_core_objs] + [str(s) for s in stub_libs],
        env=tc["env"], label="SH-4 链接原生核心引擎 libsportdata_core.so")

    # 编译超薄 NOR Flash 原生插件加载层 SDPlugin.so (<= 24 KB, 仅依赖实车 libc/AppFramework/CoreFramework)
    sd_shim_dir = OUT / "build" / "sh4_sd_shim"
    (sd_shim_dir / "asm").mkdir(parents=True, exist_ok=True)
    shim_cflags = [
        f"-B{tc['bp']}", "-m4", "-ml", "-std=c99", "-Os", "-D__QNXNTO__",
        "-Wall", "-Wextra", "-Werror",
        "-fPIC", "-ffreestanding", "-fno-builtin",
        "-fno-stack-protector", "-fno-asynchronous-unwind-tables", "-fno-unwind-tables",
        "-nostdinc",
        f"-I{tc['mininc']}",
        f"-I{ROOT / 'include'}",
    ]
    shim_objs = []
    for rel in ["src/core/math_u32.c", "src/plugin/sd_plugin_shim.c"]:
        base = Path(rel).stem
        asm_path = sd_shim_dir / "asm" / f"{base}.s"
        obj_path = sd_shim_dir / "asm" / f"{base}.o"
        run([tc["gcc"]] + shim_cflags + ["-S", str(ROOT / rel), "-o", str(asm_path)],
            env=tc["env"], label=f"SH-4(SD_SHIM) 编译 {rel}")
        run([tc["as"], "-little", "--isa=sh4", "-o", str(obj_path), str(asm_path)], env=tc["env"])
        shim_objs.append(obj_path)
    out_sd_shim = sd_shim_dir / "SDPlugin.so"
    shim_stubs = [
        stub_map["libAppFramework.A.so"],
        stub_map["libCoreFramework.A.so"],
        stub_map["libc.so.2"],
    ]
    run([
        tc["ld"], "-EL", "-m", "shlelf_nto", "-shared", "-e", "0",
        "-z", "defs", "-z", "now", "-z", "noexecstack", "-z", "text",
        "-Bsymbolic", "--hash-style=sysv",
        "-soname", "SDPlugin.so",
        f"--version-script={ROOT / 'src/plugin/sd_plugin_exports.map'}",
        "-o", str(out_sd_shim),
    ] + [str(o) for o in shim_objs] + [str(s) for s in shim_stubs],
        env=tc["env"], label="SH-4 链接超薄加载层 SDPlugin.so")
    strip_tool = tc["gcc"].parent / f"{tc['target']}-strip"
    if strip_tool.exists():
        run([strip_tool, "--strip-unneeded", str(out_sd_shim)], env=tc["env"], label="裁剪 SDPlugin.so 调试符号")
        run([strip_tool, "--strip-unneeded", str(out_sd_core)], env=tc["env"], label="裁剪 libsportdata_core.so 调试符号")
    run([sys.executable, str(ROOT / "tools/verify_sh4_elf.py"), "--profile", "sd_core", str(out_sd_core)],
        label="校验 SH-4 libsportdata_core.so ELF 与符号白名单 (strip 后)")
    run([sys.executable, str(ROOT / "tools/verify_sh4_elf.py"), "--profile", "sd_shim", str(out_sd_shim)],
        label="校验 SH-4 SDPlugin.so ELF 与体积/符号白名单 (strip 后)")

    # 编译 QNX 6.3.2 SH-4 可执行只读探针 moip_probe（非 PIC ET_EXEC + 实车实证 _start）
    exec_dir = OUT / "build" / "sh4_exec"
    (exec_dir / "asm").mkdir(parents=True, exist_ok=True)
    exec_objs = []
    crt_obj = exec_dir / "qnx_crt1_sh4.o"
    run([tc["as"], "-little", "--isa=sh4", "-o", str(crt_obj), str(ROOT / "src/plat/qnx_crt1_sh4.S")],
        env=tc["env"], label="SH-4 汇编 src/plat/qnx_crt1_sh4.S")
    exec_objs.append(crt_obj)

    exec_cflags = [
        f"-B{tc['bp']}", "-m4", "-ml", "-std=c99", "-O2",
        "-Wall", "-Wextra", "-Werror",
        "-ffreestanding", "-fno-builtin",
        "-fno-stack-protector", "-fno-asynchronous-unwind-tables", "-fno-unwind-tables",
        "-nostdinc", "-DSDATA_NO_THREADS",
        f"-I{tc['mininc']}",
        f"-I{ROOT / 'include'}",
    ]
    exec_units = CORE_SRCS + ["src/plat/plat_qnx_sh4.c", "tools/moip_probe.c"]
    for rel in exec_units:
        base = Path(rel).stem
        asm_path = exec_dir / "asm" / f"{base}.s"
        obj_path = exec_dir / f"{base}.o"
        run([tc["gcc"]] + exec_cflags + ["-S", str(ROOT / rel), "-o", str(asm_path)],
            env=tc["env"], label=f"SH-4(EXEC) 编译 {rel}")
        run([tc["as"], "-little", "--isa=sh4", "-o", str(obj_path), str(asm_path)], env=tc["env"])
        exec_objs.append(obj_path)

    out_probe = exec_dir / "moip_probe"
    run([
        tc["ld"], "-EL", "-m", "shlelf_nto",
        "-dynamic-linker", "/usr/lib/ldqnx.so.2",
        "-e", "_start",
        "-z", "defs", "-z", "now", "-z", "noexecstack",
        "--hash-style=sysv",
        "-o", str(out_probe),
    ] + [str(o) for o in exec_objs] + [str(s) for s in stub_libs],
        env=tc["env"], label="SH-4 链接可执行探针 moip_probe")

    run([sys.executable, str(ROOT / "tools/verify_sh4_elf.py"), "--exec", str(out_probe)],
        label="校验 SH-4 moip_probe ELF 与符号白名单")

    # 编译 QNX 6.3.2 SH-4 可执行只读 HSFZ 探针 hsfz_probe（复用 CORE + plat_qnx_sh4 目标文件）
    hsfz_asm = exec_dir / "asm" / "hsfz_probe.s"
    hsfz_obj = exec_dir / "hsfz_probe.o"
    run([tc["gcc"]] + exec_cflags + ["-S", str(ROOT / "tools/hsfz_probe.c"), "-o", str(hsfz_asm)],
        env=tc["env"], label="SH-4(EXEC) 编译 tools/hsfz_probe.c")
    run([tc["as"], "-little", "--isa=sh4", "-o", str(hsfz_obj), str(hsfz_asm)], env=tc["env"])
    hsfz_objs = exec_objs[:-1] + [hsfz_obj]
    out_hsfz = exec_dir / "hsfz_probe"
    run([
        tc["ld"], "-EL", "-m", "shlelf_nto",
        "-dynamic-linker", "/usr/lib/ldqnx.so.2",
        "-e", "_start",
        "-z", "defs", "-z", "now", "-z", "noexecstack",
        "--hash-style=sysv",
        "-o", str(out_hsfz),
    ] + [str(o) for o in hsfz_objs] + [str(s) for s in stub_libs],
        env=tc["env"], label="SH-4 链接可执行探针 hsfz_probe")

    run([sys.executable, str(ROOT / "tools/verify_sh4_elf.py"), "--exec", str(out_hsfz)],
        label="校验 SH-4 hsfz_probe ELF 与符号白名单")

    # 编译 QNX 6.3.2 SH-4 U 盘轻量辅助工具 sdata_helper（仅依赖 libc.so.2，零 NOR/HDD 占用）
    helper_cflags = [
        f"-B{tc['bp']}", "-m4", "-ml", "-std=c99", "-Os", "-D__QNXNTO__",
        "-Wall", "-Wextra", "-Werror",
        "-ffreestanding", "-fno-builtin",
        "-fno-stack-protector", "-fno-asynchronous-unwind-tables", "-fno-unwind-tables",
        "-nostdinc",
        f"-I{tc['mininc']}",
    ]
    helper_asm = exec_dir / "asm" / "sdata_helper.s"
    helper_obj = exec_dir / "sdata_helper.o"
    run([tc["gcc"]] + helper_cflags + ["-S", str(ROOT / "tools/sdata_helper.c"), "-o", str(helper_asm)],
        env=tc["env"], label="SH-4(HELPER) 编译 tools/sdata_helper.c")
    run([tc["as"], "-little", "--isa=sh4", "-o", str(helper_obj), str(helper_asm)], env=tc["env"])
    out_helper = exec_dir / "sdata_helper"
    run([
        tc["ld"], "-EL", "-m", "shlelf_nto",
        "-dynamic-linker", "/usr/lib/ldqnx.so.2",
        "-e", "_start",
        "-z", "defs", "-z", "now", "-z", "noexecstack",
        "--hash-style=sysv",
        "-o", str(out_helper),
        str(crt_obj), str(helper_obj), str(stub_map["libc.so.2"]),
    ], env=tc["env"], label="SH-4 链接轻量辅助工具 sdata_helper")
    if strip_tool.exists():
        run([strip_tool, "--strip-unneeded", str(out_helper)], env=tc["env"], label="裁剪 sdata_helper 调试符号")
    run([sys.executable, str(ROOT / "tools/verify_sh4_elf.py"), "--profile", "helper", str(out_helper)],
        label="校验 SH-4 sdata_helper ELF 与体积/符号白名单")

    # 复制包元数据（绝不复制 stubs！）
    shutil.copy2(ROOT / "package/sport-data/plugin.ini", PKG_PLUGIN / "plugin.ini")
    shutil.copy2(ROOT / "package/sport-data/pid_map.ini.example", PKG_PLUGIN / "pid_map.ini.example")
    return [out_so, out_sd_shim, out_sd_core, out_probe, out_hsfz, out_helper, PKG_PLUGIN / "plugin.ini", PKG_PLUGIN / "pid_map.ini.example"]


def write_receipt(artifacts, filename: str = "receipt.txt"):
    lines = ["=== BMW CIC Sport Data Build Receipt ==="]
    for p in artifacts:
        if p.exists():
            lines.append(f"{sha256_file(p)}  {p.stat().st_size:8d}  {p.relative_to(ROOT)}")
    receipt = OUT / filename
    receipt.write_text("\n".join(lines) + "\n")
    print(f"==> 已写入构建清单: {receipt}")
    print("\n".join(lines))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--all", action="store_true")
    ap.add_argument("--host", action="store_true")
    ap.add_argument("--sh4", action="store_true")
    ap.add_argument("--qnx-root", default=None, help="Path to SH-4 QNX 6.3.0/6.3.2 toolchain root")
    args = ap.parse_args()
    do_host = args.host or args.all or (not args.host and not args.sh4)
    do_sh4 = args.sh4 or args.all or (not args.host and not args.sh4)

    artifacts = []
    if do_host:
        artifacts.extend(build_and_test_host())
    if do_sh4:
        artifacts.extend(build_and_verify_sh4(args.qnx_root))

    # 生成完整即插即用手套箱 U 盘只读探针包（含 QNX 6.3.2 SH-4 moip_probe）与通用安装/卸载/提取包
    usb_probe = OUT / "usb" / "E92-MOIP-Probe-USB"
    sh4_probe_bin = OUT / "build" / "sh4_exec" / "moip_probe"
    if do_sh4 and sh4_probe_bin.exists():
        run([sys.executable, str(ROOT / "tools/make_probe_usb.py"),
             "--out", str(usb_probe), "--probe-bin", str(sh4_probe_bin)],
            label="生成即插即用手套箱 U 盘只读探针包 (含 SH-4 moip_probe)")
        run([sys.executable, str(ROOT / "tools/make_install_usb.py")],
            label="生成全系 BMW CIC 通用安装/卸载 U 盘包")
        artifacts.extend([
            usb_probe / "copie_scr.sh",
            usb_probe / "E92_MOIP_PROBE" / "moip_probe",
            OUT / "BMW-CIC-SportData-Install.zip",
            OUT / "BMW-CIC-SportData-Uninstall.zip",
        ])

    if do_sh4:
        run([sys.executable, str(ROOT / "tools/make_dump_hmimain_usb.py")],
            label="生成只读 HmiMain 提取 U 盘包")
        usb_check = OUT / "usb" / "E92-MOIP-Check-USB"
        run([sys.executable, str(ROOT / "tools/make_probe_usb.py"), "--out", str(usb_check)],
            label="生成免编译纯脚本检查 U 盘包")
        run([sys.executable, str(ROOT / "tools/pack_win_qnx_kit.py")],
            label="打包 Windows QNX 6.3.0 一键编译工具包")
        artifacts.extend([
            OUT / "BMW-CIC-Dump-HmiMain-USB.zip",
            usb_check / "copie_scr.sh",
            OUT / "E92-MOIP-Probe-QNX630-WinKit.zip",
        ])
        write_receipt(artifacts, "receipt.txt")
    else:
        write_receipt(artifacts, "receipt_host.txt")


if __name__ == "__main__":
    main()
