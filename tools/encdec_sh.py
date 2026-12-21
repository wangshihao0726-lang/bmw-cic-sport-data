#!/usr/bin/env python3
"""BMW CIC copie_scr.sh 字节级兼容 PRNG 异或编解码器。

与上游 cic-plugin-framework/tools/encdec_sh.py 及实车 fs0.img 行为一致。
编解码使用同一操作；不提供签名校验功能。
"""
import argparse
from pathlib import Path

INITIAL_SEED = 0x001BE3AC
MASK32 = 0xFFFFFFFF


def transform(data: bytes) -> bytes:
    seed = INITIAL_SEED

    def prng_rand() -> int:
        nonlocal seed
        previous = seed
        r1 = ((seed >> 1) | (seed << 31)) & MASK32
        r3 = (((r1 >> 16) & 0xFF) + r1) & MASK32
        r1 = ((r3 >> 8) & 0xFF) << 16
        seed = (r3 - r1) & MASK32
        return previous

    prng_rand()  # 与原版 C++ EncDecSH 一致：丢弃首次返回值。
    return bytes(value ^ (prng_rand() & 0xFF) for value in data)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    if args.input.resolve() == args.output.resolve():
        parser.error("输入与输出文件不能相同。")
    try:
        args.output.write_bytes(transform(args.input.read_bytes()))
    except OSError as exc:
        parser.exit(1, f"Error: {exc}\n")


if __name__ == "__main__":
    main()
