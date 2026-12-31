#!/usr/bin/env python3
"""Empacotador e verificador puro Python 3 de imagens U-Boot legacy (uImage).

Suporta:
  - script  <in.cmd> <out.scr> [--name NAME]
  - ramdisk <in.cpio.gz> <out.uimg> [--name NAME]
  - verify  <file>
"""

import argparse
import struct
import sys
import time
import zlib

IH_MAGIC = 0x27051956
IH_OS_LINUX = 5
IH_ARCH_ARM = 2
IH_ARCH_ARM64 = 22
IH_TYPE_RAMDISK = 3
IH_TYPE_SCRIPT = 6
IH_COMP_NONE = 0

HEADER_FMT = ">7I4B32s"
HEADER_SIZE = struct.calcsize(HEADER_FMT)  # 64 bytes

TYPE_NAMES = {
    IH_TYPE_RAMDISK: "RAMDisk Image",
    IH_TYPE_SCRIPT: "Script",
}


def crc32_u32(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def validate_uboot_script(text: str, source_name: str) -> None:
    """Rejeita apostrofos fora de linhas de comentario # (trava o U-Boot 2017.09)."""
    for lineno, raw_line in enumerate(text.splitlines(), start=1):
        stripped = raw_line.lstrip()
        if stripped.startswith("#"):
            continue
        if "'" in raw_line:
            raise ValueError(
                f"{source_name}:{lineno}: apostrofo (') proibido fora de comentarios # "
                "(pode travar o shell hush do U-Boot 2017.09 no logo): "
                f"{raw_line}"
            )


def build_legacy_image(
    payload: bytes,
    ih_type: int,
    name: str,
    ih_os: int = IH_OS_LINUX,
    ih_arch: int = IH_ARCH_ARM64,
    ih_comp: int = IH_COMP_NONE,
    load_addr: int = 0,
    entry_addr: int = 0,
) -> bytes:
    timestamp = int(time.time())
    dcrc = crc32_u32(payload)
    name_bytes = name.encode("ascii", errors="replace")[:32].ljust(32, b"\x00")

    header_no_hcrc = struct.pack(
        HEADER_FMT,
        IH_MAGIC,
        0,
        timestamp,
        len(payload),
        load_addr,
        entry_addr,
        dcrc,
        ih_os,
        ih_arch,
        ih_type,
        ih_comp,
        name_bytes,
    )
    hcrc = crc32_u32(header_no_hcrc)
    header = struct.pack(
        HEADER_FMT,
        IH_MAGIC,
        hcrc,
        timestamp,
        len(payload),
        load_addr,
        entry_addr,
        dcrc,
        ih_os,
        ih_arch,
        ih_type,
        ih_comp,
        name_bytes,
    )
    return header + payload


def cmd_script(args: argparse.Namespace) -> int:
    with open(args.input, "r", encoding="utf-8") as fh:
        raw_text = fh.read()
    # Normaliza finais de linha para LF (Unix) e garante quebra de linha final
    text = raw_text.replace("\r\n", "\n").replace("\r", "\n")
    if not text.endswith("\n"):
        text += "\n"
    validate_uboot_script(text, args.input)
    body = text.encode("utf-8")
    # Multi-file script payload identico ao boot.scr stock: [uint32 len][0xFFFFFFFF][bytes]
    payload = struct.pack(">2I", len(body), 0xFFFFFFFF) + body
    image = build_legacy_image(payload, IH_TYPE_SCRIPT, args.name, ih_arch=IH_ARCH_ARM)
    with open(args.output, "wb") as fh:
        fh.write(image)
    print(f"[OK] script gerado: {args.output} ({len(image)} bytes, name='{args.name}')")
    return 0


def cmd_ramdisk(args: argparse.Namespace) -> int:
    with open(args.input, "rb") as fh:
        payload = fh.read()
    if not payload:
        raise ValueError(f"{args.input}: arquivo vazio")
    # IH_COMP_NONE: o proprio kernel Linux descomprime o .cpio.gz
    image = build_legacy_image(payload, IH_TYPE_RAMDISK, args.name, ih_comp=IH_COMP_NONE)
    with open(args.output, "wb") as fh:
        fh.write(image)
    print(f"[OK] ramdisk gerado: {args.output} ({len(image)} bytes, name='{args.name}')")
    return 0


def cmd_verify(args: argparse.Namespace) -> int:
    with open(args.file, "rb") as fh:
        blob = fh.read()
    if len(blob) < HEADER_SIZE:
        print(f"[ERRO] {args.file}: menor que 64 bytes ({len(blob)})", file=sys.stderr)
        return 1

    header = blob[:HEADER_SIZE]
    payload = blob[HEADER_SIZE:]
    (
        magic,
        hcrc,
        timestamp,
        size,
        load_addr,
        entry_addr,
        dcrc,
        ih_os,
        ih_arch,
        ih_type,
        ih_comp,
        name_bytes,
    ) = struct.unpack(HEADER_FMT, header)

    if magic != IH_MAGIC:
        print(f"[ERRO] magic invalido: 0x{magic:08x} (esperado 0x{IH_MAGIC:08x})", file=sys.stderr)
        return 1

    header_zero = header[:4] + b"\x00\x00\x00\x00" + header[8:]
    calc_hcrc = crc32_u32(header_zero)
    if calc_hcrc != hcrc:
        print(f"[ERRO] CRC32 do cabecalho invalido: 0x{calc_hcrc:08x} != 0x{hcrc:08x}", file=sys.stderr)
        return 1

    if size != len(payload):
        print(f"[ERRO] tamanho de payload divergente: header={size}, real={len(payload)}", file=sys.stderr)
        return 1

    calc_dcrc = crc32_u32(payload)
    if calc_dcrc != dcrc:
        print(f"[ERRO] CRC32 dos dados invalido: 0x{calc_dcrc:08x} != 0x{dcrc:08x}", file=sys.stderr)
        return 1

    if ih_type == IH_TYPE_SCRIPT:
        if len(payload) < 8:
            print("[ERRO] payload de script curto demais", file=sys.stderr)
            return 1
        slen, term = struct.unpack(">2I", payload[:8])
        if term not in (0, 0xFFFFFFFF) or 8 + slen != len(payload):
            print(f"[ERRO] tabela de tamanhos de script invalida: slen={slen}, term=0x{term:08x}", file=sys.stderr)
            return 1
        validate_uboot_script(payload[8:].decode("utf-8", errors="replace"), args.file)

    name = name_bytes.split(b"\x00", 1)[0].decode("ascii", errors="replace")
    tname = TYPE_NAMES.get(ih_type, f"type={ih_type}")
    print(
        f"[OK] {args.file}: '{name}' | {tname} | os={ih_os} arch={ih_arch} comp={ih_comp} "
        f"| size={size} | hcrc=0x{hcrc:08x} dcrc=0x{dcrc:08x} | ts={timestamp} load=0x{load_addr:x} ep=0x{entry_addr:x}"
    )
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="UltraOS U-Boot legacy image tool")
    sub = parser.add_subparsers(dest="command", required=True)

    p_script = sub.add_parser("script", help="Empacota boot.cmd em boot.scr")
    p_script.add_argument("input")
    p_script.add_argument("output")
    p_script.add_argument("--name", default="UltraOS boot script")
    p_script.set_defaults(func=cmd_script)

    p_rd = sub.add_parser("ramdisk", help="Empacota .cpio.gz em initrd.uimg (IH_COMP_NONE)")
    p_rd.add_argument("input")
    p_rd.add_argument("output")
    p_rd.add_argument("--name", default="UltraOS initrd a0.1")
    p_rd.set_defaults(func=cmd_ramdisk)

    p_ver = sub.add_parser("verify", help="Valida magic, tipo e CRC32 de um uImage")
    p_ver.add_argument("file")
    p_ver.set_defaults(func=cmd_verify)

    args = parser.parse_args()
    try:
        return args.func(args)
    except ValueError as exc:
        print(f"[ERRO] {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
