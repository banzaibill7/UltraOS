#!/usr/bin/env python3
"""Gera cabecalho C com fontes bitmap anti-aliased (alpha 8-bit) para o UltraOS.

Uso:
  python3 tools/build/gen-font-header.py out/ultraos_font.h
"""

import os
import sys
from PIL import Image, ImageDraw, ImageFont

EXTRA_CHARS = "ÁÀÂÃÉÊÍÓÔÕÚÇáàâãéêíóôõúç°·—•★☆✓×←→↑↓▶"

SANS_BOLD_CANDIDATES = [
    "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf",
    "/usr/share/fonts/truetype/freefont/FreeSansBold.ttf",
]

MONO_BOLD_CANDIDATES = [
    "/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationMono-Bold.ttf",
    "/usr/share/fonts/truetype/freefont/FreeMonoBold.ttf",
]

SANS_REG_CANDIDATES = [
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
    "/usr/share/fonts/truetype/freefont/FreeSans.ttf",
]


def find_font(candidates, label):
    for path in candidates:
        if os.path.isfile(path):
            return path
    raise FileNotFoundError(f"Fonte TrueType ausente para {label}: {candidates}")


def build_codepoints():
    cps = list(range(0x20, 0x7F))
    for ch in EXTRA_CHARS:
        cp = ord(ch)
        if cp not in cps:
            cps.append(cp)
    cps.sort()
    return cps


def rasterize_font(font_path, size, codepoints):
    font = ImageFont.truetype(font_path, size)
    ascent, descent = font.getmetrics()
    line_height = ascent + descent

    glyphs = []
    bitmap = bytearray()

    for cp in codepoints:
        ch = chr(cp)
        xadvance = max(1, int(round(font.getlength(ch))))
        bbox = font.getbbox(ch, anchor="la")
        if bbox is None or bbox[2] <= bbox[0] or bbox[3] <= bbox[1]:
            glyphs.append((cp, 0, 0, 0, 0, xadvance, len(bitmap)))
            continue

        left, top, right, bottom = bbox
        w = right - left
        h = bottom - top

        img = Image.new("L", (w + 4, h + 4), 0)
        draw = ImageDraw.Draw(img)
        draw.text((2 - left, 2 - top), ch, font=font, fill=255, anchor="la")
        crop = img.crop((2, 2, 2 + w, 2 + h))

        offset = len(bitmap)
        bitmap.extend(crop.tobytes())
        glyphs.append((cp, left, top, w, h, xadvance, offset))

    return ascent, descent, line_height, glyphs, bytes(bitmap)


def emit_bytes(fh, data, name):
    fh.write(f"static const uint8_t {name}[{len(data)}] = {{\n")
    for i in range(0, len(data), 16):
        chunk = data[i : i + 16]
        line = ", ".join(f"0x{b:02x}" for b in chunk)
        fh.write(f"    {line},\n")
    fh.write("};\n\n")


def emit_font(fh, sym_prefix, font_path, size, codepoints):
    ascent, descent, line_h, glyphs, bitmap = rasterize_font(font_path, size, codepoints)
    emit_bytes(fh, bitmap, f"{sym_prefix}_DATA")

    fh.write(f"static const uf_glyph_t {sym_prefix}_GLYPHS[{len(glyphs)}] = {{\n")
    for cp, xoff, yoff, w, h, xadv, off in glyphs:
        fh.write(f"    {{ 0x{cp:04x}u, {xoff}, {yoff}, {w}, {h}, {xadv}, {off}u }},\n")
    fh.write("};\n\n")

    fh.write(f"static const uf_font_t {sym_prefix} = {{\n")
    fh.write(f"    {size}, {ascent}, {descent}, {line_h}, {len(glyphs)},\n")
    fh.write(f"    {sym_prefix}_GLYPHS, {sym_prefix}_DATA\n")
    fh.write("};\n\n")
    return len(bitmap), len(glyphs)


def main():
    if len(sys.argv) != 2:
        print(f"Uso: {sys.argv[0]} <saida.h>", file=sys.stderr)
        return 1

    out_path = sys.argv[1]
    out_dir = os.path.dirname(os.path.abspath(out_path))
    os.makedirs(out_dir, exist_ok=True)

    sans_bold = find_font(SANS_BOLD_CANDIDATES, "Sans Bold")
    mono_bold = find_font(MONO_BOLD_CANDIDATES, "Mono Bold")
    sans_reg = find_font(SANS_REG_CANDIDATES, "Sans Regular")
    mono_reg_candidates = [
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf",
        "/usr/share/fonts/truetype/freefont/FreeMono.ttf",
    ]
    mono_reg = find_font(mono_reg_candidates, "Mono Regular")

    codepoints = build_codepoints()

    with open(out_path, "w", encoding="utf-8") as fh:
        fh.write("/* Gerado automaticamente por tools/build/gen-font-header.py — nao editar */\n")
        fh.write("#ifndef ULTRAOS_FONT_H\n")
        fh.write("#define ULTRAOS_FONT_H\n\n")
        fh.write("#include <stdint.h>\n\n")
        fh.write("typedef struct {\n")
        fh.write("    uint32_t codepoint;\n")
        fh.write("    int16_t xoff;\n")
        fh.write("    int16_t yoff;\n")
        fh.write("    uint16_t w;\n")
        fh.write("    uint16_t h;\n")
        fh.write("    int16_t xadvance;\n")
        fh.write("    uint32_t offset;\n")
        fh.write("} uf_glyph_t;\n\n")
        fh.write("typedef struct {\n")
        fh.write("    int size;\n")
        fh.write("    int ascent;\n")
        fh.write("    int descent;\n")
        fh.write("    int line_height;\n")
        fh.write("    int glyph_count;\n")
        fh.write("    const uf_glyph_t *glyphs;\n")
        fh.write("    const uint8_t *data;\n")
        fh.write("} uf_font_t;\n\n")

        specs = [
            ("UF_XL", sans_bold, 44),
            ("UF_LG", sans_bold, 34),
            ("UF_MD", sans_bold, 24),
            ("UF_SM", mono_bold, 19),
            ("UF_OLED", sans_reg, 52),
            ("UF_OLED_SM", sans_reg, 36),
            ("UF_REG", sans_reg, 24),
            ("UF_MONO", mono_reg, 20),
        ]
        total_bytes = 0
        for sym, path, sz in specs:
            nbytes, nglyphs = emit_font(fh, sym, path, sz, codepoints)
            total_bytes += nbytes
            print(f"[OK] fonte {sym}: {os.path.basename(path)} {sz}px ({nglyphs} glifos, {nbytes} B)")

        fh.write("#endif /* ULTRAOS_FONT_H */\n")

    print(f"[OK] cabecalho gerado: {out_path} ({total_bytes} B de bitmaps)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
