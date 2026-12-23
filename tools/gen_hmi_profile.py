#!/usr/bin/env python3
"""Offline BMW CIC HmiMain analyzer & hmi_profile.ini generator.

Pure Python 3 stdlib (no objdump / external deps required; works on macOS, Linux, Windows).
Directly parses ELF32-LE PT_LOAD + PT_DYNAMIC headers (works on stripped HmiMain binaries
and raw 128 MB fs0.img dumps), extracts all 11 fingerprint symbols, 3 vtable slots, and
12 unexported internal functions via deterministic SH-4 GOT/bsrf/bsr call-graph, vtable
layout, and opcode/epilogue symmetry verification.

Usage:
  python3 tools/gen_hmi_profile.py <HmiMain|fs0.img> -o profiles/hmi_profiles/MY_FW.ini
  python3 tools/gen_hmi_profile.py <HmiMain|fs0.img> -o out.ini --verify-b0909
"""
import argparse
import hashlib
import re
import struct
import sys
from pathlib import Path

B0909_REF = {
    "sym_active_statusbar": 0x08c4e9d4,
    "sym_time_ampm_lbl":    0x08d03600,
    "sym_navi_ampm_lbl":    0x08d03620,
    "sym_ctrl_dir":         0x08d013d0,
    "ztv_cgfxlabel":        0x08c586ec,
    "ztv_chmilist":         0x08c23a6c,
    "ztv_bc2_ctrl":         0x08c00544,
    "ztv_splitscreen_ctrl": 0x08c42c18,
    "ztv_local_conn":       0x08bea754,
    "ztv_local_msgr":       0x08bea7e0,
    "ztv_chmitimer":        0x08c7b76c,
    "fn_cgfxlabel_settext": 0x0881d034,
    "fn_list_set_text":     0x086ca6a0,
    "fn_list_find_cmd":     0x086cb8c8,
    "fn_hmistr_ctor":       0x08182040,
    "fn_hmistr_reserve":    0x0842521c,
    "fn_hmistr_commit":     0x08a04080,
    "fn_hmistr_isempty":    0x081f14a4,
    "fn_hmistr_dtor":       0x0818206c,
    "fn_bar_repos_time":    0x087c52a4,
    "fn_bar_trigger_upd":   0x087c50d0,
    "fn_timer_set":         0x0874ddbc,
    "fn_timer_kill":        0x0874dd8c,
    "fn_astr_ctor":         0x0818e004,
    "fn_astr_dtor":         0x08181fe8,
    "fn_ctrldir_find":      0x08716474,
}

B1203_REF = {
    "ztv_statusbar_ctrl":     0x091f5844,
    "ztv_statusbar_normal":   0x09203894,
    "ztv_statusbar_map":      0x09203a90,
    "sym_ctrl_dir":           0x092f43c8,
    "ztv_cgfxlabel":          0x0921004c,
    "ztv_chmilist":           0x091ccfa4,
    "ztv_bc2_ctrl":           0x091a99fc,
    "ztv_splitscreen_ctrl":   0x091f52a8,
    "ztv_local_conn":         0x09248c44,
    "ztv_gen_msgr":           0x0925b1fc,
    "ztv_chmitimer":          0x0923f888,
    "ztv_comm_adapter":       0x09248db4,
    "fn_hmistr_ctor":         0x081fba78,
    "fn_hmistr_dtor":         0x081fb5b0,
    "fn_hmistr_isempty":      0x08286570,
    "fn_hmistr_assign_utf16": 0x08200cb4,
    "fn_astr_ctor":           0x081f6008,
    "fn_astr_dtor":           0x081fb558,
    "fn_ctrldir_find":        0x089686b8,
    "fn_timer_set":           0x0822338c,
    "fn_timer_kill":          0x08249294,
    "fn_bar_normal_upd_time": 0x08a64a34,
    "fn_bar_map_upd_time":    0x08a687cc,
    "fn_bar_trigger_upd":     0x08ad070c,
    "fn_listlock_ctor":       0x0822a540,
    "fn_listlock_dtor":       0x081f65a4,
    "fn_listcell_ctor":       0x08905970,
    "fn_listcell_dtor":       0x08905c84,
    "fn_list_set_text":       0x088f88cc,
    "fn_list_find_cmd":       0x088f9cb0,
    "ztv_cgfxlabel_words":    23,
    "ztv_bar_normal_words":   32,
    "ztv_bar_map_words":      31,
    "off_adapter_msgr":       180,
    "off_pu_timer":           564,
    "off_sbctrl_norm":        56,
    "off_sbctrl_map":         60,
    "off_sbctrl_active":      72,
    "off_sc_optlist":         60,
    "off_bc2_list":           76,
}

# Strict default vtable sizes verified on CIC.C0D / B0909 (fail-closed if layout changes)
EXPECTED_VTABLE_WORDS = {
    "_ZTV9CGfxLabel":                   43,
    "_ZTV8CHmiList":                    129,
    "_ZTV28CVehBoardComputer2Controller": 18,
    "_ZTV22CSplitscreenController":     24,
}

B1203_REQUIRED_SYMS = [
    "_ZTV23CHmiStatusbarController",
    "_ZTV22CPeerL6StatusbarNormal",
    "_ZTV19CPeerL6StatusbarMap",
    "_ZN18CHmiControllerBase22m_pControllerDirectoryE",
    "_ZTV9CGfxLabel",
    "_ZTV8CHmiList",
    "_ZTV28CVehBoardComputer2Controller",
    "_ZTV22CSplitscreenController",
    "_ZTV24CLocalPluginAppConnector",
    "_ZTV16CHmiGenMessenger",
    "_ZTV9CHmiTimer",
    "_ZTV17CLocalCommAdapter",
]

EXPECTED_B1203_VTABLE_WORDS = {
    "_ZTV9CGfxLabel":                   23,
    "_ZTV8CHmiList":                    (120, 127),  # B1203=120w, B1009=127w (first 75 slots identical)
    "_ZTV28CVehBoardComputer2Controller": 20,
    "_ZTV22CSplitscreenController":     26,
    "_ZTV23CHmiStatusbarController":    20,
}

# Callee-saved push/pop opcode maps for SH-4 GCC prologues/epilogues
GPR_PUSH_TO_REG = {0x2f06 | (r << 4): r for r in range(8, 15)}   # mov.l r8..r14, @-r15
GPR_REG_TO_POP  = {r: (0x60f6 | (r << 8)) for r in range(8, 15)} # mov.l @r15+, r8..r14
FPR_PUSH_TO_REG = {0xff0b | (r << 4): r for r in range(12, 16)}  # fmov.s fr12..fr15, @-r15
FPR_REG_TO_POP  = {r: (0xf0f9 | (r << 8)) for r in range(12, 16)}# fmov.s @r15+, fr12..fr15


def _sh4_clobbered_gpr(w: int):
    """Return the GPR index (0..15) written by a 16-bit SH-4 instruction, or None."""
    top = (w >> 12) & 0xf
    n = (w >> 8) & 0xf
    lo = w & 0xf
    if top in (0x5, 0x6, 0x7, 0x9, 0xd, 0xe):
        return n
    if top == 0x3:
        # add/sub/addc/subc/addv/subv/div1 (exclude cmp 0,2,3,6,7)
        if lo in (0x4, 0x8, 0xa, 0xb, 0xc, 0xe, 0xf):
            return n
    elif top == 0x2:
        # and/xor/or/xtrct (exclude mov.b/w/l store, tst, muls/mulu)
        if lo in (0x9, 0xa, 0xb, 0xd):
            return n
    elif top == 0x0:
        # mov.b/w/l @(r0,rm), rn (c,d,e), stc/sts/movt
        if lo in (0x2, 0xa, 0xc, 0xd, 0xe) or (w & 0xf0ff) == 0x0029:
            return n
    elif top == 0x4:
        # shifts/rotates/dt (exclude jsr 4n0b, jmp 4n2b, sts.l/stc.l @-r15, cmp/pl/pz, lds/ldc)
        op8 = w & 0xff
        if op8 in (0x00, 0x01, 0x04, 0x05, 0x08, 0x09, 0x10, 0x18, 0x19, 0x20, 0x21, 0x24, 0x25, 0x28, 0x29):
            return n
    elif top == 0x8:
        # mov.b/w @(disp, rm), r0
        if n in (0x4, 0x5):
            return 0
    elif top == 0xc:
        # mov/mova/and/xor/or immediate targeting r0
        if n in (0x4, 0x5, 0x6, 0x7, 0x9, 0xa, 0xb):
            return 0
    return None


class HmiElf:
    @staticmethod
    def _extract_embedded_hmimain(raw: bytes) -> bytes:
        markers = [
            b"_ZN16CPeerL6StatusBar16m_activStatusBarE",
            b"_ZN18CHmiControllerBase22m_pControllerDirectoryE",
        ]
        mpos = -1
        for marker in markers:
            pos = raw.find(marker)
            if pos >= 0:
                mpos = pos
                break
        if mpos < 0:
            raise SystemExit("ERROR: Input is neither a valid ELF nor a CIC fs0.img containing HmiMain")
        search_start = max(0, mpos - 0x400000)
        cand = mpos
        while True:
            cand = raw.rfind(b"\x7fELF", search_start, cand)
            if cand < 0:
                break
            if cand + 52 > len(raw):
                continue
            if raw[cand + 4] != 1 or raw[cand + 5] != 1:
                continue
            _etype, emach = struct.unpack_from("<HH", raw, cand + 16)
            if emach != 42:
                continue
            phoff = struct.unpack_from("<I", raw, cand + 28)[0]
            phentsz, phnum = struct.unpack_from("<HH", raw, cand + 42)
            if phentsz < 32 or phnum == 0 or cand + phoff + phnum * phentsz > len(raw):
                continue
            has_dyn = False
            has_exec_load = False
            max_end = 0
            valid = True
            for i in range(phnum):
                pt, poff, _pv, _pp, pfs, _pms, pf, _pa = struct.unpack_from(
                    "<8I", raw, cand + phoff + i * phentsz
                )
                if pt == 2:
                    has_dyn = True
                if pt == 1:
                    if poff + pfs > len(raw) - cand:
                        valid = False
                        break
                    if (pf & 1) and pfs > 0:
                        has_exec_load = True
                    if poff + pfs > max_end:
                        max_end = poff + pfs
            if valid and has_dyn and has_exec_load and max_end > 0x100000:
                print(f"INFO: extracted embedded HmiMain from fs0 image @ offset 0x{cand:x} ({max_end} bytes)")
                return raw[cand:cand + max_end]
        raise SystemExit("ERROR: Could not locate valid SH-4 HmiMain ELF header inside image")

    def __init__(self, path: Path):
        self.path = path
        raw = path.read_bytes()
        if len(raw) < 52:
            raise SystemExit(f"ERROR: File too small: {path}")
        self.extracted_from_fs0 = False
        if raw[:4] != b"\x7fELF":
            raw = self._extract_embedded_hmimain(raw)
            self.extracted_from_fs0 = True
        self.data = raw
        if self.data[4] != 1 or self.data[5] != 1:
            raise SystemExit("ERROR: Expected ELF32 little-endian binary")
        _e_type, e_machine = struct.unpack_from("<HH", self.data, 16)
        if e_machine != 42:
            raise SystemExit(f"ERROR: Expected EM_SH (42), got {e_machine}")
        self.sha256 = hashlib.sha256(self.data).hexdigest()

        e_phoff = struct.unpack_from("<I", self.data, 28)[0]
        e_phentsize, e_phnum = struct.unpack_from("<HH", self.data, 42)
        if e_phentsize < 32 or e_phnum == 0 or e_phoff + e_phnum * e_phentsize > len(self.data):
            raise SystemExit("ERROR: Corrupt ELF program header table")

        self.loads = []
        dyn_ph = None
        for i in range(e_phnum):
            pt, poff, pvaddr, _ppaddr, pfilesz, pmemsz, pflags, _palign = struct.unpack_from(
                "<8I", self.data, e_phoff + i * e_phentsize
            )
            if pt == 1:
                if poff + pfilesz > len(self.data):
                    raise SystemExit(f"ERROR: PT_LOAD[{i}] exceeds file size")
                self.loads.append((pvaddr, poff, pfilesz, pmemsz, pflags))
            elif pt == 2:
                if poff + pfilesz > len(self.data):
                    raise SystemExit("ERROR: PT_DYNAMIC exceeds file size")
                dyn_ph = (poff, pfilesz)
        if not self.loads or dyn_ph is None:
            raise SystemExit("ERROR: Missing PT_LOAD or PT_DYNAMIC segment")

        # Require an explicit executable (PF_X = 0x1) PT_LOAD segment for .text/.rodata
        exec_loads = [seg for seg in self.loads if (seg[4] & 1) != 0 and seg[2] > 0]
        if not exec_loads:
            raise SystemExit("ERROR: Missing executable (PF_X) PT_LOAD segment")
        self.text_va, self.text_off, self.text_sz, _, _ = max(exec_loads, key=lambda s: s[2])
        self.text = self.data[self.text_off:self.text_off + self.text_sz]

        self.dt = {}
        for off in range(dyn_ph[0], dyn_ph[0] + dyn_ph[1] - 7, 8):
            tag, val = struct.unpack_from("<II", self.data, off)
            if tag == 0:
                break
            self.dt[tag] = val

        for req in (3, 4, 5, 6):
            if req not in self.dt:
                raise SystemExit(f"ERROR: Missing required DT tag {req} in PT_DYNAMIC")
        self.got_va = self.dt[3]
        hash_off = self._need_v2off(self.dt[4], "DT_HASH", 8)
        _nbucket, self.nchain = struct.unpack_from("<II", self.data, hash_off)
        self.syment = self.dt.get(11, 16)
        if self.syment < 16 or self.nchain == 0:
            raise SystemExit(f"ERROR: Invalid dynamic symbol table (syment={self.syment}, nchain={self.nchain})")
        self.sym_off0 = self._need_v2off(self.dt[6], "DT_SYMTAB", self.nchain * self.syment)
        self.str_off0 = self._need_v2off(self.dt[5], "DT_STRTAB", 1)

        self.syms_list = []
        self.sym_by_name = {}
        self.sym_by_val = {}
        for idx in range(self.nchain):
            st_name, st_val, st_sz, st_info, _st_oth, _st_shndx = struct.unpack_from(
                "<IIIBBH", self.data, self.sym_off0 + idx * self.syment
            )
            nm = self._sname(st_name)
            self.syms_list.append((nm, st_val, st_sz, st_info))
            if st_val != 0 and nm:
                self.sym_by_name[nm] = (st_val, st_sz, st_info)
                self.sym_by_val.setdefault(st_val, []).append(nm)

        self.sym_to_got_offs = {}
        if 7 in self.dt and 8 in self.dt:
            relasz = self.dt[8]
            relaent = self.dt.get(9, 12)
            if relaent < 12:
                raise SystemExit(f"ERROR: Invalid DT_RELAENT={relaent}")
            ro = self._need_v2off(self.dt[7], "DT_RELA", relasz)
            for off in range(ro, ro + relasz - relaent + 1, relaent):
                r_off, r_info, _r_add = struct.unpack_from("<IIi", self.data, off)
                r_sym = r_info >> 8
                if 0 < r_sym < len(self.syms_list):
                    nm = self.syms_list[r_sym][0]
                    goff = r_off - self.got_va
                    self.sym_to_got_offs.setdefault(nm, []).append(goff)

    def _need_v2off(self, va: int, label: str, min_bytes: int) -> int:
        off = self.v2off(va)
        if off is None or off + min_bytes > len(self.data):
            raise SystemExit(f"ERROR: {label} VA 0x{va:08x} is unmapped or truncated in ELF")
        return off

    def _sname(self, off: int) -> str:
        s = self.str_off0 + off
        if s < 0 or s >= len(self.data):
            return ""
        e = self.data.find(b"\0", s)
        if e < 0:
            return ""
        return self.data[s:e].decode("latin1", errors="replace")

    def v2off(self, va: int):
        for pv, po, pfs, _, _ in self.loads:
            if pv <= va < pv + pfs:
                return po + (va - pv)
        return None

    def is_text(self, va: int) -> bool:
        return self.text_va <= va < self.text_va + self.text_sz

    def ru16(self, va: int) -> int:
        o = va - self.text_va
        return struct.unpack_from("<H", self.text, o)[0]

    def ru32(self, va: int) -> int:
        o = self.v2off(va)
        if o is None or o + 4 > len(self.data):
            raise SystemExit(f"ERROR: Virtual address not mapped: 0x{va:08x}")
        return struct.unpack_from("<I", self.data, o)[0]

    def ri32_text(self, va: int) -> int:
        return struct.unpack_from("<i", self.text, va - self.text_va)[0]

    def ri16_text(self, va: int) -> int:
        return struct.unpack_from("<h", self.text, va - self.text_va)[0]

    def extract_build_str(self) -> str:
        m = re.search(rb"CIC_L6_[0-9A-Za-z_]*Release [^\x00]{8,160}", self.data)
        if m:
            raw = m.group(0).decode("ascii", errors="ignore").strip()
            if len(raw) >= 8:
                return raw
        idx = self.data.find(b"CIC_L6_Release ")
        if idx < 0:
            idx = self.data.find(b"CIC_")
        if idx >= 0:
            end = self.data.find(b"\0", idx, idx + 128)
            if end > idx:
                raw = self.data[idx:end].decode("ascii", errors="ignore").strip()
                if len(raw) >= 8:
                    return raw
        return "UNKNOWN_CIC_BUILD"

    def _collect_epilogue_pops(self, pr_push_va: int, min_end_va: int, max_scan: int = 4096):
        """Scan forward from `sts.l pr, @-r15` to locate matching `rts` epilogue pop opcodes."""
        end_lim = min(self.text_va + self.text_sz - 2, max(min_end_va + 256, pr_push_va + max_scan))
        max_reach = min_end_va
        pc = pr_push_va + 2
        epilogues = []
        while pc < end_lim:
            w = self.ru16(pc)
            # Track intra-function forward branches so early returns do not terminate scan prematurely
            if (w & 0xff00) in (0x8900, 0x8b00, 0x8d00, 0x8f00):
                disp = w & 0xff
                if disp & 0x80:
                    disp -= 0x100
                tgt = pc + 4 + disp * 2
                if pr_push_va < tgt < end_lim:
                    if tgt > max_reach:
                        max_reach = tgt
            elif (w & 0xf000) == 0xa000:
                disp = w & 0xfff
                if disp & 0x800:
                    disp -= 0x1000
                tgt = pc + 4 + disp * 2
                if pr_push_va < tgt < end_lim:
                    if tgt > max_reach:
                        max_reach = tgt
            elif w == 0x000b and pc > pr_push_va + 4:  # rts
                win_lo = max(pr_push_va + 2, pc - 32)
                win_hi = min(self.text_va + self.text_sz - 2, pc + 2)
                pops = set()
                for q in range(win_lo, win_hi + 2, 2):
                    pops.add(self.ru16(q))
                if 0x4f26 in pops:  # lds.l @r15+, pr
                    epilogues.append((pc + 4, pops))
                if pc >= max_reach:
                    break
            pc += 2
        return epilogues

    def find_func_start(self, pc: int, max_back: int = 8192):
        """Locate 4-byte-aligned SH-4 function entry with strict prologue & epilogue symmetry checks."""
        lo = max(self.text_va, pc - max_back)
        for a in range(pc & ~1, lo - 2, -2):
            if self.ru16(a) != 0x4f22:  # sts.l pr, @-r15
                continue
            # Walk backward over strictly ordered callee-saved pushes:
            # Forward order is r8..r14 (ascending), then fr12..fr15 (ascending), then sts.l pr.
            # So backward walk sees fr15..fr12 (descending), then r14..r8 (descending).
            s = a
            fpr_pushes = []
            gpr_pushes = []
            last_fpr = 16
            while s - 2 >= self.text_va:
                pw = self.ru16(s - 2)
                if pw in FPR_PUSH_TO_REG and FPR_PUSH_TO_REG[pw] < last_fpr:
                    last_fpr = FPR_PUSH_TO_REG[pw]
                    fpr_pushes.append((s - 2, last_fpr))
                    s -= 2
                else:
                    break
            last_gpr = 15
            while s - 2 >= self.text_va:
                pw = self.ru16(s - 2)
                if pw in GPR_PUSH_TO_REG and GPR_PUSH_TO_REG[pw] < last_gpr:
                    last_gpr = GPR_PUSH_TO_REG[pw]
                    gpr_pushes.append((s - 2, last_gpr))
                    s -= 2
                else:
                    break

            epilogues = self._collect_epilogue_pops(a, pc)
            if not epilogues:
                continue

            # Strip any outermost false-positive push (e.g. previous literal pool word 0xfffb/0x2f?6)
            # that lacks a symmetric pop in every candidate epilogue.
            union_pops = set()
            for _, pops in epilogues:
                union_pops.update(pops)

            # Build full chain from outermost to innermost
            chain = [(addr, "gpr", r) for addr, r in reversed(gpr_pushes)] + \
                    [(addr, "fpr", r) for addr, r in reversed(fpr_pushes)]
            start_idx = 0
            while start_idx < len(chain):
                _addr, kind, reg = chain[start_idx]
                pop_op = GPR_REG_TO_POP[reg] if kind == "gpr" else FPR_REG_TO_POP[reg]
                if pop_op not in union_pops:
                    start_idx += 1
                else:
                    break
            kept = chain[start_idx:]
            cand_start = kept[0][0] if kept else a

            # Every remaining pushed register must have a symmetric pop in at least one epilogue
            # and the final function entry must be 4-byte aligned on SH-4.
            req_pops = {GPR_REG_TO_POP[r] if k == "gpr" else FPR_REG_TO_POP[r] for _, k, r in kept}
            if not any(req_pops.issubset(pops) for _, pops in epilogues):
                continue
            if (cand_start & 3) != 0:
                continue
            return cand_start
        return None

    def find_func_end(self, func_va: int, max_len: int = 1024) -> int:
        """Find function end accounting for intra-function forward branches past early `rts`."""
        end_lim = min(self.text_va + self.text_sz - 2, func_va + max_len)
        max_reach = func_va
        pc = func_va
        while pc < end_lim:
            w = self.ru16(pc)
            if (w & 0xff00) in (0x8900, 0x8b00, 0x8d00, 0x8f00):
                disp = w & 0xff
                if disp & 0x80:
                    disp -= 0x100
                tgt = pc + 4 + disp * 2
                if func_va < tgt < end_lim and tgt > max_reach:
                    max_reach = tgt
            elif (w & 0xf000) == 0xa000:
                disp = w & 0xfff
                if disp & 0x800:
                    disp -= 0x1000
                tgt = pc + 4 + disp * 2
                if func_va < tgt < end_lim and tgt > max_reach:
                    max_reach = tgt
            elif w == 0x000b and pc > func_va + 4:  # rts
                if pc >= max_reach:
                    return pc + 4
            pc += 2
        return end_lim

    def extract_calls(self, func_va: int, max_len: int = 1024):
        """Extract direct/indirect calls with register-clobber invalidation and multi-rts handling."""
        calls = []
        reg_lit = {}
        fend = self.find_func_end(func_va, max_len)
        end_lim = min(self.text_va + self.text_sz - 2, fend)
        pc = func_va
        while pc < end_lim:
            w = self.ru16(pc)
            if (w & 0xf000) == 0xd000:
                rn = (w >> 8) & 0xf
                ea = (pc & ~3) + 4 + (w & 0xff) * 4
                if ea + 4 <= self.text_va + self.text_sz:
                    reg_lit[rn] = self.ri32_text(ea)
                else:
                    reg_lit.pop(rn, None)
            elif (w & 0xf0ff) == 0x0003:  # bsrf rN
                rn = (w >> 8) & 0xf
                if rn in reg_lit:
                    tgt = (pc + 4 + reg_lit[rn]) & 0xffffffff
                    if self.is_text(tgt):
                        calls.append((pc, tgt, "bsrf"))
                # Caller-saved registers r0..r7 are clobbered by the callee
                for r in range(8):
                    reg_lit.pop(r, None)
            elif (w & 0xf000) == 0xb000:  # bsr disp12
                disp = w & 0xfff
                if disp & 0x800:
                    disp -= 0x1000
                tgt = (pc + 4 + disp * 2) & 0xffffffff
                if self.is_text(tgt):
                    calls.append((pc, tgt, "bsr"))
                for r in range(8):
                    reg_lit.pop(r, None)
            elif (w & 0xf0ff) == 0x400b:  # jsr @rN
                rn = (w >> 8) & 0xf
                if rn in reg_lit:
                    tgt = reg_lit[rn] & 0xffffffff
                    if self.is_text(tgt):
                        calls.append((pc, tgt, "jsr"))
                for r in range(8):
                    reg_lit.pop(r, None)
            else:
                clob = _sh4_clobbered_gpr(w)
                if clob is not None:
                    reg_lit.pop(clob, None)
            pc += 2
        return calls

    def scan_got_refs(self, sym_name: str):
        goffs = self.sym_to_got_offs.get(sym_name, [])
        hits = []
        for goff in goffs:
            needle = struct.pack("<I", goff & 0xffffffff)
            pos = 0
            while True:
                idx = self.text.find(needle, pos)
                if idx < 0:
                    break
                if (idx & 3) == 0:
                    pool_va = self.text_va + idx
                    lo = max(self.text_va, pool_va - 1024)
                    for pc in range(lo, pool_va, 2):
                        w = self.ru16(pc)
                        if (w & 0xff00) == 0xd000 and ((pc & ~3) + 4 + (w & 0xff) * 4) == pool_va:
                            for k in (2, 4, 6, 8):
                                if pc + k < self.text_va + self.text_sz and (self.ru16(pc + k) & 0xf0ff) == 0x00ce:
                                    hits.append(pc)
                                    break
                pos = idx + 1
        return hits

    def scan_direct_callers(self, target_va: int):
        """Scan all `bsrf rN` and `bsr disp12` call sites targeting target_va."""
        callers = []
        tlen = len(self.text)
        for off in range(0, tlen - 2, 2):
            w = struct.unpack_from("<H", self.text, off)[0]
            if (w & 0xf0ff) == 0x0003:  # bsrf rN
                rn = (w >> 8) & 0xf
                pc = self.text_va + off
                for back in (2, 4, 6, 8, 10, 12):
                    if off - back < 0:
                        break
                    pw = struct.unpack_from("<H", self.text, off - back)[0]
                    if (pw & 0xff00) == (0xd000 | (rn << 8)):
                        ea = ((pc - back) & ~3) + 4 + (pw & 0xff) * 4
                        eoff = ea - self.text_va
                        if 0 <= eoff <= tlen - 4:
                            rel = struct.unpack_from("<i", self.text, eoff)[0]
                            if ((pc + 4 + rel) & 0xffffffff) == target_va:
                                callers.append(pc)
                        break
                    if _sh4_clobbered_gpr(pw) == rn:
                        break
            elif (w & 0xf000) == 0xb000:  # bsr disp12
                disp = w & 0xfff
                if disp & 0x800:
                    disp -= 0x1000
                pc = self.text_va + off
                if ((pc + 4 + disp * 2) & 0xffffffff) == target_va:
                    callers.append(pc)
        return callers

    # Backwards-compatible alias
    def scan_bsrf_callers(self, target_va: int):
        return self.scan_direct_callers(target_va)

    def func_contains_halfwords(self, func_va: int, end_va: int, required_hws) -> bool:
        hws = set()
        for pc in range(func_va, end_va, 2):
            hws.add(self.ru16(pc))
        return all(h in hws for h in required_hws)

    def func_has_vcall_offset(self, func_va: int, end_va: int, byte_offset: int) -> bool:
        """Verify disassembly contains an indirect vtable call using `byte_offset`."""
        imm_add = byte_offset if byte_offset <= 127 else None
        for pc in range(func_va, max(func_va, end_va - 4), 2):
            w = self.ru16(pc)
            # Pattern 1 (byte_offset <= 127): add #byte_offset, rN -> mov.l @rN, rM -> jsr @rM
            if imm_add is not None and (w & 0xf0ff) == (0x7000 | imm_add):
                rn = (w >> 8) & 0xf
                for k in range(2, 18, 2):
                    if pc + k + 2 >= end_va:
                        break
                    w2 = self.ru16(pc + k)
                    if (w2 & 0xf0ff) == (0x6002 | (rn << 4)):  # mov.l @rN, rM
                        rm = (w2 >> 8) & 0xf
                        for j in range(2, 10, 2):
                            if pc + k + j >= end_va:
                                break
                            if self.ru16(pc + k + j) == (0x400b | (rm << 8)):
                                return True
            # Pattern 2 (larger offsets, e.g. 236=59*4, 304=76*4): mov.w #byte_offset, rX
            if (w & 0xf000) == 0x9000:
                ea = (pc & ~3) + 4 + (w & 0xff) * 2
                if ea + 2 <= self.text_va + self.text_sz and self.ri16_text(ea) == byte_offset:
                    return True
        return False

    def func_has_member_offset(self, func_va: int, end_va: int, byte_offset: int) -> bool:
        """Verify disassembly references struct member at `byte_offset` via mov.l or add+mov.l."""
        for pc in range(func_va, end_va, 2):
            w = self.ru16(pc)
            # Direct mov.l @(disp*4, rM), rN (disp 0..60)
            if (w & 0xf000) == 0x5000 and ((w & 0xf) * 4) == byte_offset:
                return True
            # Split add #imm, rX followed shortly by mov.l @(disp*4, rX), rY summing to byte_offset
            if (w & 0xf000) == 0x7000:
                rx = (w >> 8) & 0xf
                imm = w & 0xff
                if imm >= 128:
                    imm -= 256
                rem = byte_offset - imm
                if 0 <= rem <= 60 and (rem & 3) == 0:
                    for k in range(2, 12, 2):
                        if pc + k >= end_va:
                            break
                        w2 = self.ru16(pc + k)
                        if (w2 & 0xf0ff) == (0x5000 | (rx << 4) | (rem // 4)):
                            return True
        return False


def _verify_vtable_slots_and_offsets(elf: HmiElf, fn_set_time: int, fn_bar_repos_time: int):
    """Fail-closed disassembly verification of hardcoded vtable slots and key object offsets."""
    st_end = elf.find_func_end(fn_set_time, 512)
    if not elf.func_has_vcall_offset(fn_set_time, st_end, 23 * 4):
        raise SystemExit(
            f"ERROR: Disassembly check failed: fn_set_time (0x{fn_set_time:08x}) does not invoke "
            f"CGfxLabel vtable slot 23 (+92 bytes); refusing to emit unsafe hardcoded vt_lbl_settext=23"
        )

    rp_end = elf.find_func_end(fn_bar_repos_time, 600)
    if not elf.func_has_vcall_offset(fn_bar_repos_time, rp_end, 28 * 4):
        raise SystemExit(
            f"ERROR: Disassembly check failed: fn_bar_repos_time (0x{fn_bar_repos_time:08x}) does not invoke "
            f"CGfxLabel vtable slot 28 (+112 bytes); refusing to emit unsafe hardcoded vt_lbl_gettext=28"
        )

    # Verify CHmiList slots (59 -> +236, 76 -> +304) and off_bc2_list=72 on CVehBoardComputer2Controller
    bc2_vis = elf.sym_by_name.get("_ZN28CVehBoardComputer2Controller18onVisibleBoardCompEP13CHmiComponentb")
    if bc2_vis is not None:
        bva, bsz, _ = bc2_vis
        bend = min(elf.text_va + elf.text_sz, bva + max(bsz, 256))
        if not elf.func_has_member_offset(bva, bend, 72):
            raise SystemExit(
                "ERROR: Disassembly check failed: CVehBoardComputer2Controller::onVisibleBoardComp "
                "does not reference off_bc2_list=72"
            )
    bc2_td = elf.sym_by_name.get("_ZN28CVehBoardComputer2Controller25onBoardcomputerTravelDataEP17CSvcFunctionProxy")
    if bc2_td is not None:
        tva, tsz, _ = bc2_td
        tend = min(elf.text_va + elf.text_sz, tva + max(tsz, 512))
        if not elf.func_has_vcall_offset(tva, tend, 59 * 4) or not elf.func_has_vcall_offset(tva, tend, 76 * 4):
            raise SystemExit(
                "ERROR: Disassembly check failed: CVehBoardComputer2Controller::onBoardcomputerTravelData "
                "does not match CHmiList vtable slots 59 (+236) / 76 (+304)"
            )

    # Verify off_msgr_pu=24 on CLocalMessenger::onIncomingMessage
    msgr_inc = elf.sym_by_name.get("_ZN15CLocalMessenger17onIncomingMessageEPK9CHmiEvent")
    if msgr_inc is not None:
        mva, msz, _ = msgr_inc
        mend = min(elf.text_va + elf.text_sz, mva + max(msz, 256))
        if not elf.func_has_member_offset(mva, mend, 24):
            raise SystemExit(
                "ERROR: Disassembly check failed: CLocalMessenger::onIncomingMessage "
                "does not reference off_msgr_pu=24"
            )


def _assert_func_shape(elf: HmiElf, name: str, va: int, min_len: int, max_len: int,
                       min_calls: int = 0, req_hws=()):
    if va is None or not elf.is_text(va) or (va & 3) != 0:
        raise SystemExit(f"ERROR: {name}=0x{va or 0:08x} is not a 4-byte aligned .text function")
    fend = elf.find_func_end(va, max_len + 64)
    flen = fend - va
    if not (min_len <= flen <= max_len):
        raise SystemExit(f"ERROR: {name}=0x{va:08x} unexpected length {flen} (expected {min_len}..{max_len})")
    calls = elf.extract_calls(va, flen)
    if len(calls) < min_calls:
        raise SystemExit(f"ERROR: {name}=0x{va:08x} has {len(calls)} calls (expected >= {min_calls})")
    if req_hws and not elf.func_contains_halfwords(va, fend, req_hws):
        raise SystemExit(f"ERROR: {name}=0x{va:08x} missing expected opcode signature {[hex(h) for h in req_hws]}")
    return fend, calls


def analyze_hmimain(elf: HmiElf):
    def need_sym(name):
        if name not in elf.sym_by_name:
            raise SystemExit(f"ERROR: Missing exported symbol: {name}")
        return elf.sym_by_name[name]

    # 1. 11 fingerprint symbols + 3 extra clock label symbols
    required_statusbar_syms = [
        "_ZN16CPeerL6StatusBar16m_activStatusBarE",
        "_ZN16CPeerL6StatusBar16m_TimeHoursLabelE",
        "_ZN16CPeerL6StatusBar20m_TimeSeparatorLabelE",
        "_ZN16CPeerL6StatusBar18m_TimeMinutesLabelE",
        "_ZN16CPeerL6StatusBar15m_TimeAmPmLabelE",
        "_ZN16CPeerL6StatusBar20m_Navi_TimeAmPmLabelE",
    ]
    missing_sb = [s for s in required_statusbar_syms if s not in elf.sym_by_name]
    if missing_sb:
        build_str = elf.extract_build_str()
        lbl_sz = elf.sym_by_name["_ZTV9CGfxLabel"][1] if "_ZTV9CGfxLabel" in elf.sym_by_name else 0
        lst_sz = elf.sym_by_name["_ZTV8CHmiList"][1] if "_ZTV8CHmiList" in elf.sym_by_name else 0
        print(f"INFO: Detected CIC build: {build_str}")
        if lbl_sz or lst_sz:
            print(f"INFO: Vtable sizes: CGfxLabel={lbl_sz // 4} words, CHmiList={lst_sz // 4} words")
        raise SystemExit(
            f"ERROR: Unsupported late CIC HMI architecture ({build_str}): "
            f"missing {len(missing_sb)} exported CPeerL6StatusBar symbol(s) "
            f"(first missing: {missing_sb[0]}). "
            "Main page and all 5 live telemetry channels work normally via safe downgrade, "
            "but status bar & splitscreen hooks require a dedicated reverse-engineered profile. "
            "Refusing to emit an invalid hmi_profile.ini."
        )
    sym_active_statusbar, _, _ = need_sym("_ZN16CPeerL6StatusBar16m_activStatusBarE")
    need_sym("_ZN16CPeerL6StatusBar16m_TimeHoursLabelE")
    need_sym("_ZN16CPeerL6StatusBar20m_TimeSeparatorLabelE")
    need_sym("_ZN16CPeerL6StatusBar18m_TimeMinutesLabelE")
    sym_time_ampm_lbl, _, _ = need_sym("_ZN16CPeerL6StatusBar15m_TimeAmPmLabelE")
    sym_navi_ampm_lbl, _, _ = need_sym("_ZN16CPeerL6StatusBar20m_Navi_TimeAmPmLabelE")
    sym_ctrl_dir, _, _ = need_sym("_ZN18CHmiControllerBase22m_pControllerDirectoryE")
    ztv_cgfxlabel, ztv_lbl_sz, _ = need_sym("_ZTV9CGfxLabel")
    ztv_chmilist, ztv_list_sz, _ = need_sym("_ZTV8CHmiList")
    ztv_bc2_ctrl, ztv_bc2_sz, _ = need_sym("_ZTV28CVehBoardComputer2Controller")
    ztv_splitscreen_ctrl, ztv_sc_sz, _ = need_sym("_ZTV22CSplitscreenController")
    ztv_local_conn, _, _ = need_sym("_ZTV24CLocalPluginAppConnector")
    ztv_local_msgr, _, _ = need_sym("_ZTV15CLocalMessenger")
    ztv_chmitimer, _, _ = need_sym("_ZTV9CHmiTimer")

    # Strict fail-closed vtable word-count assertions (never emit mismatched hardcoded slot numbers)
    actual_vt_sizes = {
        "_ZTV9CGfxLabel":                     ztv_lbl_sz,
        "_ZTV8CHmiList":                      ztv_list_sz,
        "_ZTV28CVehBoardComputer2Controller": ztv_bc2_sz,
        "_ZTV22CSplitscreenController":       ztv_sc_sz,
    }
    for sym, exp_words in EXPECTED_VTABLE_WORDS.items():
        sz = actual_vt_sizes[sym]
        if (sz & 3) != 0 or (sz // 4) != exp_words:
            raise SystemExit(
                f"ERROR: Vtable layout mismatch for {sym}: got {sz} bytes ({sz // 4} words), "
                f"expected strictly {exp_words} words ({exp_words * 4} bytes). "
                "Refusing to emit potentially unsafe hardcoded vtable slots/offsets."
            )
    ztv_lbl_words = ztv_lbl_sz // 4

    # 2. Extract and verify all required vtable slot functions (slots 23, 28 on Label; 10, 24, 54, 59, 76 on List)
    fn_cgfxlabel_settext = elf.ru32(ztv_cgfxlabel + (2 + 23) * 4)
    fn_cgfxlabel_gettext = elf.ru32(ztv_cgfxlabel + (2 + 28) * 4)
    fn_list_isvis1       = elf.ru32(ztv_chmilist + (2 + 10) * 4)
    fn_list_isvis2       = elf.ru32(ztv_chmilist + (2 + 24) * 4)
    fn_list_lock         = elf.ru32(ztv_chmilist + (2 + 54) * 4)
    fn_list_set_text     = elf.ru32(ztv_chmilist + (2 + 59) * 4)
    fn_list_find_cmd     = elf.ru32(ztv_chmilist + (2 + 76) * 4)
    for nm, va in [
        ("fn_cgfxlabel_settext", fn_cgfxlabel_settext),
        ("fn_cgfxlabel_gettext", fn_cgfxlabel_gettext),
        ("fn_list_isvis1", fn_list_isvis1),
        ("fn_list_isvis2", fn_list_isvis2),
        ("fn_list_lock", fn_list_lock),
        ("fn_list_set_text", fn_list_set_text),
        ("fn_list_find_cmd", fn_list_find_cmd),
    ]:
        if not elf.is_text(va) or (va & 3) != 0:
            raise SystemExit(f"ERROR: Vtable function {nm}=0x{va:08x} invalid or unaligned")

    # 3. Chain A: fn_bar_trigger_upd via m_activStatusBar
    trig_cands = []
    seen = set()
    for pc in elf.scan_got_refs("_ZN16CPeerL6StatusBar16m_activStatusBarE"):
        fn = elf.find_func_start(pc)
        if fn is None or fn in seen:
            continue
        seen.add(fn)
        if fn in elf.sym_by_val:
            continue
        fend = elf.find_func_end(fn, 96)
        calls = elf.extract_calls(fn, fend - fn)
        direct = [t for _, t, k in calls if k in ("bsrf", "bsr")]
        if (fend - fn) <= 64 and len(direct) == 1 and elf.func_contains_halfwords(fn, fend, (0xe101, 0x1218)):
            trig_cands.append(fn)

    # 4. Chain B: setTime + fn_bar_repos_time + 5 CHmiString functions via m_TimeAmPmLabel
    ampm_funcs = []
    seen = set()
    for pc in elf.scan_got_refs("_ZN16CPeerL6StatusBar15m_TimeAmPmLabelE"):
        fn = elf.find_func_start(pc)
        if fn is None or fn in seen:
            continue
        seen.add(fn)
        ampm_funcs.append((fn, pc))

    fn_bar_trigger_upd = None
    fn_set_time = None
    for fn, _ in ampm_funcs:
        calls = [t for _, t, k in elf.extract_calls(fn, 400) if k in ("bsrf", "bsr")]
        hits = [c for c in trig_cands if c in calls]
        if len(hits) == 1:
            if fn_bar_trigger_upd is not None and fn_bar_trigger_upd != hits[0]:
                raise SystemExit("ERROR: Ambiguous fn_bar_trigger_upd candidates")
            fn_bar_trigger_upd = hits[0]
            fn_set_time = fn
    if fn_bar_trigger_upd is None or fn_set_time is None:
        raise SystemExit(f"ERROR: Failed to locate fn_bar_trigger_upd (cands={[hex(x) for x in trig_cands]})")

    st_calls = [t for _, t, k in elf.extract_calls(fn_set_time, 300) if k in ("bsrf", "bsr")]
    if len(st_calls) < 2:
        raise SystemExit("ERROR: setTime has fewer than 2 direct calls")
    fn_assign_cstr = st_calls[0]
    fn_hmistr_dtor = st_calls[1]
    if fn_assign_cstr == fn_hmistr_dtor:
        raise SystemExit("ERROR: fn_assign_cstr and fn_hmistr_dtor resolved to identical address")

    assign_calls = [t for _, t, k in elf.extract_calls(fn_assign_cstr, 400) if k in ("bsrf", "bsr")]
    if len(assign_calls) < 4:
        raise SystemExit("ERROR: CHmiString::assign_cstr has fewer than 4 direct calls")
    fn_hmistr_ctor    = assign_calls[1]
    fn_hmistr_reserve = assign_calls[2]
    fn_hmistr_commit  = assign_calls[3]

    # Independent opcode / length / pairing assertions for every Chain B function
    _assert_func_shape(elf, "fn_assign_cstr",    fn_assign_cstr,    64, 256, min_calls=4)
    _assert_func_shape(elf, "fn_hmistr_ctor",    fn_hmistr_ctor,    16, 128, min_calls=1)
    _assert_func_shape(elf, "fn_hmistr_reserve", fn_hmistr_reserve, 48, 512, min_calls=2)
    _assert_func_shape(elf, "fn_hmistr_dtor",    fn_hmistr_dtor,    24, 160, min_calls=2)
    if len({fn_assign_cstr, fn_hmistr_ctor, fn_hmistr_reserve, fn_hmistr_commit, fn_hmistr_dtor}) != 5:
        raise SystemExit("ERROR: Chain B CHmiString helper addresses are not mutually distinct")

    # Cross-check fn_hmistr_commit via unique 6-instruction UTF-16 NUL-termination tail pattern
    pat_commit = struct.pack("<6H", 0x1081, 0x6283, 0x322c, 0x6092, 0xe100, 0x0215)
    pat_matches = []
    pos = 0
    while True:
        idx = elf.text.find(pat_commit, pos)
        if idx < 0:
            break
        mfn = elf.find_func_start(elf.text_va + idx)
        if mfn is not None:
            pat_matches.append(mfn)
        pos = idx + 2
    if fn_hmistr_commit not in pat_matches:
        raise SystemExit(
            f"ERROR: fn_hmistr_commit cross-check failed: callgraph=0x{fn_hmistr_commit:08x}, "
            f"pattern={[hex(x) for x in pat_matches]}"
        )
    _assert_func_shape(elf, "fn_hmistr_commit", fn_hmistr_commit, 32, 256, min_calls=2, req_hws=(0xe100, 0x0215))

    # Find fn_bar_repos_time (vcall slot 28 = +112 bytes, calls ctor then isempty)
    repos_cands = []
    for fn, _ in ampm_funcs:
        fend = elf.find_func_end(fn, 600)
        if not elf.func_has_vcall_offset(fn, min(fend, fn + 96), 28 * 4):
            continue
        calls = [t for _, t, k in elf.extract_calls(fn, 160) if k in ("bsrf", "bsr")]
        if len(calls) >= 2 and calls[0] == fn_hmistr_ctor:
            repos_cands.append((fn, calls[1]))
    if len(repos_cands) != 1:
        raise SystemExit(f"ERROR: Expected 1 fn_bar_repos_time candidate, got {repos_cands}")
    fn_bar_repos_time, fn_hmistr_isempty = repos_cands[0]
    # fn_hmistr_isempty must be a short boolean helper ending with movt r0 (0x0029)
    _assert_func_shape(elf, "fn_hmistr_isempty", fn_hmistr_isempty, 16, 96, min_calls=1, req_hws=(0x0029,))
    if fn_hmistr_isempty in (fn_hmistr_ctor, fn_hmistr_dtor, fn_hmistr_reserve, fn_hmistr_commit):
        raise SystemExit("ERROR: fn_hmistr_isempty collided with another CHmiString helper")

    # Verify vtable slots & key class member offsets directly from disassembly
    _verify_vtable_slots_and_offsets(elf, fn_set_time, fn_bar_repos_time)

    # 5. Chain C: fn_astr_ctor, fn_astr_dtor, fn_ctrldir_find via m_pControllerDirectory
    cdir_cands = []
    seen = set()
    for pc in elf.scan_got_refs("_ZN18CHmiControllerBase22m_pControllerDirectoryE"):
        fn = elf.find_func_start(pc)
        if fn is None or fn in seen:
            continue
        seen.add(fn)
        calls = [t for _, t, k in elf.extract_calls(fn, 300) if k in ("bsrf", "bsr")]
        if len(calls) >= 3:
            b_fn = calls[1]
            b_end = elf.find_func_end(b_fn, 160)
            b_calls = [(cpc, tgt) for cpc, tgt, k in elf.extract_calls(b_fn, b_end - b_fn) if k in ("bsrf", "bsr")]
            if b_calls:
                c0_pc, c0_tgt = b_calls[0]
                if c0_pc + 4 < elf.text_va + elf.text_sz:
                    # After delay slot, wrapper tests r0 for NULL (tst r0,r0=0x2008 or cmp/eq #0,r0=0x8800)
                    after_op = elf.ru16(c0_pc + 4)
                    if after_op in (0x2008, 0x8800):
                        # Validate ctor/dtor/find shapes before accepting candidate
                        a_ctor, a_dtor = calls[0], calls[2]
                        if a_ctor != a_dtor and a_ctor != c0_tgt and a_dtor != c0_tgt:
                            cdir_cands.append((a_ctor, a_dtor, c0_tgt))
    uniq_cdir = sorted(set(cdir_cands))
    if len(uniq_cdir) != 1:
        raise SystemExit(f"ERROR: Expected 1 unique controller lookup chain, got {uniq_cdir}")
    fn_astr_ctor, fn_astr_dtor, fn_ctrldir_find = uniq_cdir[0]
    _assert_func_shape(elf, "fn_astr_ctor",    fn_astr_ctor,    24, 192, min_calls=2)
    _assert_func_shape(elf, "fn_astr_dtor",    fn_astr_dtor,    24, 160, min_calls=2)
    _assert_func_shape(elf, "fn_ctrldir_find", fn_ctrldir_find, 48, 512, min_calls=1)

    # 6. Chain D: fn_timer_set & fn_timer_kill via __OTFHmiBase_CHmiTimerBase_*
    # Do NOT rely on link order [0]: exclude shared OTF init functions (set_funcs & kill_funcs)
    # and select the true method with the highest direct-caller fan-in.
    tb_set_refs = elf.scan_got_refs("__OTFHmiBase_CHmiTimerBase_setTimer")
    tb_kill_refs = elf.scan_got_refs("__OTFHmiBase_CHmiTimerBase_killTimer")
    if not tb_set_refs or not tb_kill_refs:
        raise SystemExit("ERROR: Missing OTF CHmiTimerBase GOT references")
    set_funcs = {f for f in (elf.find_func_start(p) for p in tb_set_refs) if f is not None}
    kill_funcs = {f for f in (elf.find_func_start(p) for p in tb_kill_refs) if f is not None}
    shared_otf_init = set_funcs & kill_funcs
    set_only = sorted(set_funcs - shared_otf_init) or sorted(set_funcs)
    kill_only = sorted(kill_funcs - shared_otf_init) or sorted(kill_funcs)
    if not set_only or not kill_only:
        raise SystemExit("ERROR: Failed to resolve CHmiTimerBase::setTimer/killTimer")

    def _pick_most_called(cands, label):
        scored = [(len(elf.scan_direct_callers(f)), f) for f in cands]
        scored.sort(key=lambda x: (-x[0], x[1]))
        if scored[0][0] <= 1:
            raise SystemExit(f"ERROR: No heavily-called {label} method found (candidates={scored})")
        return scored[0][1]

    tb_set_fn = set_only[0] if len(set_only) == 1 else _pick_most_called(set_only, "setTimer")
    tb_kill_fn = kill_only[0] if len(kill_only) == 1 else _pick_most_called(kill_only, "killTimer")
    # Also verify chosen methods really have caller fan-in > 1 (never an init stub)
    set_callers = elf.scan_direct_callers(tb_set_fn)
    kill_callers = elf.scan_direct_callers(tb_kill_fn)
    if len(set_callers) <= 1 or len(kill_callers) <= 1:
        raise SystemExit(
            f"ERROR: Resolved CHmiTimerBase methods have too few callers "
            f"(set=0x{tb_set_fn:08x}:{len(set_callers)}, kill=0x{tb_kill_fn:08x}:{len(kill_callers)})"
        )

    timer_pairs = []
    seen_set = set()
    for pc in set_callers:
        sfn = elf.find_func_start(pc)
        if sfn is None or sfn in seen_set:
            continue
        seen_set.add(sfn)
        send = elf.find_func_end(sfn, 160)
        scalls = [t for _, t, k in elf.extract_calls(sfn, send - sfn) if k in ("bsrf", "bsr")]
        if len(scalls) == 2 and scalls[1] == tb_set_fn and elf.func_contains_halfwords(sfn, send, (0x688d, 0x7fec)):
            # Look immediately before sfn for matching killTimer wrapper (add #-8, r15 = 0x7ff8)
            for back in range(0x18, 0x64, 2):
                kfn = elf.find_func_start(sfn - back)
                if kfn is None or kfn >= sfn or kfn < sfn - 0x60:
                    continue
                kend = elf.find_func_end(kfn, 96)
                kcalls = [t for _, t, k in elf.extract_calls(kfn, kend - kfn) if k in ("bsrf", "bsr")]
                if len(kcalls) == 1 and kcalls[0] == tb_kill_fn and elf.func_contains_halfwords(kfn, kend, (0x7ff8,)):
                    timer_pairs.append((kfn, sfn))
                    break

    if not timer_pairs:
        raise SystemExit("ERROR: Failed to find any CHmiTimer set/kill wrapper pair")

    # Deduplicate and select lowest-address canonical template instantiation
    uniq_pairs = sorted(set(timer_pairs))
    fn_timer_kill, fn_timer_set = uniq_pairs[0]
    _assert_func_shape(elf, "fn_timer_kill", fn_timer_kill, 24, 96, min_calls=1)
    _assert_func_shape(elf, "fn_timer_set",  fn_timer_set,  48, 160, min_calls=2)

    result = {
        "sym_active_statusbar": sym_active_statusbar,
        "sym_time_ampm_lbl":    sym_time_ampm_lbl,
        "sym_navi_ampm_lbl":    sym_navi_ampm_lbl,
        "sym_ctrl_dir":         sym_ctrl_dir,
        "ztv_cgfxlabel":        ztv_cgfxlabel,
        "ztv_chmilist":         ztv_chmilist,
        "ztv_bc2_ctrl":         ztv_bc2_ctrl,
        "ztv_splitscreen_ctrl": ztv_splitscreen_ctrl,
        "ztv_local_conn":       ztv_local_conn,
        "ztv_local_msgr":       ztv_local_msgr,
        "ztv_chmitimer":        ztv_chmitimer,
        "ztv_cgfxlabel_words":  ztv_lbl_words,
        "fn_cgfxlabel_settext": fn_cgfxlabel_settext,
        "fn_list_set_text":     fn_list_set_text,
        "fn_list_find_cmd":     fn_list_find_cmd,
        "fn_hmistr_ctor":       fn_hmistr_ctor,
        "fn_hmistr_reserve":    fn_hmistr_reserve,
        "fn_hmistr_commit":     fn_hmistr_commit,
        "fn_hmistr_isempty":    fn_hmistr_isempty,
        "fn_hmistr_dtor":       fn_hmistr_dtor,
        "fn_bar_repos_time":    fn_bar_repos_time,
        "fn_bar_trigger_upd":   fn_bar_trigger_upd,
        "fn_timer_set":         fn_timer_set,
        "fn_timer_kill":        fn_timer_kill,
        "fn_astr_ctor":         fn_astr_ctor,
        "fn_astr_dtor":         fn_astr_dtor,
        "fn_ctrldir_find":      fn_ctrldir_find,
    }
    # Final 4-byte alignment guard on every emitted function address
    for k, v in result.items():
        if k.startswith("fn_") and ((v & 3) != 0 or not elf.is_text(v)):
            raise SystemExit(f"ERROR: Final alignment guard failed for {k}=0x{v:08x}")
    return result, len(uniq_pairs)


def sanitize_profile_name(build_str: str) -> str:
    m = re.search(r"(B\d{4}-\d{3}-\d{4}[A-Z0-9]*)\s+Build\s+(\d+)", build_str)
    if m:
        return f"{m.group(1)}-Build{m.group(2)}"
    cleaned = re.sub(r"[^A-Za-z0-9._-]+", "-", build_str).strip("-")
    return (cleaned[:40] or "custom-cic")


def format_ini(name: str, build_str: str, sha256: str, res: dict, timer_pair_count: int) -> str:
    lines = [
        "# BMW CIC Sport Data HMI Profile (auto-generated by tools/gen_hmi_profile.py)",
        f"# Timer wrapper pairs found: {timer_pair_count} (selected lowest-address canonical template instantiation)",
        "# Note: sha256 reflects the input binary; extracting HmiMain from fs0.img omits trailing ELF section",
        "#       headers so its hash differs from a standalone HmiMain file (runtime matches the 11 symbols below).",
        f"[profile:{name}]",
        f"name={name}",
        f"build={build_str}",
        f"sha256={sha256}",
        "",
        "# 11 exported symbols used for strict runtime firmware fingerprint matching",
        f"sym_active_statusbar=0x{res['sym_active_statusbar']:08x}",
        f"sym_time_ampm_lbl=0x{res['sym_time_ampm_lbl']:08x}",
        f"sym_navi_ampm_lbl=0x{res['sym_navi_ampm_lbl']:08x}",
        f"sym_ctrl_dir=0x{res['sym_ctrl_dir']:08x}",
        f"ztv_cgfxlabel=0x{res['ztv_cgfxlabel']:08x}",
        f"ztv_chmilist=0x{res['ztv_chmilist']:08x}",
        f"ztv_bc2_ctrl=0x{res['ztv_bc2_ctrl']:08x}",
        f"ztv_splitscreen_ctrl=0x{res['ztv_splitscreen_ctrl']:08x}",
        f"ztv_local_conn=0x{res['ztv_local_conn']:08x}",
        f"ztv_local_msgr=0x{res['ztv_local_msgr']:08x}",
        f"ztv_chmitimer=0x{res['ztv_chmitimer']:08x}",
        "",
        "# 12 unexported internal functions",
        f"fn_hmistr_ctor=0x{res['fn_hmistr_ctor']:08x}",
        f"fn_hmistr_reserve=0x{res['fn_hmistr_reserve']:08x}",
        f"fn_hmistr_commit=0x{res['fn_hmistr_commit']:08x}",
        f"fn_hmistr_isempty=0x{res['fn_hmistr_isempty']:08x}",
        f"fn_hmistr_dtor=0x{res['fn_hmistr_dtor']:08x}",
        f"fn_bar_repos_time=0x{res['fn_bar_repos_time']:08x}",
        f"fn_bar_trigger_upd=0x{res['fn_bar_trigger_upd']:08x}",
        f"fn_timer_set=0x{res['fn_timer_set']:08x}",
        f"fn_timer_kill=0x{res['fn_timer_kill']:08x}",
        f"fn_astr_ctor=0x{res['fn_astr_ctor']:08x}",
        f"fn_astr_dtor=0x{res['fn_astr_dtor']:08x}",
        f"fn_ctrldir_find=0x{res['fn_ctrldir_find']:08x}",
        "",
        "# Optional vtable cross-check addresses (0 = resolve directly from live vtable)",
        f"fn_cgfxlabel_settext=0x{res['fn_cgfxlabel_settext']:08x}",
        f"fn_list_set_text=0x{res['fn_list_set_text']:08x}",
        f"fn_list_find_cmd=0x{res['fn_list_find_cmd']:08x}",
        "fn_listlock_ctor=0x00000000",
        "fn_listlock_dtor=0x00000000",
        "",
        "# Vtable size, slots & object offsets (strictly verified against binary layout)",
        f"ztv_cgfxlabel_words={res['ztv_cgfxlabel_words']}",
        "vt_lbl_settext=23",
        "vt_lbl_gettext=28",
        "vt_list_isvis1=10",
        "vt_list_isvis2=24",
        "vt_list_lock=54",
        "vt_list_settext=59",
        "vt_list_findcmd=76",
        "off_app_conn=68",
        "off_conn_msgr=136",
        "off_msgr_pu=24",
        "off_pu_timer=680",
        "off_sc_optlist=56",
        "off_bc2_list=72",
        "split_cmd_id=12",
        "",
    ]
    return "\n".join(lines)


def _assert_b1203_func_text(elf: HmiElf, name: str, va: int):
    if va is None or not elf.is_text(va) or (va & 1) != 0:
        raise SystemExit(f"ERROR: {name}=0x{va or 0:08x} is not a 2-byte aligned .text function")


def _b1203_main_vtable_total_words(elf: HmiElf, ztv_va: int, total_words: int) -> int:
    for i in range(2, total_words):
        if elf.ru32(ztv_va + i * 4) == 0xfffffffc:
            return i
    return total_words


def _b1203_find_case4_call(elf: HmiElf, slot28_va: int):
    fend = elf.find_func_end(slot28_va, 0x120)
    calls = [(pc, t) for pc, t, k in elf.extract_calls(slot28_va, fend - slot28_va) if k in ("bsrf", "bsr")]
    for pc in range(slot28_va, fend - 4, 2):
        if elf.ru16(pc) == 0x8804:  # cmp/eq #4, r0
            for k in (2, 4, 6):
                if pc + k >= fend:
                    break
                w = elf.ru16(pc + k)
                if (w & 0xff00) in (0x8900, 0x8d00):  # bt / bt.s
                    d = w & 0xff
                    if d & 0x80:
                        d -= 0x100
                    tgt = pc + k + 4 + d * 2
                    for cpc, ct in calls:
                        if tgt <= cpc <= tgt + 16:
                            return ct
    return None


def _extract_b1203_layout_offsets(elf: HmiElf, bc2_va: int, bc2_len: int) -> dict:
    """Dynamically extract generation-dependent B1203/B1009 struct offsets via disassembly."""
    # 1) off_bc2_list from BC2::onBoardcomputerTravelData (add #64, rReg; mov.l @(disp, rReg), rY)
    bc2_offs = set()
    for pc in range(bc2_va, bc2_va + bc2_len - 4, 2):
        w0 = elf.ru16(pc)
        if (w0 & 0xf0ff) == 0x7040:
            reg = (w0 >> 8) & 0xf
            for k in (2, 4, 6):
                if pc + k >= bc2_va + bc2_len:
                    break
                w1 = elf.ru16(pc + k)
                if (w1 & 0xf0f0) == (0x5000 | (reg << 4)):
                    bc2_offs.add(64 + (w1 & 0xf) * 4)
                    break
    if len(bc2_offs) != 1:
        raise SystemExit(f"ERROR: B1203 expected 1 unique off_bc2_list, got {sorted(bc2_offs)}")
    off_bc2_list = next(iter(bc2_offs))
    if off_bc2_list not in (72, 76):
        raise SystemExit(f"ERROR: B1203 unexpected off_bc2_list={off_bc2_list} (expected 72 or 76)")

    # 2) off_adapter_msgr from CLocalCommAdapter::~CLocalCommAdapter calling ~CHmiGenMessenger
    ztv_ad = elf.sym_by_name["_ZTV17CLocalCommAdapter"][0]
    ad_dtor = elf.ru32(ztv_ad + 8)
    ztv_msgr = elf.sym_by_name["_ZTV16CHmiGenMessenger"][0]
    msgr_dtors = {elf.ru32(ztv_msgr + 8), elf.ru32(ztv_msgr + 12)}
    off_adapter_msgr = None
    for cpc, ct, _ in elf.extract_calls(ad_dtor, 0x100):
        if ct in msgr_dtors:
            for back in range(-2, 16, 2):
                p = cpc - back
                w = elf.ru16(p)
                if (w & 0xf000) == 0x9000:
                    val = elf.ru16(p + 4 + (w & 0xff) * 2)
                    if 64 <= val <= 512 and (val & 3) == 0:
                        off_adapter_msgr = val
                        break
            if off_adapter_msgr is None:
                acc = 0
                for p in range(cpc - 16, cpc + 4, 2):
                    w = elf.ru16(p)
                    if (w & 0xff00) == 0x7400:
                        imm = w & 0xff
                        if imm & 0x80:
                            imm -= 0x100
                        acc += imm
                if 64 <= acc <= 512 and (acc & 3) == 0:
                    off_adapter_msgr = acc
            break
    if off_adapter_msgr is None or (off_adapter_msgr & 3) != 0:
        raise SystemExit(f"ERROR: B1203 failed to extract off_adapter_msgr (got {off_adapter_msgr})")

    # 3) off_pu_timer from callers of CHmiTimer::CHmiTimer (non-dtor referencing _ZTV9CHmiTimer)
    ztv_tmr = elf.sym_by_name["_ZTV9CHmiTimer"][0]
    tmr_dtors = {elf.ru32(ztv_tmr + 8), elf.ru32(ztv_tmr + 12)}
    timer_ctors = {
        fn for pc in elf.scan_got_refs("_ZTV9CHmiTimer")
        for fn in (elf.find_func_start(pc, 0x80),)
        if fn is not None
    } - tmr_dtors
    pu_timer_offs = set()
    for tc in sorted(timer_ctors):
        for cpc in elf.scan_direct_callers(tc):
            for p in range(cpc - 16, cpc + 4, 2):
                w = elf.ru16(p)
                if (w & 0xf000) == 0x9000:
                    val = elf.ru16(p + 4 + (w & 0xff) * 2)
                    if 400 <= val <= 800 and (val & 3) == 0:
                        pu_timer_offs.add(val)
    if len(pu_timer_offs) != 1:
        raise SystemExit(f"ERROR: B1203 expected 1 unique off_pu_timer, got {sorted(pu_timer_offs)}")
    off_pu_timer = next(iter(pu_timer_offs))

    # 4) off_sbctrl_active / off_sbctrl_norm / off_sbctrl_map from switchActiveBar + init cross-check
    ztv_sb = elf.sym_by_name["_ZTV23CHmiStatusbarController"][0]
    sb_vts = sorted({elf.ru32(ztv_sb + 8 + i * 4) for i in range(18) if elf.is_text(elf.ru32(ztv_sb + 8 + i * 4))})
    mid = sb_vts[len(sb_vts) // 2]
    lo = max(elf.text_va, mid - 0x4000)
    hi = min(elf.text_va + len(elf.text), mid + 0x4000)
    sb_hits = set()
    for pc in range(lo, hi - 20, 2):
        w0 = elf.ru16(pc)
        if (w0 & 0xf0ff) == 0x4008:  # shll2 rX
            rx = (w0 >> 8) & 0xf
            w2 = elf.ru16(pc + 4)
            if (w2 & 0xfff0) == (0x5400 | (rx << 4)) and (w2 & 0xf) in (12, 13, 14):
                if elf.ru16(pc + 6) == 0x2448:  # tst r4, r4
                    for k in (8, 10, 12, 14):
                        st = elf.ru16(pc + k)
                        if (st & 0xf0f0) == 0x1040:  # mov.l r4, @(disp, rBase)
                            base_reg = (st >> 8) & 0xf
                            disp = (st & 0xf) * 4
                            for back in range(2, 24, 2):
                                if elf.ru16(pc - back) == (0x7040 | (base_reg << 8)):  # add #64, rBase
                                    arr_base = (w2 & 0xf) * 4
                                    sb_hits.add((arr_base, 64 + disp))
                                    break
                            break
    if len(sb_hits) != 1:
        raise SystemExit(f"ERROR: B1203 expected 1 unique sbctrl active layout, got {sorted(sb_hits)}")
    arr_base, off_sbctrl_active = next(iter(sb_hits))
    if off_sbctrl_active - arr_base != 20:
        raise SystemExit(f"ERROR: B1203 unexpected sbctrl array span: arr_base={arr_base}, active={off_sbctrl_active}")
    off_sbctrl_norm = arr_base + 4
    off_sbctrl_map  = arr_base + 8
    # Cross-check against CHmiStatusbarController::init storing norm & map slots
    sb_init_ok = False
    for fn in sb_vts:
        scan_end = min(elf.text_va + len(elf.text), fn + 0x160)
        has_getcmp = any(elf.ru16(pc) == 0x0100 for pc in range(fn, scan_end - 2, 2))
        if not has_getcmp:
            continue
        fend = elf.find_func_end(fn, 0x160)
        stores = {
            (elf.ru16(pc) & 0xf) * 4
            for pc in range(fn, fend - 2, 2)
            if (elf.ru16(pc) & 0xf0f0) == 0x1000  # mov.l r0, @(disp, rBase)
        }
        if {off_sbctrl_norm, off_sbctrl_map}.issubset(stores):
            sb_init_ok = True
            break
    if not sb_init_ok:
        raise SystemExit(
            f"ERROR: B1203 sbctrl init cross-check failed for norm={off_sbctrl_norm}, map={off_sbctrl_map}"
        )

    # 5) off_sc_optlist from CSplitscreenController sub2 offset-to-top + vptr[4] verification
    ztv_sc = elf.sym_by_name["_ZTV22CSplitscreenController"][0]
    sub2_top = struct.unpack("<i", struct.pack("<I", elf.ru32(ztv_sc + 8 + 19 * 4)))[0]
    if sub2_top >= 0 or ((-sub2_top) & 3) != 0:
        raise SystemExit(f"ERROR: B1203 unexpected CSplitscreenController sub2 offset-to-top: {sub2_top}")
    sub2_off = -sub2_top
    off_sc_optlist = sub2_off + 16
    sc_v4 = elf.ru32(ztv_sc + 8 + 4 * 4)
    sc_v4_end = elf.find_func_end(sc_v4, 0x260)
    sc_store_pat = 0x1000 | (off_sc_optlist // 4)
    sc_add_pat = 0x7000 | (sub2_off & 0xff)
    sc_ok = False
    for pc in range(sc_v4, sc_v4_end - 2, 2):
        if (elf.ru16(pc) & 0xf0ff) == sc_store_pat:
            for k in range(2, 18, 2):
                if pc + k >= sc_v4_end:
                    break
                if (elf.ru16(pc + k) & 0xf0ff) == sc_add_pat:
                    sc_ok = True
                    break
            if sc_ok:
                break
    if not sc_ok:
        raise SystemExit(
            f"ERROR: B1203 CSplitscreenController::init failed verification for "
            f"off_sc_optlist={off_sc_optlist} (sub2_off={sub2_off})"
        )

    return {
        "off_adapter_msgr":  off_adapter_msgr,
        "off_pu_timer":      off_pu_timer,
        "off_sbctrl_norm":   off_sbctrl_norm,
        "off_sbctrl_map":    off_sbctrl_map,
        "off_sbctrl_active": off_sbctrl_active,
        "off_sc_optlist":    off_sc_optlist,
        "off_bc2_list":      off_bc2_list,
    }


def analyze_b1203_hmimain(elf: HmiElf):
    def need_sym(name):
        if name not in elf.sym_by_name:
            raise SystemExit(f"ERROR: Missing exported B1203 symbol: {name}")
        return elf.sym_by_name[name]

    ztv_sbctrl, sbctrl_sz, _ = need_sym("_ZTV23CHmiStatusbarController")
    ztv_norm, norm_sz, _     = need_sym("_ZTV22CPeerL6StatusbarNormal")
    ztv_map, map_sz, _       = need_sym("_ZTV19CPeerL6StatusbarMap")
    sym_ctrl_dir, _, _       = need_sym("_ZN18CHmiControllerBase22m_pControllerDirectoryE")
    ztv_lbl, lbl_sz, _       = need_sym("_ZTV9CGfxLabel")
    ztv_list, list_sz, _     = need_sym("_ZTV8CHmiList")
    ztv_bc2, bc2_sz, _       = need_sym("_ZTV28CVehBoardComputer2Controller")
    ztv_sc, sc_sz, _         = need_sym("_ZTV22CSplitscreenController")
    ztv_conn, _, _           = need_sym("_ZTV24CLocalPluginAppConnector")
    ztv_msgr, _, _           = need_sym("_ZTV16CHmiGenMessenger")
    ztv_timer, _, _          = need_sym("_ZTV9CHmiTimer")
    ztv_adapter, _, _        = need_sym("_ZTV17CLocalCommAdapter")

    actual_vt_sizes = {
        "_ZTV9CGfxLabel":                   lbl_sz,
        "_ZTV8CHmiList":                    list_sz,
        "_ZTV28CVehBoardComputer2Controller": bc2_sz,
        "_ZTV22CSplitscreenController":     sc_sz,
        "_ZTV23CHmiStatusbarController":    sbctrl_sz,
    }
    for sym, exp_words in EXPECTED_B1203_VTABLE_WORDS.items():
        sz = actual_vt_sizes[sym]
        allowed = exp_words if isinstance(exp_words, tuple) else (exp_words,)
        if (sz & 3) != 0 or (sz // 4) not in allowed:
            raise SystemExit(
                f"ERROR: B1203 vtable layout mismatch for {sym}: got {sz} bytes ({sz // 4} words), "
                f"expected strictly {exp_words} words."
            )

    norm_main_words = _b1203_main_vtable_total_words(elf, ztv_norm, norm_sz // 4)
    map_main_words  = _b1203_main_vtable_total_words(elf, ztv_map, map_sz // 4)
    if norm_main_words < 31 or map_main_words < 31:
        raise SystemExit(
            f"ERROR: B1203 statusbar main vtable too small (normal={norm_main_words}, map={map_main_words})"
        )

    # List vtable slots (11, 25, 55, 58, 74) - 2-byte alignment allowed on C1A
    fn_list_isvis1   = elf.ru32(ztv_list + (2 + 11) * 4)
    fn_list_isvis2   = elf.ru32(ztv_list + (2 + 25) * 4)
    fn_list_lock     = elf.ru32(ztv_list + (2 + 55) * 4)
    fn_list_set_text = elf.ru32(ztv_list + (2 + 58) * 4)
    fn_list_find_cmd = elf.ru32(ztv_list + (2 + 74) * 4)
    for nm, va in [
        ("fn_list_isvis1", fn_list_isvis1),
        ("fn_list_isvis2", fn_list_isvis2),
        ("fn_list_lock", fn_list_lock),
        ("fn_list_set_text", fn_list_set_text),
        ("fn_list_find_cmd", fn_list_find_cmd),
    ]:
        _assert_b1203_func_text(elf, nm, va)

    # Statusbar slot[28] -> Normal/Map updateTime + shared triggerUpdate
    norm_slot28 = elf.ru32(ztv_norm + (2 + 28) * 4)
    map_slot28  = elf.ru32(ztv_map  + (2 + 28) * 4)
    norm_slot22 = elf.ru32(ztv_norm + (2 + 22) * 4)
    map_slot22  = elf.ru32(ztv_map  + (2 + 22) * 4)
    for nm, va in [("norm_slot22", norm_slot22), ("norm_slot28", norm_slot28),
                   ("map_slot22", map_slot22), ("map_slot28", map_slot28)]:
        _assert_b1203_func_text(elf, nm, va)

    fn_bar_normal_upd_time = _b1203_find_case4_call(elf, norm_slot28)
    fn_bar_map_upd_time    = _b1203_find_case4_call(elf, map_slot28)
    if fn_bar_normal_upd_time is None or fn_bar_map_upd_time is None:
        raise SystemExit("ERROR: B1203 failed to locate Normal/Map updateTime from slot[28] mask==4 branch")

    norm_s28_calls = [t for _, t, k in elf.extract_calls(norm_slot28, 0x120) if k in ("bsrf", "bsr")]
    map_s28_calls  = [t for _, t, k in elf.extract_calls(map_slot28,  0x120) if k in ("bsrf", "bsr")]
    common_s28 = [x for x in norm_s28_calls if x in map_s28_calls]
    if len(common_s28) != 1:
        raise SystemExit(f"ERROR: B1203 expected 1 common triggerUpdate call in slot[28], got {[hex(x) for x in common_s28]}")
    fn_bar_trigger_upd = common_s28[0]

    # Verify off_bar_timedata = 0x278 (0x268 + 0x10) on Normal/Map updateTime
    nt_end = elf.find_func_end(fn_bar_normal_upd_time, 0x160)
    mt_end = elf.find_func_end(fn_bar_map_upd_time, 0x120)
    if not elf.func_has_member_offset(fn_bar_normal_upd_time, nt_end, 16) or \
       not elf.func_has_member_offset(fn_bar_map_upd_time, mt_end, 16):
        raise SystemExit("ERROR: B1203 statusbar updateTime missing SStatusbarTimeData (+16) reference")

    # BC2 onBoardcomputerTravelData -> listlock/hmistr/listcell helpers
    bc2_td = elf.sym_by_name.get("_ZN28CVehBoardComputer2Controller25onBoardcomputerTravelDataEP17CSvcFunctionProxy")
    if bc2_td is None:
        raise SystemExit("ERROR: B1203 missing CVehBoardComputer2Controller::onBoardcomputerTravelData")
    bc2_va, bc2_len, _ = bc2_td
    bc2_calls = [t for _, t, k in elf.extract_calls(bc2_va, bc2_len) if k in ("bsrf", "bsr")]
    if len(bc2_calls) < 12:
        raise SystemExit("ERROR: B1203 onBoardcomputerTravelData has unexpectedly few direct calls")
    fn_listlock_ctor = None
    fn_hmistr_ctor   = None
    for i in range(1, min(8, len(bc2_calls) - 1)):
        if bc2_calls[i] == bc2_calls[i + 1]:
            fn_listlock_ctor = bc2_calls[i - 1]
            fn_hmistr_ctor   = bc2_calls[i]
            break
    if fn_listlock_ctor is None or fn_hmistr_ctor is None:
        raise SystemExit("ERROR: B1203 unexpected CHmiString ctor pattern in onBoardcomputerTravelData")

    # Locate paired (listcell_ctor, listcell_dtor) immediately preceded by hmistr_isempty
    pair_counts = {}
    for i in range(len(bc2_calls) - 1):
        a, b = bc2_calls[i], bc2_calls[i + 1]
        if a != b and a != fn_hmistr_ctor and b != fn_hmistr_ctor:
            pair_counts[(a, b)] = pair_counts.get((a, b), 0) + 1
    best_pair, best_cnt = max(pair_counts.items(), key=lambda kv: kv[1])
    if best_cnt < 4:
        raise SystemExit(f"ERROR: B1203 could not find repeating listcell ctor/dtor pair (best={best_cnt})")
    fn_listcell_ctor, fn_listcell_dtor = best_pair
    first_cell_idx = next(i for i in range(len(bc2_calls) - 1) if (bc2_calls[i], bc2_calls[i + 1]) == best_pair)
    if first_cell_idx < 1:
        raise SystemExit("ERROR: B1203 missing hmistr_isempty before first listcell_ctor")
    fn_hmistr_isempty = bc2_calls[first_cell_idx - 1]
    fn_listlock_dtor  = bc2_calls[-1]

    # Locate fn_hmistr_dtor as the function repeated >= 4 times right before the final listlock_dtor
    dtor_slice = bc2_calls[-5:-1]
    if len(set(dtor_slice)) != 1:
        raise SystemExit(f"ERROR: B1203 unexpected trailing hmistr_dtor pattern: {[hex(x) for x in dtor_slice]}")
    fn_hmistr_dtor = dtor_slice[0]

    # Locate fn_hmistr_assign_utf16 via unique UTF-16 length-write sequence
    pat_u16 = struct.pack("<3H", 0x71f4, 0x1191, 0x6082)  # add #-12,r1; mov.l r9,@(4,r1); mov.l @r8,r0
    u16_cands = []
    pos = 0
    while True:
        idx = elf.text.find(pat_u16, pos)
        if idx < 0:
            break
        mfn = elf.find_func_start(elf.text_va + idx, 256)
        if mfn is not None:
            mend = elf.find_func_end(mfn, 160)
            if elf.func_contains_halfwords(mfn, mend, (0x3bbc, 0x0b15)):
                u16_cands.append(mfn)
        pos = idx + 2
    if not u16_cands:
        raise SystemExit("ERROR: B1203 failed to locate fn_hmistr_assign_utf16")
    fn_hmistr_assign_utf16 = sorted(set(u16_cands))[0]

    # Controller directory lookup chain via m_pControllerDirectory
    cdir_cands = []
    seen = set()
    for pc in elf.scan_got_refs("_ZN18CHmiControllerBase22m_pControllerDirectoryE"):
        fn = elf.find_func_start(pc)
        if fn is None or fn in seen:
            continue
        seen.add(fn)
        calls = [t for _, t, k in elf.extract_calls(fn, 0x160) if k in ("bsrf", "bsr")]
        if len(calls) >= 3:
            a_ctor, mid_fn, a_dtor = calls[0], calls[1], calls[2]
            if a_ctor != a_dtor and a_ctor != mid_fn and a_dtor != mid_fn:
                mend = elf.find_func_end(mid_fn, 160)
                mcalls = [t for _, t, k in elf.extract_calls(mid_fn, mend - mid_fn) if k in ("bsrf", "bsr")]
                if (mend - mid_fn) >= 48 and len(mcalls) == 1 and elf.func_contains_halfwords(mid_fn, mend, (0x2008,)):
                    cdir_cands.append((a_ctor, a_dtor, mid_fn))
    uniq_cdir = sorted(set(cdir_cands))
    if len(uniq_cdir) != 1:
        raise SystemExit(f"ERROR: B1203 expected 1 unique controller lookup chain, got {uniq_cdir}")
    fn_astr_ctor, fn_astr_dtor, fn_ctrldir_find = uniq_cdir[0]

    # Timer wrappers via __OTFHmiBase_CHmiTimerBase_*
    tb_set_refs = elf.scan_got_refs("__OTFHmiBase_CHmiTimerBase_setTimer")
    tb_kill_refs = elf.scan_got_refs("__OTFHmiBase_CHmiTimerBase_killTimer")
    if not tb_set_refs or not tb_kill_refs:
        raise SystemExit("ERROR: B1203 missing OTF CHmiTimerBase GOT references")
    set_funcs = {f for f in (elf.find_func_start(p) for p in tb_set_refs) if f is not None}
    kill_funcs = {f for f in (elf.find_func_start(p) for p in tb_kill_refs) if f is not None}
    shared_otf_init = set_funcs & kill_funcs
    set_only = sorted(set_funcs - shared_otf_init) or sorted(set_funcs)
    kill_only = sorted(kill_funcs - shared_otf_init) or sorted(kill_funcs)
    tb_set_fn = set_only[0]
    tb_kill_fn = kill_only[0]

    timer_pairs = []
    seen_set = set()
    for pc in elf.scan_direct_callers(tb_set_fn):
        sfn = elf.find_func_start(pc)
        if sfn is None or sfn in seen_set:
            continue
        seen_set.add(sfn)
        send = elf.find_func_end(sfn, 160)
        scalls = [t for _, t, k in elf.extract_calls(sfn, send - sfn) if k in ("bsrf", "bsr")]
        if len(scalls) == 2 and scalls[1] == tb_set_fn and elf.func_contains_halfwords(sfn, send, (0x688d, 0x7fec)):
            for back in range(0x18, 0x64, 2):
                kfn = elf.find_func_start(sfn - back)
                if kfn is None or kfn >= sfn or kfn < sfn - 0x60:
                    continue
                kend = elf.find_func_end(kfn, 96)
                kcalls = [t for _, t, k in elf.extract_calls(kfn, kend - kfn) if k in ("bsrf", "bsr")]
                if len(kcalls) == 1 and kcalls[0] == tb_kill_fn and elf.func_contains_halfwords(kfn, kend, (0x7ff8,)):
                    timer_pairs.append((kfn, sfn))
                    break
    if not timer_pairs:
        raise SystemExit("ERROR: B1203 failed to find any CHmiTimer set/kill wrapper pair")
    uniq_pairs = sorted(set(timer_pairs))
    fn_timer_kill, fn_timer_set = uniq_pairs[0]

    layout_offs = _extract_b1203_layout_offsets(elf, bc2_va, bc2_len)

    result = {
        "arch":                   "b1203",
        "ztv_statusbar_ctrl":     ztv_sbctrl,
        "ztv_statusbar_normal":   ztv_norm,
        "ztv_statusbar_map":      ztv_map,
        "sym_ctrl_dir":           sym_ctrl_dir,
        "ztv_cgfxlabel":          ztv_lbl,
        "ztv_chmilist":           ztv_list,
        "ztv_bc2_ctrl":           ztv_bc2,
        "ztv_splitscreen_ctrl":   ztv_sc,
        "ztv_local_conn":         ztv_conn,
        "ztv_gen_msgr":           ztv_msgr,
        "ztv_chmitimer":          ztv_timer,
        "ztv_comm_adapter":       ztv_adapter,
        "ztv_cgfxlabel_words":    lbl_sz // 4,
        "ztv_bar_normal_words":   norm_main_words,
        "ztv_bar_map_words":      map_main_words,
        "fn_hmistr_ctor":         fn_hmistr_ctor,
        "fn_hmistr_dtor":         fn_hmistr_dtor,
        "fn_hmistr_isempty":      fn_hmistr_isempty,
        "fn_hmistr_assign_utf16": fn_hmistr_assign_utf16,
        "fn_astr_ctor":           fn_astr_ctor,
        "fn_astr_dtor":           fn_astr_dtor,
        "fn_ctrldir_find":        fn_ctrldir_find,
        "fn_timer_set":           fn_timer_set,
        "fn_timer_kill":          fn_timer_kill,
        "fn_bar_normal_upd_time": fn_bar_normal_upd_time,
        "fn_bar_map_upd_time":    fn_bar_map_upd_time,
        "fn_bar_trigger_upd":     fn_bar_trigger_upd,
        "fn_listlock_ctor":       fn_listlock_ctor,
        "fn_listlock_dtor":       fn_listlock_dtor,
        "fn_listcell_ctor":       fn_listcell_ctor,
        "fn_listcell_dtor":       fn_listcell_dtor,
        "fn_list_set_text":       fn_list_set_text,
        "fn_list_find_cmd":       fn_list_find_cmd,
    }
    result.update(layout_offs)
    # Optional: extract B1203/B1009 native CPxyVehicle / CPxyKombiInterface telemetry hooks
    cds = _extract_b1203_cds_hooks(elf)
    if cds:
        result.update(cds)

    for k, v in result.items():
        if k.startswith("fn_"):
            if k == "fn_fuel_get" and v == 0:
                continue
            _assert_b1203_func_text(elf, k, v)
        elif k.startswith(("ztv_", "sym_")) and not k.endswith("_words"):
            if v == 0 or (v & 3) != 0:
                raise SystemExit(f"ERROR: B1203 symbol alignment guard failed for {k}=0x{v:08x}")
    return result, len(uniq_pairs)


def _extract_b1203_cds_hooks_via_proxy_fallback(elf: HmiElf) -> dict:
    """Fallback CDS/Proxy extractor for firmware without CCdsProperty* wrappers (e.g. K10234C / B1009)."""
    required_fallback = (
        "_ZTI11CPxyVehicle",
        "_ZTI18CPxyKombiInterface",
        "_ZTV11CPxyVehicle",
        "_ZTV18CPxyKombiInterface",
        "_ZTVN11CPxyVehicle18CEngineTemperatureE",
        "_ZTVN11CPxyVehicle12CEngineSpeedE",
        "_ZTVN18CPxyKombiInterface16CRangeTankStatusE",
        "_ZTVN8CPxyBase7CFktIDsE",
    )
    if not all(s in elf.sym_by_name for s in required_fallback):
        return {}

    def v2f(va: int):
        for pva, poff, pfsz, _, _ in elf.loads:
            if pva <= va < pva + pfsz:
                return poff + (va - pva)
        return None

    out = {}
    # 1) fn_pxy_veh_get / fn_pxy_kombi_get via _ZTI* GOT references across full .text
    for key, zti in (("fn_pxy_veh_get", "_ZTI11CPxyVehicle"), ("fn_pxy_kombi_get", "_ZTI18CPxyKombiInterface")):
        cands = set()
        for pc in elf.scan_got_refs(zti):
            fn = elf.find_func_start(pc, 0x70)
            if fn is None:
                continue
            fend = elf.find_func_end(fn, 0xa0)
            if 0x30 <= (fend - fn) <= 0x90:
                fo = v2f(fn)
                if fo is not None and b"\xc6\x2f\xe6\x2f\x22\x4f" in elf.data[fo:fo + 16]:
                    cands.add(fn)
        if len(cands) != 1:
            return {}
        out[key] = next(iter(cands))

    # 2) Base-independent 0-arg sendGet from CFktIDs vptr[6] - 0x74 (verified SH-4 prologue)
    fkt_vt6 = elf.ru32(elf.sym_by_name["_ZTVN8CPxyBase7CFktIDsE"][0] + 8 + 6 * 4)
    cand_get = fkt_vt6 - 0x74
    cand_off = v2f(cand_get)
    prologue = bytes.fromhex("862fc62fe62fcbff224f")
    if cand_off is None or elf.data[cand_off:cand_off + 10] != prologue:
        return {}
    out["fn_fktids_get"] = cand_get
    out["off_pxy_fktids"] = 0x68
    out["fn_engtemp_get"] = cand_get
    out["fn_engspeed_get"] = cand_get
    out["fn_fuel_get"] = 0

    # 3) Sub-proxy member offsets via parent constructor inline refs or sub-ctor caller mov.w literals
    parent_ctors = {}
    for p_ztv in ("_ZTV11CPxyVehicle", "_ZTV18CPxyKombiInterface"):
        p_va = elf.sym_by_name[p_ztv][0]
        p_dtors = {elf.ru32(p_va + 8), elf.ru32(p_va + 12)}
        parent_ctors[p_ztv] = sorted({
            fn for pc in elf.scan_got_refs(p_ztv)
            for fn in (elf.find_func_start(pc, 0x200),)
            if fn is not None and fn not in p_dtors
        })

    sub_specs = (
        ("off_pxy_engtemp",  "_ZTVN11CPxyVehicle18CEngineTemperatureE",     "_ZTV11CPxyVehicle"),
        ("off_pxy_engspeed", "_ZTVN11CPxyVehicle12CEngineSpeedE",           "_ZTV11CPxyVehicle"),
        ("off_pxy_carspeed", "_ZTVN11CPxyVehicle10CCarSpeed2E",             "_ZTV11CPxyVehicle"),
        ("off_pxy_dyneng",   "_ZTVN11CPxyVehicle21CVehicleDynamicEngineE",  "_ZTV11CPxyVehicle"),
        ("off_pxy_fuel",     "_ZTVN18CPxyKombiInterface16CRangeTankStatusE", "_ZTV18CPxyKombiInterface"),
    )
    for key, sub_ztv, par_ztv in sub_specs:
        if sub_ztv not in elf.sym_by_name:
            continue
        s_va = elf.sym_by_name[sub_ztv][0]
        s_dtors = {elf.ru32(s_va + 8), elf.ru32(s_va + 12)}
        s_refs = elf.scan_got_refs(sub_ztv)
        sub_ctors = {
            fn for pc in s_refs
            for fn in (elf.find_func_start(pc, 0x100),)
            if fn is not None and fn not in s_dtors
        }
        found_offs = set()
        for pfn in parent_ctors[par_ztv]:
            pend = elf.find_func_end(pfn, 0x6000)
            for pc in s_refs:
                if pfn <= pc < pend:
                    for back in range(2, 0x30, 2):
                        w = elf.ru16(pc - back)
                        if (w & 0xf000) == 0x9000:
                            val = elf.ru16((pc - back) + 4 + (w & 0xff) * 2)
                            if 0x100 <= val <= 0x8000 and (val & 3) == 0:
                                found_offs.add(val)
                                break
            for cpc, ct, _ in elf.extract_calls(pfn, pend - pfn):
                if ct in sub_ctors:
                    for back in range(2, 0x20, 2):
                        w = elf.ru16(cpc - back)
                        if (w & 0xf000) == 0x9000:
                            val = elf.ru16((cpc - back) + 4 + (w & 0xff) * 2)
                            if 0x100 <= val <= 0x8000 and (val & 3) == 0:
                                found_offs.add(val)
                                break
        if not found_offs:
            all_sub_fns = {
                fn for pc in s_refs
                for fn in (elf.find_func_start(pc, 0x100),)
                if fn is not None
            }
            for sc in all_sub_fns:
                for cpc in elf.scan_direct_callers(sc):
                    for back in range(2, 0x20, 2):
                        w = elf.ru16(cpc - back)
                        if (w & 0xf000) == 0x9000:
                            val = elf.ru16((cpc - back) + 4 + (w & 0xff) * 2)
                            if 0x100 <= val <= 0x8000 and (val & 3) == 0:
                                found_offs.add(val)
                                break
        if len(found_offs) == 1:
            out[key] = next(iter(found_offs))

    core_required = (
        "fn_pxy_veh_get",
        "fn_pxy_kombi_get",
        "fn_engtemp_get",
        "fn_engspeed_get",
        "off_pxy_engtemp",
        "off_pxy_engspeed",
        "off_pxy_fuel",
    )
    if not all(k in out for k in core_required):
        return {}
    return out


def _extract_b1203_cds_hooks(elf: HmiElf) -> dict:
    """Extract optional B1203 CPxyVehicle / CPxyKombiInterface read-only getter hooks.

    Returns an empty dict if any expected CDS/Proxy symbol is missing so older
    firmware images continue to generate valid statusbar/splitscreen profiles.
    """
    required = (
        "_ZTV29CCdsPropertyEngineTemperature",
        "_ZTV3TPCILi7E29CCdsPropertyEngineTemperatureE",
        "_ZTV26CCdsPropertyEngineRPMSpeed",
        "_ZTV3TPCILi30E26CCdsPropertyEngineRPMSpeedE",
        "_ZTV22CCdsPropertyFuelStatus",
        "_ZTV3TPCILi8E22CCdsPropertyFuelStatusE",
        "_ZTI11CPxyVehicle",
        "_ZTI18CPxyKombiInterface",
    )
    if not all(s in elf.sym_by_name for s in required):
        return _extract_b1203_cds_hooks_via_proxy_fallback(elf)

    def v2f(va: int):
        for pva, poff, pfsz, _, _ in elf.loads:
            if pva <= va < pva + pfsz:
                return poff + (va - pva)
        return None

    def find_bsrfs(fn_va: int, max_bytes: int = 0x48):
        off = v2f(fn_va)
        if off is None:
            return []
        res = []
        for i in range(0, max_bytes, 2):
            w = struct.unpack_from("<H", elf.data, off + i)[0]
            if w == 0x0103:  # bsrf r1
                for back in range(2, 10, 2):
                    pw = struct.unpack_from("<H", elf.data, off + i - back)[0]
                    if (pw & 0xff00) == 0xd100:  # mov.l @(disp,pc), r1
                        lit_va = ((fn_va + i - back) & ~3) + 4 + (pw & 0xff) * 4
                        loff = v2f(lit_va)
                        if loff is None:
                            break
                        rel = struct.unpack_from("<i", elf.data, loff)[0]
                        res.append((fn_va + i, (fn_va + i + 4 + rel) & 0xffffffff))
                        break
        return res

    out = {}
    specs = (
        ("engtemp",  "_ZTV29CCdsPropertyEngineTemperature", "_ZTV3TPCILi7E29CCdsPropertyEngineTemperatureE"),
        ("engspeed", "_ZTV26CCdsPropertyEngineRPMSpeed",    "_ZTV3TPCILi30E26CCdsPropertyEngineRPMSpeedE"),
        ("fuel",     "_ZTV22CCdsPropertyFuelStatus",        "_ZTV3TPCILi8E22CCdsPropertyFuelStatusE"),
    )
    for tag, ztv_n, tpci_n in specs:
        ztv = elf.sym_by_name[ztv_n][0]
        tpci = elf.sym_by_name[tpci_n][0]
        slot8 = elf.ru32(ztv + 32)
        calls8 = find_bsrfs(slot8)
        if len(calls8) < 2:
            return {}
        fn_get = calls8[1][1]
        t_create = elf.ru32(tpci + 16)
        calls_c = find_bsrfs(t_create)
        if len(calls_c) < 2:
            return {}
        ctor = calls_c[1][1]
        coff = v2f(ctor)
        if coff is None:
            return {}
        off_sub = 0
        for i in range(0, 0x44, 2):
            w = struct.unpack_from("<H", elf.data, coff + i)[0]
            if (w & 0xff00) == 0x9100:  # mov.w @(disp,pc), r1
                lit_va = ctor + i + 4 + (w & 0xff) * 2
                loff = v2f(lit_va)
                if loff is not None:
                    off_sub = struct.unpack_from("<H", elf.data, loff)[0]
                break
        if fn_get == 0 or (fn_get & 1) != 0 or off_sub == 0 or (off_sub & 3) != 0 or off_sub > 0x10000:
            return {}
        out[f"fn_{tag}_get"] = fn_get
        out[f"off_pxy_{tag}"] = off_sub

    # Locate CPxyVehicle::getProxy and CPxyKombiInterface::getProxy via GOT entries of _ZTI*
    if 3 not in elf.dt or 5 not in elf.dt or 6 not in elf.dt or 7 not in elf.dt or 8 not in elf.dt:
        return {}
    got_base = elf.dt[3]
    rela_off = v2f(elf.dt[7])
    rela_sz = elf.dt[8]
    strtab_off = v2f(elf.dt[5])
    symtab_off = v2f(elf.dt[6])
    if None in (rela_off, strtab_off, symtab_off):
        return {}
    sym_got = {}
    for o in range(rela_off, rela_off + rela_sz, 12):
        r_off, r_info, _ = struct.unpack_from("<IIi", elf.data, o)
        sidx = r_info >> 8
        if sidx:
            st_name = struct.unpack_from("<I", elf.data, symtab_off + sidx * 16)[0]
            end = elf.data.find(b"\x00", strtab_off + st_name)
            nm = elf.data[strtab_off + st_name:end].decode("ascii", "replace")
            if nm in ("_ZTI11CPxyVehicle", "_ZTI18CPxyKombiInterface"):
                sym_got[nm] = r_off
    search_lo = v2f(0x08bd0000)
    search_hi = v2f(0x08d40000)
    if search_lo is None or search_hi is None:
        return {}
    for key, target in (("fn_pxy_veh_get", "_ZTI11CPxyVehicle"), ("fn_pxy_kombi_get", "_ZTI18CPxyKombiInterface")):
        if target not in sym_got:
            return {}
        rel = sym_got[target] - got_base
        pat = struct.pack("<i", rel)
        idx = elf.data.find(pat, search_lo, search_hi)
        if idx < 0:
            return {}
        entry_idx = elf.data.rfind(b"\xc6\x2f\xe6\x2f\x22\x4f", max(0, idx - 0x60), idx)
        if entry_idx < 0:
            return {}
        entry_va = elf.text_va + (entry_idx - elf.text_off)
        if entry_va == 0 or (entry_va & 1) != 0:
            return {}
        out[key] = entry_va
    # Optional CPxyVehicle::CCarSpeed2 offset (verified via TPC<1, CCdsPropertyCarSpeed>::create -> ctor)
    tpc_cs = "_ZTV3TPCILi1E20CCdsPropertyCarSpeedE"
    if tpc_cs in elf.sym_by_name:
        cs_create = elf.ru32(elf.sym_by_name[tpc_cs][0] + 16)
        cs_calls = find_bsrfs(cs_create)
        if len(cs_calls) >= 2:
            cs_ctor = cs_calls[1][1]
            cs_off = v2f(cs_ctor)
            if cs_off is not None:
                for i in range(0, 0x44, 2):
                    w = struct.unpack_from("<H", elf.data, cs_off + i)[0]
                    if (w & 0xff00) == 0x9100:
                        lit_va = cs_ctor + i + 4 + (w & 0xff) * 2
                        loff = v2f(lit_va)
                        if loff is not None:
                            off_cs = struct.unpack_from("<H", elf.data, loff)[0]
                            if off_cs != 0 and (off_cs & 3) == 0 and off_cs <= 0x10000:
                                out["off_pxy_carspeed"] = off_cs
                        break
    # Optional CPxyBase::CFktIDs::sendGet (verified via vt[6] - 0x74 standard SH-4 prologue)
    fkt_vt_sym = "_ZTVN8CPxyBase7CFktIDsE"
    if fkt_vt_sym in elf.sym_by_name:
        fkt_vt6 = elf.ru32(elf.sym_by_name[fkt_vt_sym][0] + 8 + 6 * 4)
        cand_get = fkt_vt6 - 0x74
        cand_off = v2f(cand_get)
        if cand_off is not None and cand_off + 10 <= len(elf.data):
            prologue = bytes.fromhex("862fc62fe62fcbff224f")
            if elf.data[cand_off:cand_off + 10] == prologue:
                out["fn_fktids_get"] = cand_get
                out["off_pxy_fktids"] = 0x68
    # Optional CPxyVehicle::CVehicleDynamicEngine offset (verified via CVehInstrumentsOfSportController)
    dyn_sym = "_ZN32CVehInstrumentsOfSportController22onVehicleDynamicEngineEP17CSvcFunctionProxy"
    if dyn_sym in elf.sym_by_name:
        dyn_va = elf.sym_by_name[dyn_sym][0]
        dyn_off = v2f(dyn_va)
        if dyn_off is not None:
            for i in range(0, 0x40, 2):
                w = struct.unpack_from("<H", elf.data, dyn_off + i)[0]
                if (w & 0xff00) == 0x9100:
                    lit_va = dyn_va + i + 4 + (w & 0xff) * 2
                    loff = v2f(lit_va)
                    if loff is not None:
                        off_dyn = struct.unpack_from("<H", elf.data, loff)[0]
                        if 0 < off_dyn < 0x6000 and (off_dyn & 3) == 0:
                            out["off_pxy_dyneng"] = off_dyn
                    break
    return out


def format_ini_b1203(name: str, build_str: str, sha256: str, res: dict, timer_pair_count: int) -> str:
    lines = [
        "# BMW CIC.C1A (B1203) Sport Data HMI Profile (auto-generated by tools/gen_hmi_profile.py)",
        f"# Timer wrapper pairs found: {timer_pair_count} (selected lowest-address canonical template instantiation)",
        "# Note: sha256 reflects the input binary; extracting HmiMain from fs0.img omits trailing ELF section",
        "#       headers so its hash differs from a standalone HmiMain file (runtime matches the 12 symbols below).",
        f"[profile:{name}]",
        f"name={name}",
        f"build={build_str}",
        f"sha256={sha256}",
        "arch=b1203",
        "",
        "# 11+1 exported symbols used for strict runtime firmware fingerprint matching",
        f"ztv_statusbar_ctrl=0x{res['ztv_statusbar_ctrl']:08x}",
        f"ztv_statusbar_normal=0x{res['ztv_statusbar_normal']:08x}",
        f"ztv_statusbar_map=0x{res['ztv_statusbar_map']:08x}",
        f"sym_ctrl_dir=0x{res['sym_ctrl_dir']:08x}",
        f"ztv_cgfxlabel=0x{res['ztv_cgfxlabel']:08x}",
        f"ztv_chmilist=0x{res['ztv_chmilist']:08x}",
        f"ztv_bc2_ctrl=0x{res['ztv_bc2_ctrl']:08x}",
        f"ztv_splitscreen_ctrl=0x{res['ztv_splitscreen_ctrl']:08x}",
        f"ztv_local_conn=0x{res['ztv_local_conn']:08x}",
        f"ztv_gen_msgr=0x{res['ztv_gen_msgr']:08x}",
        f"ztv_chmitimer=0x{res['ztv_chmitimer']:08x}",
        f"ztv_comm_adapter=0x{res['ztv_comm_adapter']:08x}",
        "",
        "# Unexported internal functions (B1203)",
        f"fn_hmistr_ctor=0x{res['fn_hmistr_ctor']:08x}",
        f"fn_hmistr_dtor=0x{res['fn_hmistr_dtor']:08x}",
        f"fn_hmistr_isempty=0x{res['fn_hmistr_isempty']:08x}",
        f"fn_hmistr_assign_utf16=0x{res['fn_hmistr_assign_utf16']:08x}",
        f"fn_astr_ctor=0x{res['fn_astr_ctor']:08x}",
        f"fn_astr_dtor=0x{res['fn_astr_dtor']:08x}",
        f"fn_ctrldir_find=0x{res['fn_ctrldir_find']:08x}",
        f"fn_timer_set=0x{res['fn_timer_set']:08x}",
        f"fn_timer_kill=0x{res['fn_timer_kill']:08x}",
        f"fn_bar_normal_upd_time=0x{res['fn_bar_normal_upd_time']:08x}",
        f"fn_bar_map_upd_time=0x{res['fn_bar_map_upd_time']:08x}",
        f"fn_bar_trigger_upd=0x{res['fn_bar_trigger_upd']:08x}",
        f"fn_listlock_ctor=0x{res['fn_listlock_ctor']:08x}",
        f"fn_listlock_dtor=0x{res['fn_listlock_dtor']:08x}",
        f"fn_listcell_ctor=0x{res['fn_listcell_ctor']:08x}",
        f"fn_listcell_dtor=0x{res['fn_listcell_dtor']:08x}",
        "",
        "# Vtable cross-check addresses",
        f"fn_list_set_text=0x{res['fn_list_set_text']:08x}",
        f"fn_list_find_cmd=0x{res['fn_list_find_cmd']:08x}",
        "",
        "# Vtable sizes, slots & object offsets (strictly verified against C1A binary layout)",
        f"ztv_cgfxlabel_words={res['ztv_cgfxlabel_words']}",
        f"ztv_bar_normal_words={res['ztv_bar_normal_words']}",
        f"ztv_bar_map_words={res['ztv_bar_map_words']}",
        "vt_bar_init=22",
        "vt_bar_update=28",
        "vt_comp_getpeer=48",
        "vt_list_isvis1=11",
        "vt_list_isvis2=25",
        "vt_list_lock=55",
        "vt_list_settext=58",
        "vt_list_findcmd=74",
        "off_app_conn=68",
        "off_conn_adapter=4",
        f"off_adapter_msgr={res['off_adapter_msgr']}",
        "off_msgr_pu=24",
        "off_msgr_pu_alt=20",
        f"off_pu_timer={res['off_pu_timer']}",
        f"off_sbctrl_norm={res['off_sbctrl_norm']}",
        f"off_sbctrl_map={res['off_sbctrl_map']}",
        f"off_sbctrl_active={res['off_sbctrl_active']}",
        "off_bar_timedata=0x278",
        "off_bar_norm_ampm=0xb38",
        "off_bar_map_ampm=0xc60",
        "off_map_ampm_cache=0x14f0",
        f"off_sc_optlist={res['off_sc_optlist']}",
        f"off_bc2_list={res['off_bc2_list']}",
        "split_cmd_id=12",
    ]
    cds_keys = (
        "fn_pxy_veh_get",
        "fn_pxy_kombi_get",
        "fn_engtemp_get",
        "fn_engspeed_get",
        "off_pxy_engtemp",
        "off_pxy_engspeed",
        "off_pxy_fuel",
    )
    if all(k in res for k in cds_keys):
        lines.extend([
            "",
            "# Optional native CPxyVehicle / CPxyKombiInterface read-only telemetry hooks",
            f"fn_pxy_veh_get=0x{res['fn_pxy_veh_get']:08x}",
            f"fn_pxy_kombi_get=0x{res['fn_pxy_kombi_get']:08x}",
            f"fn_engtemp_get=0x{res['fn_engtemp_get']:08x}",
            f"fn_engspeed_get=0x{res['fn_engspeed_get']:08x}",
            f"fn_fuel_get=0x{res.get('fn_fuel_get', 0):08x}",
            f"off_pxy_engtemp=0x{res['off_pxy_engtemp']:x}",
            f"off_pxy_engspeed=0x{res['off_pxy_engspeed']:x}",
            f"off_pxy_fuel=0x{res['off_pxy_fuel']:x}",
        ])
        if "off_pxy_carspeed" in res:
            lines.append(f"off_pxy_carspeed=0x{res['off_pxy_carspeed']:x}")
        if "fn_fktids_get" in res:
            lines.append(f"fn_fktids_get=0x{res['fn_fktids_get']:08x}")
        if "off_pxy_fktids" in res:
            lines.append(f"off_pxy_fktids=0x{res['off_pxy_fktids']:x}")
        if "off_pxy_dyneng" in res:
            lines.append(f"off_pxy_dyneng=0x{res['off_pxy_dyneng']:x}")
    lines.append("")
    return "\n".join(lines)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("hmimain", type=Path, help="Path to extracted CIC HmiMain ELF binary or fs0.img")
    ap.add_argument("-o", "--output", type=Path, default=None, help="Output hmi_profile.ini path")
    ap.add_argument("--append", action="store_true", help="Append section to output file instead of overwriting")
    ap.add_argument("--name", default=None, help="Custom profile section name")
    ap.add_argument("--verify-b0909", action="store_true", help="Verify exact match against B0909 reference addresses")
    ap.add_argument("--verify-b1203", action="store_true", help="Verify exact match against B1203 (CIC.C1A) reference addresses")
    args = ap.parse_args()

    elf = HmiElf(args.hmimain)
    build_str = elf.extract_build_str()
    name = args.name or sanitize_profile_name(build_str)

    is_b0909_family = "_ZN16CPeerL6StatusBar16m_activStatusBarE" in elf.sym_by_name
    is_b1203_family = (not is_b0909_family) and all(s in elf.sym_by_name for s in B1203_REQUIRED_SYMS)

    if is_b1203_family or args.verify_b1203:
        if not is_b1203_family:
            raise SystemExit("ERROR: --verify-b1203 requested but input lacks required CIC.C1A B1203 symbols")
        res, pair_count = analyze_b1203_hmimain(elf)
        if args.verify_b1203:
            mismatches = []
            equiv_notes = []
            for k, ref in B1203_REF.items():
                got = res.get(k)
                if got != ref:
                    if k in ("fn_timer_set", "fn_timer_kill") and got is not None:
                        got_calls = [t for _, t, kind in elf.extract_calls(got, 160) if kind in ("bsrf", "bsr")]
                        ref_calls = [t for _, t, kind in elf.extract_calls(ref, 160) if kind in ("bsrf", "bsr")]
                        got_head = elf.text[got - elf.text_va:got - elf.text_va + 16]
                        ref_head = elf.text[ref - elf.text_va:ref - elf.text_va + 16]
                        if got_calls == ref_calls and got_head == ref_head:
                            equiv_notes.append(f"{k}: 0x{got:08x} == isomorphic template clone of 0x{ref:08x}")
                            continue
                    mismatches.append((k, hex(ref), hex(got) if got is not None else "None"))
            if mismatches:
                print("FAIL: B1203 verification mismatches:")
                for k, ref_s, got_s in mismatches:
                    print(f"  {k:24s}: expected {ref_s}, got {got_s}")
                raise SystemExit(1)
            print(f"PASS: 100% exact/isomorphic match on all {len(B1203_REF)} B1203 (CIC.C1A) symbols, sizes & functions! (timer_pairs={pair_count})")
            for n in equiv_notes:
                print(f"  NOTE: {n}")
        ini_text = format_ini_b1203(name, build_str, elf.sha256, res, pair_count)
    else:
        res, pair_count = analyze_hmimain(elf)
        if args.verify_b0909:
            mismatches = []
            equiv_notes = []
            for k, ref in B0909_REF.items():
                got = res.get(k)
                if got != ref:
                    if k in ("fn_timer_set", "fn_timer_kill") and got is not None:
                        got_calls = [t for _, t, kind in elf.extract_calls(got, 160) if kind in ("bsrf", "bsr")]
                        ref_calls = [t for _, t, kind in elf.extract_calls(ref, 160) if kind in ("bsrf", "bsr")]
                        got_head = elf.text[got - elf.text_va:got - elf.text_va + 16]
                        ref_head = elf.text[ref - elf.text_va:ref - elf.text_va + 16]
                        if got_calls == ref_calls and got_head == ref_head:
                            equiv_notes.append(f"{k}: 0x{got:08x} == isomorphic template clone of 0x{ref:08x}")
                            continue
                    mismatches.append((k, hex(ref), hex(got) if got is not None else "None"))
            if mismatches:
                print("FAIL: B0909 verification mismatches:")
                for k, ref_s, got_s in mismatches:
                    print(f"  {k:22s}: expected {ref_s}, got {got_s}")
                raise SystemExit(1)
            print(f"PASS: 100% exact/isomorphic match on all {len(B0909_REF)} B0909 symbols & functions! (timer_pairs={pair_count})")
            for n in equiv_notes:
                print(f"  NOTE: {n}")
        ini_text = format_ini(name, build_str, elf.sha256, res, pair_count)

    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        if args.append and args.output.exists():
            prev = args.output.read_text(encoding="utf-8")
            sep = "\n" if prev.endswith("\n") else "\n\n"
            args.output.write_text(prev + sep + ini_text, encoding="utf-8")
        else:
            args.output.write_text(ini_text, encoding="utf-8")
        print(f"OK: wrote profile [{name}] to {args.output}")
    else:
        print(ini_text, end="")


if __name__ == "__main__":
    main()
