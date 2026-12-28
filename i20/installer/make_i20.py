#!/usr/bin/env python3
"""Build matched, role-specific test and rollback drives for the #20 unit."""
from pathlib import Path
import argparse
import hashlib
import os
import re
import subprocess
import sys
import zipfile
import zlib

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parent
REPO = ROOT.parents[1] if (ROOT.parents[1]/'tools/sdata_helper.c').is_file() else ROOT.parent/'core'
sys.path.insert(0, str(REPO / 'tools'))
import build
from encdec_sh import transform
from verify_sh4_elf import verify

BUILD = ROOT / 'build'
OUT = ROOT / 'out'
CORE = 'libsportdata_core.so'
VERSION = 'v1.1.11-I20T1'
REF = Path(os.environ['I20_REFERENCE']) if os.environ.get('I20_REFERENCE') else None
IDS = {'OLD': '0001f7d0f73c4b4a', 'SHIM': '00003fe4562b21ea',
       'XML': '000009838b8d78f6', 'MANIFEST': '00000219c6060131'}
REFERENCE = {
    'OLD': (CORE, 'e73956295e83ff0442f0b32df02cb77e07db74f7ad8565c90a32a1268e5dbf4c'),
    'SHIM': ('SDPlugin.so', '860d913b80f42dedac915403db3968d0bd4054d2871441f24587bfe02f35abbe'),
    'XML': ('SDPlugin.xml', 'e3b31e5d6194b3d2d8f8297367df8113a524b23c3e83dc75f49a82f4baba3675'),
    'MANIFEST': ('SDPlugin.manifest', '93a508f7a35e0bdafcc7dd982d1af4c08f8b578abfb8135880aad1f69e87cb7e'),
}


def fingerprint(data):
    return '%08x%08x' % (len(data), zlib.crc32(data))


def reference():
    if REF is None:
        return dict(IDS)
    ids = {}
    with zipfile.ZipFile(REF) as z:
        for role, (name, digest) in REFERENCE.items():
            data = z.read('SDATA/' + name)
            if hashlib.sha256(data).hexdigest() != digest:
                raise SystemExit('Wrong reference build: ' + name)
            ids[role] = fingerprint(data)
    if ids != IDS:
        raise SystemExit('Reference ID mismatch')
    return ids


def make_helper(qnx_root):
    BUILD.mkdir(exist_ok=True)
    tc = build.find_qnx_toolchain(qnx_root)
    # Never touch repo/out or add extra runtime imports.
    build.STUBS_DIR = BUILD / 'stubs'
    stub = build.make_stub_so(tc, 'libc.so.2', build.SH4_STUBS['libc.so.2'])
    flags = [f"-B{tc['bp']}", '-m4', '-ml', '-std=c99', '-Os', '-D__QNXNTO__',
             '-Wall', '-Wextra', '-Werror', '-ffreestanding', '-fno-builtin',
             '-fno-stack-protector', '-fno-asynchronous-unwind-tables', '-fno-unwind-tables',
             '-nostdinc', '-I', REPO/'tools', f"-I{tc['mininc']}"]
    asm = BUILD / 'helper.s'
    obj = BUILD / 'helper.o'
    crt = BUILD / 'crt.o'
    helper = BUILD / 'sdata_helper'
    for args in ([tc['gcc'], *flags, '-S', ROOT / 'i20_helper.c', '-o', asm],
                 [tc['as'], '-little', '--isa=sh4', '-o', obj, asm],
                 [tc['as'], '-little', '--isa=sh4', '-o', crt, REPO / 'src/plat/qnx_crt1_sh4.S'],
                 [tc['ld'], '-EL', '-m', 'shlelf_nto', '-dynamic-linker', '/usr/lib/ldqnx.so.2',
                  '-e', '_start', '-z', 'defs', '-z', 'now', '-z', 'noexecstack',
                  '--hash-style=sysv', '-o', helper, crt, obj, stub],
                 [tc['gcc'].parent / (tc['target'] + '-strip'), '--strip-unneeded', helper]):
        build.run(args, env=tc['env'])
    verify(helper, 'helper')
    return helper


def render(name, fields):
    text = (ROOT / name).read_text()
    for key, value in fields.items():
        text = text.replace('@' + key + '@', value)
    if re.search(r'@[A-Z]+@', text):
        raise ValueError('Unresolved field in ' + name)
    subprocess.run(['ksh', '-n'], input=text.encode(), check=True)
    return text.encode()


def files(core_data, helper_data, role):
    ids = reference()
    ids['CORE'] = fingerprint(core_data)
    if ids['CORE'] == ids['OLD']:
        raise ValueError('Identical new and reference cores')
    ids.update(ROLE=role, OTHER={'I20TEST': 'I20BACK', 'I20BACK': 'I20TEST'}[role])
    plain = render('entry.ksh', ids)
    entry = transform(plain)
    if transform(entry) != plain:
        raise ValueError('Entry round trip')
    result = {'copie_scr.sh': entry, role+'/sdata_helper': helper_data,
              role+'/install.sh': render('install.ksh', ids),
              role+'/LICENSE': (REPO/'LICENSE').read_bytes(),
              role+'/README.txt': (ROOT/(role+'.txt')).read_bytes()}
    if role == 'I20TEST':
        result[role+'/'+CORE] = core_data
    return result


def package(core_path, helper):
    verify(core_path, 'sd_core')
    core = core_path.read_bytes()
    if not 102400 <= len(core) <= 131072 or VERSION.encode() not in core:
        raise SystemExit('Expected the tagged #20 compatibility build only')
    OUT.mkdir(exist_ok=True)
    sums = []
    for role, label in [('I20TEST', 'Test'), ('I20BACK', 'Rollback')]:
        items = files(core, helper.read_bytes(), role)
        archive = OUT/f'BMW-CIC-SportData-B1003-{VERSION}-{label}.zip'
        with zipfile.ZipFile(archive, 'w') as z:
            for name, data in items.items():
                z.writestr(zipfile.ZipInfo(name), data, compress_type=zipfile.ZIP_DEFLATED)
        with zipfile.ZipFile(archive) as z:
            if z.testzip() or set(z.namelist()) != set(items) or any(z.read(n) != d for n,d in items.items()):
                raise ValueError('ZIP verification failed')
        sums.append(hashlib.sha256(archive.read_bytes()).hexdigest() + '  ' + archive.name)
    (OUT/'SHA256SUMS.txt').write_text('\n'.join(sums)+'\n')
    print('\n'.join(sums))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--qnx-root')
    p.add_argument('--helper-only', action='store_true')
    p.add_argument('--core', type=Path, default=REPO/'out/build/sh4_sd_core'/CORE)
    opts = p.parse_args()
    helper = make_helper(opts.qnx_root)
    if not opts.helper_only:
        package(opts.core, helper)
