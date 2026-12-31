#!/usr/bin/env python3
"""Gera assets anodizados 2x supersampled (RGBA little-endian 0xAARRGGBB)
para o shell UltraOS 0.4.5 usando apenas Python stdlib + Pillow.

Uso:
  python3 tools/build/gen-ui-assets.py out/ultraos_ui_assets.h out/ultraos_ui_assets.bin
"""

import math
import os
import random
import struct
import sys
from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

SANS_BOLD = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"
SANS_REG = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"

PLATFORM_IDS = [
    "gb", "gbc", "gba", "nds", "gamegear", "psp",
    "pcengine", "nes", "snes", "n64",
    "mastersystem", "megadrive", "segacd", "sega32x", "saturn", "dreamcast",
    "neogeo", "psx", "fbneo", "pico8",
]


def clamp(v, lo=0, hi=255):
    return lo if v < lo else (hi if v > hi else int(v))


def lerp(a, b, t):
    return a + (b - a) * t


def lerp_rgb(c0, c1, t):
    return (
        clamp(lerp(c0[0], c1[0], t)),
        clamp(lerp(c0[1], c1[1], t)),
        clamp(lerp(c0[2], c1[2], t)),
    )


def pil_to_u32_bytes(img):
    """Converte PIL RGBA -> bytes little-endian compatíveis com uint32_t 0xAARRGGBB."""
    r, g, b, a = img.convert("RGBA").split()
    return Image.merge("RGBA", (b, g, r, a)).tobytes()


def quantize_rgba_256(img):
    """Quantiza imagem RGBA em paleta de 256 entradas 0xAARRGGBB + indices uint8."""
    im = img.convert("RGBA")
    q = im.quantize(colors=256, method=Image.Quantize.FASTOCTREE, dither=Image.Dither.NONE)
    raw_pal = q.getpalette("RGBA") or []
    pal = bytearray()
    n_entries = len(raw_pal) // 4
    for i in range(256):
        if i < n_entries:
            r, g, b, a = raw_pal[i * 4 : i * 4 + 4]
        else:
            r = g = b = a = 0
        # Mantem transparencia total limpa para indices vazios
        if a < 4:
            r = g = b = a = 0
        val = (a << 24) | (r << 16) | (g << 8) | b
        pal.extend(struct.pack("<I", val))
    return bytes(pal), q.tobytes()


def brushed_grad(w, h, top_rgb, bot_rgb, grain_amp=4.0, seed=7, horizontal=True):
    """Gera textura de aluminio anodizado escovado com micro-grao."""
    rng = random.Random(seed)
    img = Image.new("RGBA", (w, h))
    px = img.load()
    if horizontal:
        for y in range(h):
            t = y / max(1, h - 1)
            br, bg, bb = lerp_rgb(top_rgb, bot_rgb, t)
            streak = rng.gauss(0.0, grain_amp)
            if y % 3 == 0:
                streak += grain_amp * 0.45
            elif y % 5 == 0:
                streak -= grain_amp * 0.35
            r0 = clamp(br + streak)
            g0 = clamp(bg + streak)
            b0 = clamp(bb + streak)
            # Variacao suave ao longo de X (quase imperceptivel, evita aspecto plano)
            row = px
            for x in range(w):
                nx = (x / max(1, w - 1)) - 0.5
                sh = (1.0 - nx * nx * 0.22) * 1.04 - 0.04
                wob = ((x * 17 + y * 31) % 7 - 3) * 0.35
                row[x, y] = (
                    clamp(r0 * sh + wob),
                    clamp(g0 * sh + wob),
                    clamp(b0 * sh + wob),
                    255,
                )
    else:
        for y in range(h):
            t = y / max(1, h - 1)
            br, bg, bb = lerp_rgb(top_rgb, bot_rgb, t)
            for x in range(w):
                px[x, y] = (br, bg, bb, 255)
    return img


def rounded_mask(w, h, r):
    m = Image.new("L", (w, h), 0)
    d = ImageDraw.Draw(m)
    d.rounded_rectangle((0, 0, w - 1, h - 1), radius=r, fill=255)
    return m


def add_drop_shadow(canvas, shape_box, radius, ox, oy, blur, alpha):
    x0, y0, x1, y1 = shape_box
    sh = Image.new("RGBA", canvas.size, (0, 0, 0, 0))
    d = ImageDraw.Draw(sh)
    d.rounded_rectangle((x0 + ox, y0 + oy, x1 + ox, y1 + oy), radius=radius, fill=(4, 5, 7, alpha))
    sh = sh.filter(ImageFilter.GaussianBlur(blur))
    canvas.alpha_composite(sh)


def draw_bevel_border(img, box, radius, top_col, bot_col, side_col, width=2):
    """Desenha aro metalico chanfrado com luz vinda do topo-esquerda."""
    x0, y0, x1, y1 = box
    w, h = img.size
    outer = Image.new("L", (w, h), 0)
    ImageDraw.Draw(outer).rounded_rectangle(box, radius=radius, fill=255)
    inner = Image.new("L", (w, h), 0)
    ir = max(1, radius - width)
    ImageDraw.Draw(inner).rounded_rectangle((x0 + width, y0 + width, x1 - width, y1 - width), radius=ir, fill=255)
    ring = ImageChops.subtract(outer, inner)

    grad = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    gd = ImageDraw.Draw(grad)
    bh = max(1, y1 - y0)
    for y in range(max(0, y0), min(h, y1 + 1)):
        t = (y - y0) / bh
        if t < 0.22:
            c = lerp_rgb(top_col, side_col, t / 0.22)
        elif t < 0.78:
            c = lerp_rgb(side_col, bot_col, (t - 0.22) / 0.56 * 0.65)
        else:
            c = lerp_rgb(side_col, bot_col, 0.65 + (t - 0.78) / 0.22 * 0.35)
        gd.line((x0, y, x1, y), fill=(c[0], c[1], c[2], 255))
    img.paste(grad, (0, 0), ring)


def draw_screw(draw_img, cx, cy, rad, slotted=True, angle_deg=35):
    """Desenha rebite/parafuso metalico rebaixado em 2x."""
    w, h = draw_img.size
    ov = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    d = ImageDraw.Draw(ov)
    # Cavidade escura + aro chanfrado
    d.ellipse((cx - rad - 2, cy - rad - 2, cx + rad + 2, cy + rad + 2), fill=(10, 12, 14, 210))
    d.ellipse((cx - rad - 1, cy - rad - 1, cx + rad + 1, cy + rad + 1), outline=(140, 148, 158, 110), width=1)
    # Cabeca metalica com gradiente TL -> BR
    for r in range(rad, 0, -1):
        t = 1.0 - (r / rad)
        off_x = -int(t * rad * 0.35)
        off_y = -int(t * rad * 0.35)
        v = clamp(52 + t * 92)
        d.ellipse((cx + off_x - r, cy + off_y - r, cx + off_x + r, cy + off_y + r), fill=(v, v + 3, v + 7, 255))
    # Catch-light superior esquerdo
    hr = max(2, rad // 3)
    d.ellipse((cx - rad // 2 - hr // 2, cy - rad // 2 - hr // 2,
               cx - rad // 2 + hr, cy - rad // 2 + hr), fill=(210, 218, 228, 190))
    if slotted:
        ang = math.radians(angle_deg)
        dx = math.cos(ang) * rad * 0.72
        dy = math.sin(ang) * rad * 0.72
        d.line((cx - dx, cy - dy, cx + dx, cy + dy), fill=(18, 20, 24, 225), width=max(2, rad // 3))
        d.line((cx - dx, cy - dy + 1, cx + dx, cy + dy + 1), fill=(155, 162, 172, 100), width=1)
    draw_img.alpha_composite(ov)


def make_ultraos_badge():
    """Placa de aluminio escovado prata-titanio com 4 rebites e texto ULTRAOS gravado."""
    W, H = 366, 120
    S = 2
    cw, ch = W * S, H * S
    canvas = Image.new("RGBA", (cw, ch), (0, 0, 0, 0))
    bx0, by0, bx1, by1 = 19 * S, 16 * S, 347 * S, 100 * S
    pw, ph = bx1 - bx0, by1 - by0
    rad = 12 * S

    add_drop_shadow(canvas, (bx0, by0, bx1, by1), rad, 0, 6 * S, 7 * S, 185)
    # Contorno escuro externo (encaixe mecanico)
    ImageDraw.Draw(canvas).rounded_rectangle((bx0 - 2, by0 - 2, bx1 + 2, by1 + 2), radius=rad + 2, fill=(10, 12, 14, 245))

    plate = brushed_grad(pw, ph, (148, 154, 162), (96, 102, 110), grain_amp=5.2, seed=11)
    mask = rounded_mask(pw, ph, rad)
    # Leve reflexo diagonal sutil
    sheen = Image.new("RGBA", (pw, ph), (0, 0, 0, 0))
    sd = ImageDraw.Draw(sheen)
    sd.polygon([(0, 0), (int(pw * 0.48), 0), (int(pw * 0.24), ph), (0, ph)], fill=(255, 255, 255, 22))
    plate.alpha_composite(sheen)
    canvas.paste(plate, (bx0, by0), mask)

    # Chanfros duplos
    draw_bevel_border(canvas, (bx0, by0, bx1, by1), rad, (220, 226, 234), (36, 40, 46), (118, 124, 134), width=2 * S)
    draw_bevel_border(canvas, (bx0 + 2 * S, by0 + 2 * S, bx1 - 2 * S, by1 - 2 * S), rad - 2 * S,
                      (190, 196, 204), (62, 68, 76), (110, 116, 124), width=S)

    # 4 rebites chanfrados nos cantos
    for (rx, ry, ang) in [
        (bx0 + 18 * S, by0 + 18 * S, 30),
        (bx1 - 18 * S, by0 + 18 * S, -35),
        (bx0 + 18 * S, by1 - 18 * S, -20),
        (bx1 - 18 * S, by1 - 18 * S, 48),
    ]:
        draw_screw(canvas, rx, ry, 6 * S, slotted=True, angle_deg=ang)

    # Texto ULTRAOS gravado / estampado em grafite escuro com catch-light inferior
    font = ImageFont.truetype(SANS_BOLD, 42 * S)
    txt = "ULTRAOS"
    bbox = font.getbbox(txt)
    tw, th = bbox[2] - bbox[0], bbox[3] - bbox[1]
    tx = (bx0 + bx1 - tw) // 2 - bbox[0]
    ty = (by0 + by1 - th) // 2 - bbox[1]
    td = ImageDraw.Draw(canvas)
    td.text((tx, ty + S + 1), txt, font=font, fill=(214, 220, 228, 155))
    td.text((tx, ty - 1), txt, font=font, fill=(14, 16, 20, 140))
    td.text((tx, ty), txt, font=font, fill=(38, 42, 48, 255))

    return canvas.resize((W, H), Image.Resampling.LANCZOS)


def make_recess_pocket(W, H, rad, glass_tint=None, ruler=False):
    """Cria bolso rebaixado anodizado de alta qualidade em 2x."""
    S = 2
    cw, ch = W * S, H * S
    canvas = Image.new("RGBA", (cw, ch), (0, 0, 0, 0))
    pad = (10 if ruler else 12) * S
    x0, y0, x1, y1 = pad, pad, cw - pad, ch - pad
    r = rad * S

    # Aro externo elevado (borda metalica ao redor do bolso)
    ImageDraw.Draw(canvas).rounded_rectangle((x0 - 2 * S, y0 - 2 * S, x1 + 2 * S, y1 + 2 * S),
                                             radius=r + 2 * S, fill=(10, 12, 15, 248))
    draw_bevel_border(canvas, (x0 - 2 * S, y0 - 2 * S, x1 + 2 * S, y1 + 2 * S),
                      r + 2 * S, (20, 22, 26), (136, 144, 154) if ruler else (96, 102, 112),
                      (48, 52, 58), width=2 * S)

    # Interior escuro / vidro OLED
    base_top = glass_tint[0] if glass_tint else (12, 14, 17)
    base_bot = glass_tint[1] if glass_tint else (20, 22, 26)
    pw, ph = x1 - x0, y1 - y0
    inner = brushed_grad(pw, ph, base_top, base_bot, grain_amp=1.3 if ruler else 1.6, seed=31)
    mask = rounded_mask(pw, ph, r)

    # Brilho radial verde-agua sutil atras dos digitos no OLED termico
    if ruler:
        amb = Image.new("RGBA", (pw, ph), (0, 0, 0, 0))
        ad = ImageDraw.Draw(amb)
        acx, acy = pw // 2, int(ph * 0.42)
        for step in range(14, 0, -1):
            frac = step / 14.0
            rx = int(pw * 0.48 * frac)
            ry = int(ph * 0.56 * frac)
            aa = clamp(28.0 * (1.0 - frac * 0.85))
            ad.ellipse((acx - rx, acy - ry, acx + rx, acy + ry), fill=(54, 168, 148, aa))
        inner.alpha_composite(amb)

    # Sombra interna projetada do topo/laterais
    ish = Image.new("RGBA", (pw, ph), (0, 0, 0, 0))
    idraw = ImageDraw.Draw(ish)
    sh_depth = (12 if ruler else 10) * S
    sh_peak = 180 if ruler else 150
    for k in range(sh_depth):
        a = clamp(sh_peak * ((1.0 - k / sh_depth) ** 2.1))
        idraw.rounded_rectangle((k // 2, k, pw - 1 - k // 2, ph - 1), radius=max(1, r - k // 2),
                                outline=(0, 0, 0, a), width=2)
    inner.alpha_composite(ish)

    # Reflexo sutil no topo do vidro
    if glass_tint:
        gl = Image.new("RGBA", (pw, ph), (0, 0, 0, 0))
        gd = ImageDraw.Draw(gl)
        if ruler:
            gd.rectangle((0, 0, pw, ph // 4), fill=(195, 232, 224, 14))
            gd.line((r, 8 * S, pw - r, 8 * S), fill=(176, 226, 214, 65), width=max(2, S))
            gd.line((r, 2 * S, pw - r, 2 * S), fill=(150, 210, 198, 32), width=S)
        else:
            gd.rectangle((0, 0, pw, ph // 3), fill=(210, 240, 232, 14))
            gd.line((r, 2 * S, pw - r, 2 * S), fill=(160, 225, 205, 36), width=S)
        inner.alpha_composite(gl)

    if ruler:
        rd = ImageDraw.Draw(inner)
        # Micro-tracinhos verticais discretos nas laterais internas do vidro
        for sy_l in (18, 28, 40, 50):
            ly0 = sy_l * S
            rd.line((14 * S, ly0, 14 * S, ly0 + 4 * S), fill=(128, 158, 152, 120), width=max(2, S))
            rd.line((pw - 14 * S, ly0, pw - 14 * S, ly0 + 4 * S), fill=(128, 158, 152, 120), width=max(2, S))

        # Escala vernier exata: 3 altos + 5 medios + 13 pontos + 5 medios + 3 altos
        base_y = ph - 10 * S
        for i in range(3):
            lx = (16 + i * 11) * S
            rx = pw - lx
            rd.line((lx, base_y - 24 * S, lx, base_y), fill=(146, 174, 168, 195), width=2 * S)
            rd.line((rx, base_y - 24 * S, rx, base_y), fill=(146, 174, 168, 195), width=2 * S)
        for i in range(5):
            lx = (49 + i * 9) * S
            rx = pw - lx
            rd.line((lx, base_y - 13 * S, lx, base_y), fill=(128, 154, 150, 175), width=2 * S)
            rd.line((rx, base_y - 13 * S, rx, base_y), fill=(128, 154, 150, 175), width=2 * S)
        dot_x0 = 98 * S
        dot_x1 = pw - 98 * S
        for i in range(13):
            dx = dot_x0 + (dot_x1 - dot_x0) * i / 12.0
            dr = 1.5 * S
            dy = base_y - 2 * S
            rd.ellipse((dx - dr, dy - dr, dx + dr, dy + dr), fill=(130, 156, 152, 165))

    canvas.paste(inner, (x0, y0), mask)
    # Catch-light metalico inferior discreto
    draw_bevel_border(canvas, (x0, y0, x1, y1), r, (8, 10, 12),
                      (136, 144, 154) if ruler else (108, 114, 124), (36, 40, 46), width=S)
    return canvas.resize((W, H), Image.Resampling.LANCZOS)


def make_dial_active():
    """Disco CNC radial escovado envolvido por aro luminoso continuo ciano->ambar."""
    W = 224
    S = 2
    sz = W * S
    cx = cy = sz * 0.5
    img = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    px = img.load()

    r_disc = 54.0 * S
    r_ring_in = 56.5 * S
    r_ring_mid = 62.5 * S
    r_ring_out = 68.5 * S
    r_bloom_out = 104.0 * S

    for y in range(sz):
        dy = y - cy
        for x in range(sz):
            dx = x - cx
            d = math.hypot(dx, dy)
            if d > r_bloom_out:
                continue
            ang = math.atan2(dy, dx)
            # Ciano na esquerda (pi/-pi), ambar na direita (0)
            mix = 0.5 + 0.5 * math.cos(ang)
            hr = lerp(74.0, 255.0, mix)
            hg = lerp(228.0, 162.0, mix)
            hb = lerp(240.0, 68.0, mix)

            if d < r_disc:
                # Disco CNC radial anisotropico com 2 brilhos conicos (10h30 e 4h30)
                conic = math.pow(abs(math.cos(ang - 0.65)), 1.65)
                conic2 = math.pow(abs(math.sin(ang * 2.0 + 0.5)), 2.2) * 0.25
                groove = math.sin(d * 0.52) * 5.0 + math.sin(d * 1.45) * 2.0
                rad_fall = 1.0 - (d / r_disc) * 0.18
                val = (88.0 + conic * 108.0 + conic2 * 52.0 + groove) * rad_fall
                # Chanfro interno proximo a borda
                if d > r_disc - 4.5 * S:
                    rim_t = (d - (r_disc - 4.5 * S)) / (4.5 * S)
                    val *= lerp(1.0, 0.36, rim_t)
                r = clamp(val)
                g = clamp(val + 3.0)
                b = clamp(val + 7.0)
                # Sutil reflexo da cor do anel na borda extrema do disco
                if d > r_disc - 5.0 * S:
                    lt = ((d - (r_disc - 5.0 * S)) / (5.0 * S)) * 0.35
                    r = clamp(lerp(r, hr, lt))
                    g = clamp(lerp(g, hg, lt))
                    b = clamp(lerp(b, hb, lt))
                a = 255
                px[x, y] = (r, g, b, a)
            elif d < r_ring_in:
                # Fenda escura entre disco CNC e aro luminoso
                px[x, y] = (14, 16, 20, 255)
            elif d <= r_bloom_out:
                dist_mid = abs(d - r_ring_mid)
                if d <= r_ring_out:
                    # Nucleo luminoso do aro (centro quase branco)
                    core = max(0.0, 1.0 - dist_mid / (6.0 * S))
                    hot = math.pow(core, 2.2) * 0.62
                    rr = clamp(lerp(hr, 255.0, hot))
                    gg = clamp(lerp(hg, 255.0, hot))
                    bb = clamp(lerp(hb, 255.0, hot))
                    aa = clamp(248.0 * (0.55 + 0.45 * core))
                    px[x, y] = (rr, gg, bb, aa)
                else:
                    # Bloom suave decaindo exponencialmente
                    bt = (d - r_ring_out) / (r_bloom_out - r_ring_out)
                    glow = math.pow(max(0.0, 1.0 - bt), 2.35)
                    aa = clamp(glow * 145.0)
                    if aa > 0:
                        px[x, y] = (clamp(hr), clamp(hg), clamp(hb), aa)

    return img.resize((W, W), Image.Resampling.LANCZOS)


def make_dial_ring():
    """Aro neutro luminoso + disco grafite rebaixado (tingivel pela cor da categoria)."""
    W = 224
    S = 2
    sz = W * S
    cx = cy = sz * 0.5
    img = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    px = img.load()

    r_disc = 54.0 * S
    r_ring_in = 56.5 * S
    r_ring_mid = 62.5 * S
    r_ring_out = 68.5 * S
    r_bloom_out = 104.0 * S

    for y in range(sz):
        dy = y - cy
        for x in range(sz):
            dx = x - cx
            d = math.hypot(dx, dy)
            if d > r_bloom_out:
                continue
            if d < r_disc:
                t = d / r_disc
                v = clamp(lerp(56, 26, t * t))
                px[x, y] = (v, v + 2, v + 5, 220)
            elif d < r_ring_in:
                px[x, y] = (14, 16, 20, 235)
            elif d <= r_ring_out:
                core = max(0.0, 1.0 - abs(d - r_ring_mid) / (6.0 * S))
                v = clamp(lerp(195, 255, core * core))
                aa = clamp(248.0 * (0.52 + 0.48 * core))
                px[x, y] = (v, v, v, aa)
            else:
                bt = (d - r_ring_out) / (r_bloom_out - r_ring_out)
                glow = math.pow(max(0.0, 1.0 - bt), 2.35)
                aa = clamp(glow * 145.0)
                if aa > 0:
                    px[x, y] = (235, 238, 244, aa)

    return img.resize((W, W), Image.Resampling.LANCZOS)


def apply_icon_shadow(canvas, icon_layer, ox=0, oy=5, blur=5, alpha=165):
    sh = Image.new("RGBA", canvas.size, (0, 0, 0, 0))
    am = icon_layer.split()[3]
    dark = Image.new("RGBA", canvas.size, (4, 5, 7, alpha))
    sh.paste(dark, (ox, oy), am)
    sh = sh.filter(ImageFilter.GaussianBlur(blur))
    canvas.alpha_composite(sh)
    canvas.alpha_composite(icon_layer)


def make_cat_icons():
    """5 icones 3D em aluminio anodizado escovado (136x136 RGBA)."""
    W = 136
    S = 2
    sz = W * S
    icons = []

    # 0: JOGOS (inativo) — Disco radial metalico CNC neutro com sulcos
    im = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    cx = cy = sz * 0.5
    px = im.load()
    r_out = 42.0 * S
    for y in range(sz):
        dy = y - cy
        for x in range(sz):
            dx = x - cx
            d = math.hypot(dx, dy)
            if d <= r_out:
                ang = math.atan2(dy, dx)
                conic = math.pow(abs(math.cos(ang - 0.65)), 1.55)
                groove = math.sin(d * 0.58) * 5.0
                val = 92.0 + conic * 98.0 + groove
                if d > r_out - 3.0 * S:
                    val *= lerp(1.0, 0.52, (d - (r_out - 3.0 * S)) / (3.0 * S))
                v = clamp(val)
                a = 255 if d <= r_out - 1.0 else clamp((r_out + 1.0 - d) * 127.5)
                px[x, y] = (v, v + 3, v + 7, a)
    c0 = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    apply_icon_shadow(c0, im, 0, 4 * S, 4 * S, 150)
    icons.append(c0.resize((W, W), Image.Resampling.LANCZOS))

    # 1: PORTS — 3 cubos isometricos 3D chanfrados (igual ao mockup)
    im = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)

    def draw_iso_cube(ccx, ccy, hw, hh, ch):
        top = [(ccx, ccy - hh), (ccx + hw, ccy), (ccx, ccy + hh), (ccx - hw, ccy)]
        left = [(ccx - hw, ccy), (ccx, ccy + hh), (ccx, ccy + hh + ch), (ccx - hw, ccy + ch)]
        right = [(ccx, ccy + hh), (ccx + hw, ccy), (ccx + hw, ccy + ch), (ccx, ccy + hh + ch)]
        d.polygon(top, fill=(214, 220, 228, 255))
        d.polygon(left, fill=(142, 148, 158, 255))
        d.polygon(right, fill=(84, 90, 98, 255))
        # Arestas sutis chanfradas
        d.line([top[0], top[1], top[2], top[3], top[0]], fill=(238, 242, 248, 190), width=S)
        d.line([(ccx, ccy + hh), (ccx, ccy + hh + ch)], fill=(52, 56, 62, 180), width=S)
        d.line([(ccx - hw, ccy), (ccx, ccy + hh)], fill=(230, 236, 242, 155), width=S)

    draw_iso_cube(cx, 38 * S, 21 * S, 12 * S, 24 * S)
    draw_iso_cube(cx - 24 * S, 72 * S, 21 * S, 12 * S, 24 * S)
    draw_iso_cube(cx + 24 * S, 72 * S, 21 * S, 12 * S, 24 * S)
    c1 = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    apply_icon_shadow(c1, im, 0, 4 * S, 4 * S, 165)
    icons.append(c1.resize((W, W), Image.Resampling.LANCZOS))

    # 2: MUSICA — Colcheia dupla 3D metalica
    im = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    # Hastes + travessa inclinada
    d.polygon([(52 * S, 28 * S), (98 * S, 19 * S), (98 * S, 36 * S), (52 * S, 45 * S)], fill=(210, 216, 224, 255))
    d.rectangle((52 * S, 32 * S, 61 * S, 96 * S), fill=(184, 190, 200, 255))
    d.rectangle((89 * S, 24 * S, 98 * S, 88 * S), fill=(176, 182, 192, 255))
    d.ellipse((31 * S, 82 * S, 61 * S, 108 * S), fill=(198, 204, 214, 255))
    d.ellipse((68 * S, 74 * S, 98 * S, 100 * S), fill=(192, 198, 208, 255))
    # Gradiente metalico vertical sobre mascara da nota
    mask = im.split()[3]
    metal = brushed_grad(sz, sz, (228, 234, 242), (108, 114, 124), grain_amp=2.8, seed=22)
    shaded = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    shaded.paste(metal, (0, 0), mask)
    c2 = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    apply_icon_shadow(c2, shaded, 0, 4 * S, 4 * S, 165)
    icons.append(c2.resize((W, W), Image.Resampling.LANCZOS))

    # 3: CONQUISTAS — Trofeu metalico 3D com alcas vazadas
    im = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    # Alcas vazadas
    d.arc((22 * S, 28 * S, 56 * S, 66 * S), start=80, end=290, fill=(190, 196, 206, 255), width=6 * S)
    d.arc((80 * S, 28 * S, 114 * S, 66 * S), start=250, end=100, fill=(170, 176, 186, 255), width=6 * S)
    # Taca
    cup = [
        (38 * S, 24 * S), (98 * S, 24 * S),
        (94 * S, 54 * S), (84 * S, 70 * S), (72 * S, 78 * S),
        (64 * S, 78 * S), (52 * S, 70 * S), (42 * S, 54 * S),
    ]
    d.polygon(cup, fill=(210, 216, 224, 255))
    # Haste e pedestal
    d.rectangle((61 * S, 76 * S, 75 * S, 96 * S), fill=(170, 176, 186, 255))
    d.rounded_rectangle((46 * S, 93 * S, 90 * S, 108 * S), radius=4 * S, fill=(184, 190, 200, 255))
    mask = im.split()[3]
    metal = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    mpx = metal.load()
    for y in range(sz):
        ty = y / max(1, sz - 1)
        for x in range(sz):
            nx = (x - cx) / (40.0 * S)
            cyl = max(0.0, 1.0 - nx * nx * 0.85)
            hi = math.exp(-((nx + 0.35) ** 2) * 8.0) * 62.0
            v = clamp(82.0 + cyl * 102.0 + hi - ty * 40.0)
            mpx[x, y] = (v, v + 3, v + 8, 255)
    shaded = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    shaded.paste(metal, (0, 0), mask)
    c3 = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    apply_icon_shadow(c3, shaded, 0, 4 * S, 4 * S, 165)
    icons.append(c3.resize((W, W), Image.Resampling.LANCZOS))

    # 4: SISTEMA — Engrenagem 8 dentes Chanfrada 3D
    im = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    px = im.load()
    for y in range(sz):
        dy = y - cy
        for x in range(sz):
            dx = x - cx
            d0 = math.hypot(dx, dy)
            ang = math.atan2(dy, dx)
            # Dente trapezoidal limpo
            wave = math.cos(ang * 8.0)
            t_tooth = max(0.0, min(1.0, (wave + 0.15) / 0.5))
            r_outer = lerp(33.5 * S, 44.5 * S, t_tooth)
            r_inner = 15.5 * S
            if r_inner - 1 <= d0 <= r_outer + 1:
                a_out = 255 if d0 <= r_outer - 1 else clamp((r_outer + 1 - d0) * 127.5)
                a_in = 255 if d0 >= r_inner + 1 else clamp((d0 - (r_inner - 1)) * 127.5)
                a = min(a_out, a_in)
                grad_y = 1.0 - (y - 20 * S) / (96.0 * S)
                v = clamp(104.0 + grad_y * 102.0)
                if d0 < r_inner + 4 * S or d0 > r_outer - 3 * S:
                    v = clamp(v * 0.85 + 14)
                px[x, y] = (v, v + 3, v + 8, a)
    c4 = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    apply_icon_shadow(c4, im, 0, 4 * S, 4 * S, 165)
    icons.append(c4.resize((W, W), Image.Resampling.LANCZOS))

    return icons


def make_row_focus():
    """Placa anodizada de 2 pecas da linha focada com junta vertical encostada no LED (844x134)."""
    W, H = 844, 134
    S = 2
    cw, ch = W * S, H * S
    canvas = Image.new("RGBA", (cw, ch), (0, 0, 0, 0))
    bx0, by0, bx1, by1 = 20 * S, 14 * S, 824 * S, 112 * S
    pw, ph = bx1 - bx0, by1 - by0
    rad = 15 * S
    led_x0 = 17 * S
    led_x1 = 23 * S
    seam_x = 24 * S

    add_drop_shadow(canvas, (bx0, by0, bx1, by1), rad, 2 * S, 7 * S, 8 * S, 205)
    ImageDraw.Draw(canvas).rounded_rectangle((bx0 - S, by0 - S, bx1 + S, by1 + S), radius=rad + S, fill=(10, 12, 15, 238))

    # Peca principal direita (aluminio escovado neutro)
    plate = brushed_grad(pw, ph, (66, 70, 77), (34, 37, 42), grain_amp=3.4, seed=42)
    # Peca esquerda (tampa lateral mais funda antes da junta/LED)
    cap = brushed_grad(seam_x, ph, (58, 62, 69), (30, 33, 38), grain_amp=2.8, seed=43)
    plate.paste(cap, (0, 0))
    mask = rounded_mask(pw, ph, rad)

    # Sutil chanfro de luz na face interna direita da tampa esquerda antes do LED
    pd = ImageDraw.Draw(plate)
    pd.line((led_x0 - 2 * S, 4 * S, led_x0 - 2 * S, ph - 4 * S), fill=(112, 118, 128, 120), width=S)

    # Bloom projetado do filete LED ciano->ambar sobre AMBAS as pecas
    glow = Image.new("RGBA", (pw, ph), (0, 0, 0, 0))
    gpx = glow.load()
    led_cx = (led_x0 + led_x1) * 0.5
    for y in range(10 * S, ph - 10 * S):
        t = (y - 10 * S) / max(1, ph - 20 * S)
        if t < 0.62:
            col = lerp_rgb((82, 234, 245), (128, 236, 240), t / 0.62)
        else:
            col = lerp_rgb((128, 236, 240), (255, 164, 68), (t - 0.62) / 0.38)
        for x in range(max(0, int(led_cx) - 18 * S), min(pw, int(led_cx) + 48 * S)):
            dx = abs(x - led_cx)
            if dx < 3.5 * S:
                core = max(0.0, 1.0 - dx / (3.5 * S))
                c = lerp_rgb(col, (255, 255, 255), core * 0.55)
                gpx[x, y] = (c[0], c[1], c[2], 255)
            else:
                bt = (dx - 3.5 * S) / ((18.0 if x < led_cx else 44.5) * S)
                aa = clamp(math.pow(max(0.0, 1.0 - bt), 2.4) * (76.0 if x < led_cx else 94.0))
                if aa > 0:
                    gpx[x, y] = (col[0], col[1], col[2], aa)
    glow = glow.filter(ImageFilter.GaussianBlur(1.5))
    plate.alpha_composite(glow)

    # Junta vertical usinada colada na borda direita do LED (separa as 2 pecas de metal)
    sd = ImageDraw.Draw(plate)
    sd.rectangle((seam_x, 0, seam_x + 2 * S, ph), fill=(10, 12, 16, 245))
    for y in range(ph):
        tf = 1.0 - (y / max(1, ph - 1)) * 0.42
        sd.line((seam_x + 2 * S, y, seam_x + 4 * S, y),
                fill=(clamp(134 * tf), clamp(142 * tf), clamp(154 * tf), 182))

    canvas.paste(plate, (bx0, by0), mask)
    draw_bevel_border(canvas, (bx0, by0, bx1, by1), rad, (136, 144, 156), (24, 27, 32), (68, 74, 82), width=2 * S)
    draw_bevel_border(canvas, (bx0 + 2 * S, by0 + 2 * S, bx1 - 2 * S, by1 - 2 * S), rad - 2 * S,
                      (96, 102, 112), (48, 52, 58), (44, 48, 54), width=S)

    # Entalhe escuro sutil no chanfro superior/inferior marcando a divisao fisica das 2 pecas
    cd = ImageDraw.Draw(canvas)
    jx = bx0 + seam_x
    cd.rectangle((jx, by0, jx + 2 * S, by0 + 5 * S), fill=(8, 10, 13, 250))
    cd.rectangle((jx, by1 - 5 * S, jx + 2 * S, by1), fill=(8, 10, 13, 250))
    cd.line((jx + 2 * S, by0 + S, jx + 2 * S, by0 + 5 * S), fill=(162, 170, 182, 180), width=S)
    cd.line((jx + 2 * S, by1 - 5 * S, jx + 2 * S, by1 - S), fill=(112, 118, 128, 150), width=S)

    # Reaplica filete LED em capsula arredondada emergindo da fenda
    bar_ov = Image.new("RGBA", (cw, ch), (0, 0, 0, 0))
    ly0 = by0 + 11 * S
    ly1 = by1 - 11 * S
    lh = max(1, ly1 - ly0)
    lm = Image.new("L", (cw, ch), 0)
    ImageDraw.Draw(lm).rounded_rectangle((bx0 + led_x0, ly0, bx0 + led_x1, ly1), radius=3 * S, fill=255)
    bd = ImageDraw.Draw(bar_ov)
    for y in range(ly0, ly1 + 1):
        t = (y - ly0) / lh
        if t < 0.62:
            col = lerp_rgb((118, 246, 254), (178, 250, 252), t / 0.62)
        else:
            col = lerp_rgb((178, 250, 252), (255, 174, 80), (t - 0.62) / 0.38)
        bd.line((bx0 + led_x0, y, bx0 + led_x1, y), fill=(col[0], col[1], col[2], 255))
    canvas.paste(bar_ov, (0, 0), lm)

    return canvas.resize((W, H), Image.Resampling.LANCZOS)


def make_plate_9slice():
    """Placa anodizada elevada espessa em 9-slice (112x112, margens 40)."""
    W = 112
    S = 2
    sz = W * S
    canvas = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    bx0, by0, bx1, by1 = 16 * S, 12 * S, (W - 16) * S, (W - 20) * S
    pw, ph = bx1 - bx0, by1 - by0
    rad = 18 * S

    add_drop_shadow(canvas, (bx0, by0, bx1, by1), rad, 0, 9 * S, 8 * S, 225)
    ImageDraw.Draw(canvas).rounded_rectangle((bx0 - S, by0 - S, bx1 + S, by1 + S), radius=rad + S, fill=(10, 12, 15, 245))

    plate = brushed_grad(pw, ph, (60, 64, 70), (38, 41, 46), grain_amp=2.1, seed=55)
    canvas.paste(plate, (bx0, by0), rounded_mask(pw, ph, rad))

    # Chanfro multi-estagio para sensacao de placa mais grossa
    draw_bevel_border(canvas, (bx0, by0, bx1, by1), rad, (154, 162, 174), (22, 25, 30), (86, 92, 102), width=2 * S)
    draw_bevel_border(canvas, (bx0 + 2 * S, by0 + 2 * S, bx1 - 2 * S, by1 - 2 * S), rad - 2 * S,
                      (104, 110, 120), (44, 48, 54), (62, 66, 74), width=3 * S)
    draw_bevel_border(canvas, (bx0 + 5 * S, by0 + 5 * S, bx1 - 5 * S, by1 - 5 * S), rad - 5 * S,
                      (78, 84, 92), (38, 42, 48), (48, 52, 58), width=S)
    return canvas.resize((W, W), Image.Resampling.LANCZOS)


def make_showcase_frame_9slice():
    """Moldura metalica grossa e chanfrada para acomodar a arte do jogo/console (120x120, margem 44)."""
    W = 120
    S = 2
    sz = W * S
    canvas = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    # padding externo de 8px para sombra/encaixe
    ox0, oy0, ox1, oy1 = 8 * S, 8 * S, (W - 8) * S, (W - 8) * S
    outer_r = 12 * S

    # Sulco escuro profundo assentando o frame na placa do card
    ImageDraw.Draw(canvas).rounded_rectangle((ox0 - 2 * S, oy0 - 2 * S, ox1 + 2 * S, oy1 + 2 * S),
                                             radius=outer_r + 2 * S, fill=(8, 10, 12, 248))

    # Colar metalico grosso (10px de largura escovada elevada)
    collar = brushed_grad(ox1 - ox0, oy1 - oy0, (66, 71, 79), (44, 48, 54), grain_amp=2.6, seed=61)
    canvas.paste(collar, (ox0, oy0), rounded_mask(ox1 - ox0, oy1 - oy0, outer_r))
    draw_bevel_border(canvas, (ox0, oy0, ox1, oy1), outer_r, (148, 156, 168), (18, 20, 24), (82, 88, 98), width=2 * S)
    draw_bevel_border(canvas, (ox0 + 2 * S, oy0 + 2 * S, ox1 - 2 * S, oy1 - 2 * S), outer_r - 2 * S,
                      (104, 110, 120), (38, 42, 48), (60, 65, 72), width=2 * S)

    # Degrau interno profundo (8px inclinados descendo ate a abertura em ox0+18*S = 26*S)
    sx0, sy0, sx1, sy1 = ox0 + 10 * S, oy0 + 10 * S, ox1 - 10 * S, oy1 - 10 * S
    step_r = 6 * S
    step_col = brushed_grad(sx1 - sx0, sy1 - sy0, (20, 22, 26), (8, 10, 13), grain_amp=0.8, seed=62)
    canvas.paste(step_col, (sx0, sy0), rounded_mask(sx1 - sx0, sy1 - sy0, step_r))
    draw_bevel_border(canvas, (sx0, sy0, sx1, sy1), step_r, (12, 14, 17), (98, 106, 116), (34, 38, 44), width=2 * S)

    # Limpa abertura central (transparente) para o estudio/arte do jogo aparecer por baixo
    ix0, iy0, ix1, iy1 = ox0 + 18 * S, oy0 + 18 * S, ox1 - 18 * S, oy1 - 18 * S
    hole = Image.new("L", (sz, sz), 255)
    ImageDraw.Draw(hole).rounded_rectangle((ix0, iy0, ix1, iy1), radius=3 * S, fill=0)
    r_ch, g_ch, b_ch, a_ch = canvas.split()
    canvas.putalpha(ImageChops.multiply(a_ch, hole))
    return canvas.resize((W, W), Image.Resampling.LANCZOS)


def make_recess_9slice():
    """Bolso metalico rebaixado universal em 9-slice (80x80, margens 26)."""
    W = 80
    S = 2
    sz = W * S
    canvas = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    bx0, by0, bx1, by1 = 8 * S, 8 * S, (W - 8) * S, (W - 8) * S
    pw, ph = bx1 - bx0, by1 - by0
    rad = 11 * S

    ImageDraw.Draw(canvas).rounded_rectangle((bx0 - S, by0 - S, bx1 + S, by1 + S), radius=rad + S, fill=(8, 10, 12, 245))
    draw_bevel_border(canvas, (bx0 - S, by0 - S, bx1 + S, by1 + S), rad + S, (18, 20, 24), (104, 110, 120), (48, 52, 58), width=S)

    inner = brushed_grad(pw, ph, (14, 16, 19), (24, 27, 32), grain_amp=1.1, seed=66)
    ish = Image.new("RGBA", (pw, ph), (0, 0, 0, 0))
    idraw = ImageDraw.Draw(ish)
    for k in range(8 * S):
        a = clamp(150 * ((1.0 - k / (8 * S)) ** 2.2))
        idraw.rounded_rectangle((k // 2, k, pw - 1 - k // 2, ph - 1), radius=max(1, rad - k // 2),
                                outline=(0, 0, 0, a), width=2)
    inner.alpha_composite(ish)
    canvas.paste(inner, (bx0, by0), rounded_mask(pw, ph, rad))
    draw_bevel_border(canvas, (bx0, by0, bx1, by1), rad, (8, 10, 12), (96, 104, 114), (36, 40, 46), width=S)
    return canvas.resize((W, W), Image.Resampling.LANCZOS)


def make_bolt_corners():
    """4 placas de canto grossas, arredondadas e chanfradas com parafusos fendidos (96x96)."""
    W = 96
    S = 2
    sz = W * S

    # Poligono convexo de 5 lados encolhido por r=9.5 para cantos arredondados suaves (espaco TL logico)
    r_f = 9.5
    diag_c = 106.0 - r_f * math.sqrt(2.0)
    verts = [
        (r_f, r_f),
        (80.0 - r_f, r_f),
        (80.0 - r_f, diag_c - (80.0 - r_f)),
        (diag_c - (80.0 - r_f), 80.0 - r_f),
        (r_f, 80.0 - r_f),
    ]
    edges = [(verts[i], verts[(i + 1) % len(verts)]) for i in range(len(verts))]

    def sd_clamp(u, v):
        inside = True
        min_d2 = 1e9
        for (ax, ay), (bx, by) in edges:
            ex, ey = bx - ax, by - ay
            if ex * (v - ay) - ey * (u - ax) < 0.0:
                inside = False
            denom = ex * ex + ey * ey
            t = ((u - ax) * ex + (v - ay) * ey) / denom if denom > 0.0 else 0.0
            if t < 0.0:
                t = 0.0
            elif t > 1.0:
                t = 1.0
            px, py = ax + t * ex, ay + t * ey
            d2 = (u - px) ** 2 + (v - py) ** 2
            if d2 < min_d2:
                min_d2 = d2
        d = math.sqrt(min_d2)
        return (-d if inside else d) - r_f

    # Precalcula SDF em coordenadas TL (192x192)
    sdf_grid = [[sd_clamp((x + 0.5) / S, (y + 0.5) / S) for x in range(sz)] for y in range(sz)]

    corners = []
    specs = [
        ("TL", False, False, 28, 28, 38, 138, 72),
        ("TR", True,  False, 68, 28, -42, 128, 66),
        ("BL", False, True,  28, 68, -30, 120, 62),
        ("BR", True,  True,  68, 68, 45, 110, 56),
    ]
    lx_dir, ly_dir = -0.68, -0.73

    for name, flip_x, flip_y, scx, scy, ang, c_hi, c_lo in specs:
        canvas = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
        mask = Image.new("L", (sz, sz), 0)
        mpx = mask.load()
        body = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
        bpx = body.load()

        for y in range(sz):
            sy = (sz - 1 - y) if flip_y else y
            grain = ((y * 23) % 7 - 3) * 1.4
            ty = y / max(1, sz - 1)
            base_v = lerp(c_hi, c_lo, ty) + grain
            for x in range(sz):
                sx = (sz - 1 - x) if flip_x else x
                d = sdf_grid[sy][sx]
                if d > 0.7:
                    continue
                alpha = 255 if d <= -0.5 else clamp((0.7 - d) / 1.2 * 255.0)
                mpx[x, y] = alpha

                # Aresta externa escura crisp
                if d > -1.35:
                    bpx[x, y] = (16, 18, 22, 255)
                    continue

                # Chanfro largo inclinado refletindo a luz do topo-esquerda
                if d > -7.8:
                    sx_p = min(sz - 1, sx + 1)
                    sx_m = max(0, sx - 1)
                    sy_p = min(sz - 1, sy + 1)
                    sy_m = max(0, sy - 1)
                    gx = sdf_grid[sy][sx_p] - sdf_grid[sy][sx_m]
                    gy = sdf_grid[sy_p][sx] - sdf_grid[sy_m][sx]
                    if flip_x:
                        gx = -gx
                    if flip_y:
                        gy = -gy
                    gl = math.hypot(gx, gy) or 1.0
                    nx, ny = gx / gl, gy / gl
                    ndotl = nx * lx_dir + ny * ly_dir
                    # Realce especular forte na aresta e na diagonal voltada para a luz
                    rim_t = (-1.35 - d) / 6.45
                    ridge = math.exp(-((rim_t - 0.85) ** 2) * 18.0) * 34.0
                    val = 96.0 + ndotl * 86.0 + ridge + grain * 0.5
                    if rim_t > 0.82 and ndotl > 0.1:
                        val += 24.0
                    elif rim_t < 0.22 and ndotl < -0.15:
                        val -= 30.0
                    v = clamp(val)
                    bpx[x, y] = (v, clamp(v + 4), clamp(v + 10), 255)
                elif d > -9.2:
                    # Sulco fino separando o chanfro da face escovada plana
                    v = clamp(base_v * 0.72)
                    bpx[x, y] = (v, clamp(v + 3), clamp(v + 7), 255)
                else:
                    # Face central escovada plana + leve catch-light radial
                    dist_scr = math.hypot(x - scx * S, y - scy * S)
                    sheen = max(0.0, 1.0 - dist_scr / (70.0 * S)) * 18.0
                    wob = ((x * 13 + y * 29) % 5 - 2) * 0.5
                    v = clamp(base_v + sheen + wob)
                    bpx[x, y] = (v, clamp(v + 3), clamp(v + 8), 255)

        # Sombra projetada profunda sobre a arte (sensacao de chapa de 3-4mm)
        sh = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
        ox = -5 * S if flip_x else 5 * S
        oy = -6 * S if flip_y else 6 * S
        sh.paste((2, 3, 5, 220), (ox, oy), mask)
        sh = sh.filter(ImageFilter.GaussianBlur(5 * S))
        canvas.alpha_composite(sh)
        canvas.paste(body, (0, 0), mask)

        # Parafuso fendido maior e rebaixado no centro macico da placa
        sd_ov = ImageDraw.Draw(canvas)
        sr = 11 * S
        sd_ov.ellipse((scx * S - sr - 4, scy * S - sr - 4, scx * S + sr + 4, scy * S + sr + 4),
                      outline=(188, 196, 208, 115), width=2)
        draw_screw(canvas, scx * S, scy * S, sr, slotted=True, angle_deg=ang)
        corners.append(canvas.resize((W, W), Image.Resampling.LANCZOS))
    return corners


def _draw_console_art(d, W, H, pid, hi, mid, lo, dark, accent=None, accent2=None):
    """Desenha silhueta metalica detalhada e reconhecivel de cada console em coordenadas proporcionais."""
    cx, cy = W * 0.5, H * 0.5
    s = min(W / 280.0, H / 190.0)

    def R(x0, y0, x1, y1, r=8, fill=None, out=None, ow=2):
        d.rounded_rectangle(
            (cx + x0 * s, cy + y0 * s, cx + x1 * s, cy + y1 * s),
            radius=max(1, int(r * s)),
            fill=fill,
            outline=out,
            width=max(1, int(ow * s)) if out else 0,
        )

    def E(x0, y0, x1, y1, fill=None, out=None, ow=2):
        d.ellipse(
            (cx + x0 * s, cy + y0 * s, cx + x1 * s, cy + y1 * s),
            fill=fill,
            outline=out,
            width=max(1, int(ow * s)) if out else 0,
        )

    def L(pts, fill=None, w=3):
        d.line([(cx + x * s, cy + y * s) for (x, y) in pts], fill=fill, width=max(1, int(w * s)))

    def P(pts, fill=None, out=None, ow=2):
        d.polygon([(cx + x * s, cy + y * s) for (x, y) in pts], fill=fill, outline=out,
                  width=max(1, int(ow * s)) if out else 0)

    if pid == "saturn":
        R(-108, -56, 108, 60, 14, fill=mid, out=dark, ow=3)
        R(-102, -50, 102, 54, 12, fill=hi, out=None)
        R(-98, -42, 98, 48, 10, fill=mid, out=None)
        # Botoes laterais
        R(-90, 14, -52, 42, 6, fill=lo, out=dark, ow=2)
        R(52, 14, 90, 42, 6, fill=lo, out=dark, ow=2)
        # Frisos superiores
        for gy in [-34, -26, -18]:
            R(-84, gy, -50, gy + 4, 2, fill=dark)
            R(50, gy, 84, gy + 4, 2, fill=dark)
        # Tampa CD circular + anel
        E(-46, -42, 46, 50, fill=dark)
        E(-42, -38, 42, 46, fill=lo, out=hi, ow=2)
        E(-24, -20, 24, 28, fill=mid, out=dark, ow=2)
        if accent:
            R(-12, 34, 12, 40, 2, fill=accent)
        # Botoes power / reset
        E(-82, 22, -64, 34, fill=hi if not accent else accent)
        E(64, 22, 82, 34, fill=hi)

    elif pid == "dreamcast":
        R(-96, -54, 96, 58, 18, fill=hi, out=dark, ow=3)
        R(-90, -48, 90, 52, 14, fill=mid, out=None)
        R(-90, -48, 90, -28, 12, fill=lo, out=dark, ow=2)
        E(-48, -32, 48, 52, fill=dark)
        E(-44, -28, 44, 48, fill=hi, out=lo, ow=2)
        # Espiral caracteristica
        sw = accent or hi
        E(-18, -4, 18, 30, fill=None, out=sw, ow=4)
        E(-10, 4, 10, 22, fill=None, out=sw, ow=3)
        E(-3, 10, 3, 16, fill=sw)
        # Power / Open
        R(-78, 14, -56, 38, 6, fill=lo, out=dark, ow=2)
        R(56, 14, 78, 38, 6, fill=lo, out=dark, ow=2)
        P([(-5, -42), (5, -42), (0, -34)], fill=sw)

    elif pid == "n64":
        R(-110, -24, 110, 52, 26, fill=mid, out=dark, ow=3)
        R(-96, -46, 96, 34, 22, fill=hi, out=dark, ow=2)
        R(-42, -52, 42, -16, 6, fill=dark, out=lo, ow=2)
        R(-34, -46, 34, -24, 4, fill=lo)
        # Slot de cartucho + logo
        R(-26, -12, 26, 4, 2, fill=accent or hi)
        R(-78, -6, -54, 12, 4, fill=accent2 or lo, out=dark, ow=2)
        R(54, -6, 78, 12, 4, fill=lo, out=dark, ow=2)
        # 4 portas de controle
        for px in [-68, -24, 24, 68]:
            R(px - 12, 26, px + 12, 44, 5, fill=dark)
            E(px - 5, 31, px + 5, 39, fill=lo)

    elif pid == "psx":
        R(-108, -46, 108, 48, 8, fill=mid, out=dark, ow=3)
        R(-104, -42, 104, 44, 6, fill=hi)
        E(-52, -40, 52, 46, fill=lo, out=dark, ow=3)
        E(-46, -34, 46, 40, fill=mid, out=hi, ow=2)
        E(-88, 10, -64, 34, fill=lo, out=dark, ow=2)
        E(-88, -30, -70, -12, fill=hi, out=dark, ow=2)
        E(64, 10, 88, 34, fill=lo, out=dark, ow=2)
        if accent:
            L([(-8, -14), (-8, 16), (6, 16)], fill=accent, w=5)
            E(2, -12, 18, 2, fill=accent2 or accent)

    elif pid == "psp":
        R(-118, -44, 118, 44, 42, fill=mid, out=dark, ow=3)
        R(-112, -38, 112, 38, 38, fill=lo, out=hi, ow=2)
        R(-64, -30, 64, 30, 4, fill=dark, out=hi, ow=2)
        R(-58, -25, 58, 25, 2, fill=accent or (26, 48, 56))
        # D-pad + botoes
        R(-96, -14, -84, 10, 2, fill=hi)
        R(-102, -8, -78, 4, 2, fill=hi)
        E(-94, 16, -78, 30, fill=lo, out=hi, ow=2)
        for bx, by in [(90, -14), (90, 8), (79, -3), (101, -3)]:
            E(bx - 5, by - 5, bx + 5, by + 5, fill=hi, out=dark, ow=1)

    elif pid == "nds":
        # Tela superior e inferior dobradas
        R(-76, -74, 76, -4, 10, fill=mid, out=dark, ow=3)
        R(-46, -64, 46, -14, 3, fill=dark, out=hi, ow=2)
        R(-42, -60, 42, -18, 2, fill=accent or (32, 54, 48))
        # Dobradica
        R(-78, -6, 78, 6, 6, fill=hi, out=dark, ow=2)
        # Base
        R(-76, 4, 76, 74, 10, fill=mid, out=dark, ow=3)
        R(-46, 14, 46, 64, 3, fill=dark, out=hi, ow=2)
        R(-42, 18, 42, 60, 2, fill=accent or (28, 48, 44))
        R(-66, 26, -54, 46, 2, fill=hi)
        R(-70, 31, -50, 41, 2, fill=hi)
        for bx, by in [(60, 25), (60, 43), (52, 34), (68, 34)]:
            E(bx - 3, by - 3, bx + 3, by + 3, fill=hi)

    elif pid == "pico8":
        # Cartucho retro colorido PICO-8 com pixel face / grade
        R(-64, -70, 64, 68, 10, fill=mid, out=dark, ow=3)
        R(-56, -62, 56, 60, 8, fill=hi)
        R(-48, -50, 48, 14, 6, fill=dark)
        # 5 pixels diamante PICO-8
        cols = [accent or (255, 119, 168), (255, 204, 170), (255, 236, 39), (41, 173, 255), (0, 228, 54)]
        pts = [(0, -34), (-16, -18), (0, -18), (16, -18), (0, -2)]
        for (px, py), col in zip(pts, cols):
            R(px - 7, py - 7, px + 7, py + 7, 2, fill=col)
        # Lista arco-iris na base
        stripes = [(255, 0, 77), (255, 163, 0), (255, 236, 39), (0, 228, 54), (41, 173, 255), (131, 118, 156)]
        for idx, sc in enumerate(stripes):
            R(-48 + idx * 16, 28, -32 + idx * 16, 52, 1, fill=sc if accent else hi)

    elif pid == "gba":
        R(-118, -48, 118, 48, 34, fill=accent or mid, out=dark, ow=3)
        R(-110, -40, 110, 40, 30, fill=accent or hi)
        R(-108, -48, -60, -34, 8, fill=lo, out=dark, ow=2)
        R(60, -48, 108, -34, 8, fill=lo, out=dark, ow=2)
        R(-58, -34, 58, 32, 6, fill=dark, out=lo, ow=2)
        R(-48, -26, 48, 22, 2, fill=accent2 or (36, 46, 58))
        # D-pad
        R(-96, -18, -82, 12, 2, fill=hi, out=dark, ow=1)
        R(-104, -10, -74, 4, 2, fill=hi, out=dark, ow=1)
        # A/B
        E(74, -6, 90, 10, fill=hi, out=dark, ow=2)
        E(92, -16, 108, 0, fill=hi, out=dark, ow=2)

    elif pid == "snes":
        R(-108, -56, 108, 56, 14, fill=hi, out=dark, ow=3)
        R(-100, -48, 100, 48, 10, fill=mid)
        R(-94, -44, 94, 42, 8, fill=lo)
        R(-56, -38, 56, -8, 6, fill=dark, out=hi, ow=2)
        # Botoes Power / Reset roxos
        R(-80, 6, -54, 34, 6, fill=accent or hi, out=dark, ow=2)
        R(54, 6, 80, 34, 6, fill=accent or hi, out=dark, ow=2)
        R(-26, 6, 26, 22, 4, fill=accent2 or hi, out=dark, ow=2)
        R(-100, 44, -12, 54, 2, fill=dark)
        R(12, 44, 100, 54, 2, fill=dark)

    elif pid == "megadrive":
        R(-110, -56, 110, 56, 10, fill=lo, out=dark, ow=3)
        R(-102, -48, 102, 48, 8, fill=dark)
        R(-102, -48, -32, 48, 6, fill=lo)
        E(-46, -42, 46, 48, fill=mid, out=hi, ow=3)
        E(-32, -28, 32, 34, fill=dark, out=lo, ow=2)
        R(-24, -10, 24, 6, 2, fill=lo)
        if accent:
            R(-92, 16, -68, 36, 4, fill=accent)
            R(-46, 36, 46, 40, 1, fill=accent)
        for gx in range(56, 98, 7):
            R(gx, -36, gx + 3, 28, 1, fill=mid)

    elif pid == "segacd":
        # Base Mega Drive + extensao lateral CD
        R(-118, -48, -28, 52, 8, fill=lo, out=dark, ow=3)
        R(-34, -52, 118, 52, 10, fill=mid, out=dark, ow=3)
        E(-106, -34, -40, 32, fill=dark, out=hi, ow=2)
        E(-94, -22, -52, 20, fill=lo)
        E(-4, -36, 86, 44, fill=lo, out=hi, ow=2)
        E(28, -4, 54, 22, fill=dark)
        if accent:
            R(-20, 32, 102, 36, 1, fill=accent)

    elif pid == "sega32x":
        R(-104, -28, 104, 58, 12, fill=lo, out=dark, ow=3)
        R(-64, -64, 64, 18, 32, fill=mid, out=dark, ow=3)
        R(-52, -52, 52, 6, 24, fill=dark, out=hi, ow=2)
        R(-30, -34, 30, -16, 4, fill=lo)
        if accent:
            R(-26, -28, 26, -22, 2, fill=accent)

    elif pid == "fbneo":
        # Gabinete / Controle arcade stick com alavanca e 6 botoes
        R(-106, -42, 106, 54, 16, fill=mid, out=dark, ow=3)
        R(-96, -34, 96, 44, 12, fill=dark)
        # Manche
        E(-76, -8, -32, 34, fill=lo, out=hi, ow=2)
        L([(-54, 12), (-54, -28)], fill=hi, w=6)
        E(-72, -48, -36, -12, fill=accent or hi, out=dark, ow=2)
        E(-64, -42, -52, -30, fill=(255, 230, 190) if accent else hi)
        # 6 botoes arcade
        bcols = [accent or hi, accent2 or hi, hi, accent or hi, accent2 or hi, hi]
        for idx, (bx, by) in enumerate([(12, 0), (42, -8), (72, -4), (12, 26), (42, 18), (72, 22)]):
            E(bx - 12, by - 12, bx + 12, by + 12, fill=bcols[idx], out=dark, ow=2)

    elif pid == "neogeo":
        R(-110, -52, 110, 54, 12, fill=lo, out=dark, ow=3)
        R(-100, -42, 100, 44, 8, fill=dark, out=mid, ow=2)
        R(-44, -28, 44, -4, 4, fill=lo)
        for bx in [-44, -18, 8, 34]:
            E(bx, 12, bx + 18, 30, fill=accent or hi, out=dark, ow=2)
        R(-86, -12, -62, 32, 4, fill=mid, out=hi, ow=2)
        R(62, -12, 86, 32, 4, fill=mid, out=hi, ow=2)

    elif pid == "pcengine":
        R(-76, -64, 76, 62, 10, fill=hi, out=dark, ow=3)
        R(-66, -54, 66, 52, 6, fill=mid)
        R(-44, -40, 44, 12, 4, fill=dark, out=lo, ow=2)
        R(-36, -32, 36, 4, 2, fill=accent or lo)
        for gx in range(-58, 60, 12):
            R(gx, 24, gx + 6, 46, 2, fill=dark)

    elif pid == "nes":
        R(-108, -50, 108, 52, 6, fill=hi, out=dark, ow=3)
        R(-104, -46, 104, -8, 4, fill=mid)
        R(-104, -8, 104, 48, 4, fill=lo)
        # Faixa preta vertical direita caracteristica
        R(32, -46, 86, 48, 2, fill=dark)
        # Tampa cartucho
        R(-88, -32, 24, -10, 2, fill=mid, out=dark, ow=2)
        # Power / Reset
        R(-86, 16, -62, 34, 3, fill=accent or dark, out=dark, ow=2)
        R(-54, 16, -30, 34, 3, fill=hi, out=dark, ow=2)
        # 2 portas de controle
        R(38, 12, 56, 40, 3, fill=dark, out=hi, ow=1)
        R(62, 12, 80, 40, 3, fill=dark, out=hi, ow=1)

    elif pid == "mastersystem":
        R(-112, -48, 112, 50, 8, fill=dark, out=mid, ow=3)
        R(-106, -42, 106, 44, 6, fill=lo)
        R(-100, -34, 20, -4, 4, fill=dark)
        P([(-96, -2), (102, -2), (90, 28), (-96, 28)], fill=dark, out=hi, ow=2)
        if accent:
            L([(-94, -2), (100, -2)], fill=accent, w=4)
            R(28, -28, 92, -10, 2, fill=accent)
        R(-88, 30, -56, 40, 2, fill=hi)
        R(56, 30, 88, 40, 2, fill=hi)

    elif pid in ("gb", "gbc"):
        R(-50, -76, 50, 76, 14, fill=accent or hi, out=dark, ow=3)
        R(-44, -70, 44, 70, 10, fill=accent or mid)
        R(-36, -60, 36, 4, 6, fill=dark)
        scr_col = (120, 146, 82) if pid == "gb" else (74, 180, 200)
        R(-26, -50, 26, -8, 2, fill=scr_col if accent else lo)
        # D-pad
        R(-28, 20, -18, 48, 2, fill=dark)
        R(-37, 29, -9, 39, 2, fill=dark)
        # Botoes A/B
        btn_c = (164, 48, 98) if pid == "gb" else dark
        E(12, 26, 24, 38, fill=btn_c if accent else hi, out=dark, ow=1)
        E(26, 16, 38, 28, fill=btn_c if accent else hi, out=dark, ow=1)
        # Select / Start inclinados
        L([(-12, 58), (-2, 52)], fill=dark, w=4)
        L([(4, 58), (14, 52)], fill=dark, w=4)

    elif pid == "gamegear":
        R(-114, -48, 114, 48, 40, fill=dark, out=hi, ow=3)
        R(-108, -42, 108, 42, 34, fill=lo)
        R(-50, -32, 50, 30, 8, fill=dark, out=mid, ow=2)
        R(-40, -24, 40, 22, 3, fill=accent or (44, 74, 96))
        E(-98, -16, -66, 16, fill=dark, out=mid, ow=2)
        R(-86, -12, -78, 12, 2, fill=hi)
        R(-94, -4, -70, 4, 2, fill=hi)
        E(70, 2, 86, 18, fill=hi)
        E(88, -14, 104, 2, fill=hi)


def make_plat_heroes():
    """20 ilustracoes metalicas esculpidas dos consoles (280x190, paleta 256 RGBA)."""
    W, H = 280, 190
    S = 2
    cw, ch = W * S, H * S
    palettes = {
        "dreamcast": ((230, 232, 236), (186, 190, 198), (122, 128, 138), (24, 28, 34), (245, 132, 54), None),
        "saturn":    ((146, 154, 166), (98, 104, 114), (62, 68, 76), (16, 18, 22), (74, 222, 222), None),
        "n64":       ((126, 134, 146), (82, 88, 98), (48, 52, 60), (14, 16, 20), (255, 159, 67), (74, 222, 222)),
        "psx":       ((202, 208, 216), (156, 162, 172), (104, 110, 120), (20, 24, 30), (155, 107, 255), (74, 222, 222)),
        "psp":       ((108, 116, 128), (62, 68, 76), (32, 36, 44), (10, 12, 16), (48, 168, 192), None),
        "nds":       ((182, 192, 202), (132, 140, 150), (76, 82, 92), (18, 22, 28), (74, 198, 152), None),
        "pico8":     ((198, 202, 212), (144, 150, 160), (84, 90, 100), (22, 24, 32), (255, 119, 168), None),
        "gba":       ((136, 112, 218), (94, 78, 166), (62, 52, 112), (18, 16, 30), (124, 94, 212), (56, 72, 108)),
        "snes":      ((212, 214, 220), (168, 172, 180), (120, 126, 136), (26, 28, 34), (132, 102, 202), (104, 86, 158)),
        "megadrive": ((118, 124, 134), (72, 76, 84), (42, 46, 52), (14, 16, 20), (235, 148, 62), None),
        "segacd":    ((124, 130, 140), (74, 78, 86), (44, 48, 56), (14, 16, 20), (74, 222, 222), None),
        "sega32x":   ((122, 128, 138), (74, 78, 86), (40, 44, 52), (14, 16, 20), (244, 114, 182), None),
        "fbneo":     ((142, 148, 158), (88, 94, 104), (48, 52, 60), (16, 18, 24), (248, 198, 48), (74, 222, 222)),
        "neogeo":    ((116, 122, 132), (68, 72, 80), (38, 42, 48), (12, 14, 18), (251, 146, 60), None),
        "pcengine":  ((218, 220, 226), (174, 178, 186), (118, 124, 134), (26, 28, 34), (110, 247, 178), None),
        "nes":       ((216, 218, 222), (168, 172, 178), (108, 112, 118), (22, 24, 28), (228, 82, 82), None),
        "mastersystem": ((118, 124, 134), (72, 76, 84), (42, 46, 52), (14, 16, 20), (56, 189, 248), None),
        "gbc":       ((146, 210, 88), (108, 168, 62), (72, 112, 44), (20, 28, 18), (132, 198, 72), None),
        "gb":        ((206, 208, 204), (166, 168, 164), (118, 122, 118), (28, 30, 28), (192, 194, 190), None),
        "gamegear":  ((102, 108, 118), (62, 66, 74), (36, 40, 46), (14, 16, 20), (52, 211, 153), None),
    }

    # Iluminacao vertical de estudio (realce branco suave no topo, sombra sutil na base)
    sheen_col = Image.new("RGBA", (1, ch), (0, 0, 0, 0))
    split_y = int(ch * 0.55)
    for y in range(ch):
        if y < split_y:
            a = int(46 * (1.0 - y / max(1, split_y)))
            sheen_col.putpixel((0, y), (255, 255, 255, a))
        else:
            t = (y - split_y) / max(1, (ch - 1) - split_y)
            a = int(48 * t)
            sheen_col.putpixel((0, y), (0, 0, 0, a))
    sheen_full = sheen_col.resize((cw, ch), Image.Resampling.NEAREST)
    sheen_rgb = Image.new("RGBA", (cw, ch), (0, 0, 0, 0))
    sheen_rgb.paste(sheen_full, (0, 0))
    sheen_a = sheen_full.split()[3]

    heroes = []
    for pid in PLATFORM_IDS:
        hi, mid, lo, dark, acc, acc2 = palettes[pid]
        art = Image.new("RGBA", (cw, ch), (0, 0, 0, 0))
        d = ImageDraw.Draw(art)
        _draw_console_art(d, cw, ch, pid, hi, mid, lo, dark, acc, acc2)
        # Aplica brilho metalico vertical respeitando a silhueta anti-aliased
        art_alpha = art.split()[3]
        sheen_masked = sheen_rgb.copy()
        sheen_masked.putalpha(ImageChops.multiply(sheen_a, art_alpha))
        art.alpha_composite(sheen_masked)
        # Sombra projetada suave + contato abaixo do console
        canvas = Image.new("RGBA", (cw, ch), (0, 0, 0, 0))
        sh = Image.new("RGBA", (cw, ch), (0, 0, 0, 0))
        sh.paste((0, 0, 0, 175), (0, 10 * S), art.split()[3])
        sh = sh.filter(ImageFilter.GaussianBlur(7 * S))
        canvas.alpha_composite(sh)
        canvas.alpha_composite(art)
        final = canvas.resize((W, H), Image.Resampling.LANCZOS)
        heroes.append(quantize_rgba_256(final))
    return heroes


def main():
    if len(sys.argv) != 3:
        print(f"Uso: {sys.argv[0]} <saida.h> <saida.bin>", file=sys.stderr)
        return 1

    hdr_path, bin_path = sys.argv[1], sys.argv[2]
    os.makedirs(os.path.dirname(os.path.abspath(hdr_path)), exist_ok=True)
    os.makedirs(os.path.dirname(os.path.abspath(bin_path)), exist_ok=True)

    blob = bytearray()
    entries = []

    def add_blob(name, data):
        while len(blob) % 16 != 0:
            blob.append(0)
        off = len(blob)
        blob.extend(data)
        entries.append((name, off, len(data)))
        return off

    def add_rgba(name, img):
        return add_blob(name, pil_to_u32_bytes(img)), img.width, img.height

    badge = make_ultraos_badge()
    off_badge, bw, bh = add_rgba("UI_SPR_ULTRAOS_BADGE", badge)

    spec = make_recess_pocket(286, 106, 10, glass_tint=None, ruler=False)
    off_spec, sw, sh = add_rgba("UI_SPR_DECK_SPEC", spec)

    therm = make_recess_pocket(346, 124, 12, glass_tint=((10, 18, 19), (16, 26, 26)), ruler=True)
    off_therm, tw, th = add_rgba("UI_SPR_DECK_THERM", therm)

    stat = make_recess_pocket(488, 122, 12, glass_tint=((11, 14, 17), (18, 22, 27)), ruler=False)
    off_stat, stw, sth = add_rgba("UI_SPR_DECK_STAT", stat)

    dial_act = make_dial_active()
    off_dact, daw, dah = add_rgba("UI_SPR_DIAL_ACTIVE", dial_act)

    dial_ring = make_dial_ring()
    off_dring, drw, drh = add_rgba("UI_SPR_DIAL_RING", dial_ring)

    cat_icons = make_cat_icons()
    cat_offs = []
    for i, ic in enumerate(cat_icons):
        o, cw, ch = add_rgba(f"UI_SPR_CAT_ICON_{i}", ic)
        cat_offs.append(o)

    row_foc = make_row_focus()
    off_rfoc, rfw, rfh = add_rgba("UI_SPR_ROW_FOCUS", row_foc)

    plate_9s = make_plate_9slice()
    off_p9, p9w, p9h = add_rgba("UI_SPR_PLATE_9S", plate_9s)

    frame_9s = make_showcase_frame_9slice()
    off_f9, f9w, f9h = add_rgba("UI_SPR_FRAME_9S", frame_9s)

    rec_9s = make_recess_9slice()
    off_r9, r9w, r9h = add_rgba("UI_SPR_RECESS_9S", rec_9s)

    bolts = make_bolt_corners()
    bolt_offs = []
    for i, bc in enumerate(bolts):
        o, bcw, bch = add_rgba(f"UI_SPR_BOLT_{i}", bc)
        bolt_offs.append(o)

    heroes = make_plat_heroes()
    hero_pal_offs = []
    hero_idx_offs = []
    for i, (pal_b, idx_b) in enumerate(heroes):
        hero_pal_offs.append(add_blob(f"UI_SPR_PLAT_HERO_PAL_{i}", pal_b))
        hero_idx_offs.append(add_blob(f"UI_SPR_PLAT_HERO_IDX_{i}", idx_b))

    with open(bin_path, "wb") as bf:
        bf.write(blob)

    with open(hdr_path, "w", encoding="utf-8") as hf:
        hf.write("/* Gerado automaticamente por tools/build/gen-ui-assets.py — nao editar */\n")
        hf.write("#ifndef ULTRAOS_UI_ASSETS_H\n")
        hf.write("#define ULTRAOS_UI_ASSETS_H\n\n")
        hf.write("#include <stdint.h>\n\n")
        hf.write("extern const uint8_t ultraos_ui_blob_start[];\n")
        hf.write("extern const uint8_t ultraos_ui_blob_end[];\n\n")

        hf.write(f"#define UI_BLOB_SIZE {len(blob)}u\n\n")
        hf.write(f"#define UI_BADGE_W {bw}\n#define UI_BADGE_H {bh}\n")
        hf.write(f"#define UI_DECK_SPEC_W {sw}\n#define UI_DECK_SPEC_H {sh}\n")
        hf.write(f"#define UI_DECK_THERM_W {tw}\n#define UI_DECK_THERM_H {th}\n")
        hf.write(f"#define UI_DECK_STAT_W {stw}\n#define UI_DECK_STAT_H {sth}\n")
        hf.write(f"#define UI_DIAL_SZ {daw}\n")
        hf.write(f"#define UI_CAT_ICON_SZ {cw}\n")
        hf.write(f"#define UI_ROW_FOC_W {rfw}\n#define UI_ROW_FOC_H {rfh}\n")
        hf.write(f"#define UI_PLATE_9S_W {p9w}\n#define UI_PLATE_9S_H {p9h}\n#define UI_PLATE_9S_M 40\n")
        hf.write(f"#define UI_FRAME_9S_W {f9w}\n#define UI_FRAME_9S_H {f9h}\n#define UI_FRAME_9S_M 44\n")
        hf.write(f"#define UI_RECESS_9S_W {r9w}\n#define UI_RECESS_9S_H {r9h}\n#define UI_RECESS_9S_M 26\n")
        hf.write(f"#define UI_BOLT_SZ {bcw}\n")
        hf.write("#define UI_PLAT_HERO_W 280\n#define UI_PLAT_HERO_H 190\n\n")

        hf.write("static inline const uint32_t *ui_spr_u32(uint32_t off) {\n")
        hf.write("    return (const uint32_t *)(const void *)(ultraos_ui_blob_start + off);\n")
        hf.write("}\n")
        hf.write("static inline const uint8_t *ui_spr_u8(uint32_t off) {\n")
        hf.write("    return ultraos_ui_blob_start + off;\n")
        hf.write("}\n\n")

        hf.write(f"#define UI_OFF_BADGE {off_badge}u\n")
        hf.write(f"#define UI_OFF_DECK_SPEC {off_spec}u\n")
        hf.write(f"#define UI_OFF_DECK_THERM {off_therm}u\n")
        hf.write(f"#define UI_OFF_DECK_STAT {off_stat}u\n")
        hf.write(f"#define UI_OFF_DIAL_ACTIVE {off_dact}u\n")
        hf.write(f"#define UI_OFF_DIAL_RING {off_dring}u\n")
        hf.write(f"#define UI_OFF_ROW_FOCUS {off_rfoc}u\n")
        hf.write(f"#define UI_OFF_PLATE_9S {off_p9}u\n")
        hf.write(f"#define UI_OFF_FRAME_9S {off_f9}u\n")
        hf.write(f"#define UI_OFF_RECESS_9S {off_r9}u\n\n")

        hf.write("static const uint32_t UI_OFF_CAT_ICON[5] = { " + ", ".join(f"{o}u" for o in cat_offs) + " };\n")
        hf.write("static const uint32_t UI_OFF_BOLT[4] = { " + ", ".join(f"{o}u" for o in bolt_offs) + " };\n")
        hf.write("static const uint32_t UI_OFF_PLAT_HERO_PAL[20] = {\n    " + ", ".join(f"{o}u" for o in hero_pal_offs) + "\n};\n")
        hf.write("static const uint32_t UI_OFF_PLAT_HERO_IDX[20] = {\n    " + ", ".join(f"{o}u" for o in hero_idx_offs) + "\n};\n\n")
        hf.write("#endif /* ULTRAOS_UI_ASSETS_H */\n")

    print(f"[OK] UI assets gerados: {bin_path} ({len(blob)} B / {len(blob)/1024.0:.1f} KB, {len(entries)} entradas)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
