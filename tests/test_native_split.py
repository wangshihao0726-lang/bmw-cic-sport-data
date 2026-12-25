#!/usr/bin/env python3
"""Replay native split-screen callbacks offline, without a QNX runtime or a car."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
BUILDS = ('B0909', 'B1009', 'B1203', 'B1203_B105')


def bridge(source):
    """Compile the production GUI code against a mock list/controller ABI."""
    def part(start, end):
        pos = source.index(start)
        return source[pos:source.index(end, pos)]

    fields = part('    enum split_phase    split_phase;', '    /* 原生 CDS/Proxy')
    layout = part('/* Layouts verified', '/* HMI GUI 主线程 500ms 回调内')
    table = part('    static const split_layout_t layouts[]', '    unsigned i;')
    layout = layout.replace(table, '').replace('static const split_layout_t *split_layout(',
                                               table + 'static const split_layout_t *split_layout(')
    for build in BUILDS:
        for field, func in [('ZTV_CHMILIST', 'factory'), ('FN_LIST_SET_TEXT', 'stock'),
                            ('FN_LIST_FIND_CMD', 'find')]:
            layout = layout.replace(f'SDATA_{build}_{field}', '(uintptr_t)' + func)
    for addr in ['086d0588', '0883d8a4', '088ff3f8', '088ff6bc']:
        layout = layout.replace('0x' + addr + 'u', '(uintptr_t)tree')
    for addr in ['086cfde8', '0883d14c', '088febd4', '088fee98']:
        layout = layout.replace('0x' + addr + 'u', '(uintptr_t)lock_state')
    core = part('static void split_trace(const char *msg);', '/* HMI GUI 主线程 500ms 周期回调 */')
    for forbidden in ('list_lock_acquire', 'list_lock_release', 'set_hmi_label_utf8',
                      'trigger_event', 'showSplitscreenSelection', 'find_split_title_label'):
        if forbidden in core:
            raise AssertionError(f'Unexpected call in split path: {forbidden}')
    # Host vtables have two pointer-sized header entries. Controller and model
    # addresses are identity tokens, never dereferenced as native functions.
    core = core.replace('g_nat.ztv_chmilist + 8u', 'g_nat.ztv_chmilist + 2*sizeof(void*)')
    core = core.replace('((bc2_units_fn)g_nat.fn_bc2_units)', 'refresh')
    setter = part('void sdata_native_set_lang(int lang)', 'int sdata_native_get_status(void)')
    return fields, layout + core + setter


def replay(root, sanitize=False):
    state, code = bridge((root / 'src/core/hmi_native_b0909.c').read_text(encoding='utf-8'))
    args = [os.environ.get('CC', 'cc'), '-O2', '-std=c99', '-pthread', '-Wall', '-Wextra',
            '-Werror', '-Iinclude', '-Isrc/core']
    if sanitize:
        # The mock retains the original 32-bit controller offsets on a 64-bit host.
        args += ['-fsanitize=address,undefined', '-fno-sanitize=alignment',
                 '-fno-sanitize-recover=all', '-fno-omit-frame-pointer']
    with tempfile.TemporaryDirectory(prefix='split-') as temp:
        tmp = Path(temp)
        (tmp / 'split_state.inc').write_text(state, encoding='utf-8')
        (tmp / 'split_bridge.inc').write_text(code, encoding='utf-8')
        exe = tmp / 'check'
        subprocess.run(args + ['-I', str(tmp), 'src/core/math_u32.c',
                               str(HERE / 'native_split_fixture.c'), '-o', str(exe)],
                       cwd=root, check=True)
        subprocess.run([str(exe)], cwd=tmp, check=True, timeout=30)


class NativeSplitTest(unittest.TestCase):
    def test_native_split(self):
        replay(ROOT)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--src', type=Path, default=ROOT)
    parser.add_argument('--san', action='store_true')
    options = parser.parse_args()
    replay(options.src.resolve(), options.san)
