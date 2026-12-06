"""Generate MicFilter application icons using only the Python standard library.

The geometry and palette match assets/readme-banner.svg and docs/images/how-it-works.svg:
a dark slate-navy tile (#0f172a -> #172c3c), a luminous teal-mint rim for crisp
separation on both dark and light themes, a soft ambient glow, subtle flanking
soundwave bars at 32px+, and optical tuning for sharp 16px and 24px tray icons.

Drop-in compatible with scripts/generate-icon.py (writes assets/micfilter.ico when run
from scripts/) and writes icon-{256,48,24,16}.png when run standalone.
"""
import argparse
import math
from pathlib import Path
import struct
import zlib


DEFAULT_ICO_SIZES = (16, 24, 32, 48, 64, 128, 256)
DEFAULT_PNG_SIZES = (256, 48, 24, 16)


def _clamp(v, lo=0.0, hi=1.0):
    return lo if v < lo else (hi if v > hi else v)


def _smoothstep(edge0, edge1, x):
    t = _clamp((x - edge0) / (edge1 - edge0))
    return t * t * (3.0 - 2.0 * t)


def _sd_round_rect(x, y, cx, cy, hx, hy, r):
    qx = abs(x - cx) - (hx - r)
    qy = abs(y - cy) - (hy - r)
    return math.hypot(max(qx, 0.0), max(qy, 0.0)) + min(max(qx, qy), 0.0) - r


def _sd_segment(x, y, ax, ay, bx, by):
    dx = bx - ax
    dy = by - ay
    l2 = dx * dx + dy * dy
    if l2 == 0.0:
        return math.hypot(x - ax, y - ay)
    t = _clamp(((x - ax) * dx + (y - ay) * dy) / l2)
    return math.hypot(x - (ax + t * dx), y - (ay + t * dy))


def _sd_u_cradle(x, y, cx, cy, r, top_ext):
    dx = abs(x - cx)
    dy = y - cy
    if dy >= 0.0:
        return abs(math.hypot(dx, dy) - r)
    vy = _clamp(dy, -top_ext, 0.0)
    return math.hypot(dx - r, dy - vy)


def _blend(dst, src_rgb, src_a):
    if src_a <= 0.0:
        return dst
    dr, dg, db, da = dst
    sr, sg, sb = src_rgb
    out_a = src_a + da * (1.0 - src_a)
    if out_a <= 1e-6:
        return (0.0, 0.0, 0.0, 0.0)
    inv = 1.0 / out_a
    keep = da * (1.0 - src_a)
    return (
        (sr * src_a + dr * keep) * inv,
        (sg * src_a + dg * keep) * inv,
        (sb * src_a + db * keep) * inv,
        out_a,
    )


def render_png(size):
    """Render one RGBA PNG frame of the MicFilter icon at `size` x `size` pixels."""
    px = 1.0 / size
    aa = max(px * 0.92, 1.0 / 512.0)

    small = size <= 24
    tiny = size <= 16

    # Snap tile straight edges to exact integer pixel boundaries so 16/24/48px have zero blurry fringe.
    if tiny:
        margin_px = 0.0
    elif small:
        margin_px = 1.0
    else:
        margin_px = max(1.0, round(size * 0.04))
    half = 0.5 - margin_px / size
    rad = 0.22 * (half * 2.0)

    # Subtle dark outer margin at 48px+ keeps edges razor-sharp on light backgrounds;
    # luminous teal inner rim keeps the tile crisp on pure black and dark taskbars.
    rim_inset = 0.008 if size >= 48 else 0.0
    rim_w = max(0.015, px * 1.05) if not tiny else px * 1.05

    # Microphone geometry derived from assets/readme-banner.svg (y=63..203, center=133).
    mx = 0.5
    if tiny:
        u = 0.65 / 140.0
        my = 0.495
        cap_top = my + (63.0 - 133.0) * u
        cap_bot = my + (152.0 - 133.0) * u
        cap_r = 18.5 * u
        cradle_cy = my + (131.0 - 133.0) * u
        cradle_r = 45.0 * u
        cradle_top = 8.0 * u
        stem_top = cradle_cy + cradle_r
        stem_bot = my + (200.0 - 133.0) * u
        base_half = 24.0 * u
        sw = px * 0.58
    elif small:
        u = 0.615 / 140.0
        my = 0.495
        cap_top = my + (63.0 - 133.0) * u
        cap_bot = my + (155.0 - 133.0) * u
        cap_r = 23.0 * u
        cradle_cy = my + (132.0 - 133.0) * u
        cradle_r = 44.5 * u
        cradle_top = 7.5 * u
        stem_top = cradle_cy + cradle_r
        stem_bot = my + (202.0 - 133.0) * u
        base_half = 22.0 * u
        sw = max(9.4 * u, px * 1.15) * 0.5
    else:
        u = 0.575 / 140.0
        my = 0.496
        cap_top = my + (63.0 - 133.0) * u
        cap_bot = my + (158.0 - 133.0) * u
        cap_r = 26.5 * u
        cradle_cy = my + (133.0 - 133.0) * u
        cradle_r = 44.0 * u
        cradle_top = 7.0 * u
        stem_top = my + (177.0 - 133.0) * u
        stem_bot = my + (203.0 - 133.0) * u
        base_half = 21.0 * u
        sw = max(9.2 * u, px * 1.05) * 0.5

    cap_cy = 0.5 * (cap_top + cap_bot)
    cap_hy = 0.5 * (cap_bot - cap_top)
    cap_hx = cap_r
    cap_span = max(cap_bot - cap_top, 1e-5)
    mark_span = max(stem_bot - cap_top, 1e-5)

    # Subtle flanking soundwave bars at 32px+ echoing assets/readme-banner.svg.
    show_bars = size >= 32
    bar_r = max(3.9 * u, px * 0.62)
    bar_cy = cap_cy + 0.012
    bar1_dx = cradle_r + 20.5 * u
    bar2_dx = cradle_r + 36.0 * u
    bar1_hh = 23.0 * u
    bar2_hh = 11.0 * u

    # Brand palette: #0f172a -> #172c3c slate-navy surface, #5eead4 mint-teal mark.
    c_bg0 = (15 / 255, 23 / 255, 42 / 255)
    c_bg1 = (23 / 255, 44 / 255, 60 / 255)
    c_mint = (94 / 255, 234 / 255, 212 / 255)
    c_mint_hi = (153 / 255, 246 / 255, 228 / 255)
    c_teal = (45 / 255, 212 / 255, 191 / 255)

    bits = bytearray()
    for row in range(size):
        bits.append(0)  # PNG scanline filter: none.
        y = (row + 0.5) / size
        top_sheen = (1.0 - _smoothstep(0.0, 0.20, y - (0.5 - half))) * 0.045
        vt = _clamp((y - cap_top) / mark_span)
        mark_rgb = (
            c_mint_hi[0] * (1.0 - vt * 0.65) + c_teal[0] * (vt * 0.65),
            c_mint_hi[1] * (1.0 - vt * 0.65) + c_teal[1] * (vt * 0.65),
            c_mint_hi[2] * (1.0 - vt * 0.65) + c_teal[2] * (vt * 0.65),
        )
        ct = _clamp((y - cap_top) / cap_span)

        for col in range(size):
            x = (col + 0.5) / size

            # 1. Rounded-square tile coverage.
            d_tile = _sd_round_rect(x, y, 0.5, 0.5, half, half, rad)
            tile_cov = _clamp(0.5 - d_tile / aa)
            if tile_cov <= 0.0:
                bits.extend((0, 0, 0, 0))
                continue

            # Diagonal slate-navy gradient + soft radial ambient glow behind the mic.
            gt = _clamp((x + y) * 0.5)
            br = c_bg0[0] + (c_bg1[0] - c_bg0[0]) * gt
            bg = c_bg0[1] + (c_bg1[1] - c_bg0[1]) * gt
            bb = c_bg0[2] + (c_bg1[2] - c_bg0[2]) * gt

            gd = math.hypot(x - 0.5, y - 0.43)
            glow = (1.0 - _smoothstep(0.0, 0.43, gd)) ** 1.65 * 0.25
            br = br * (1.0 - glow) + c_mint[0] * glow
            bg = bg * (1.0 - glow) + c_mint[1] * glow
            bb = bb * (1.0 - glow) + c_mint[2] * glow

            if top_sheen > 0.0:
                br += (1.0 - br) * top_sheen
                bg += (1.0 - bg) * top_sheen
                bb += (1.0 - bb) * top_sheen

            col_f = (br, bg, bb, 1.0)

            # 2. Luminous teal inner rim (top-left highlight -> bottom-right shade).
            if rim_inset > 0.0:
                d_rim = abs(d_tile + rim_inset + rim_w * 0.5) - rim_w * 0.5
                rim_cov = _clamp(0.5 - d_rim / aa)
            else:
                rim_cov = _clamp((d_tile + rim_w) / aa)
            if rim_cov > 0.0:
                spec = _clamp(1.0 - (x + y) * 0.48)
                rim_a = (0.30 + 0.30 * spec) if not tiny else (0.42 + 0.26 * spec)
                rim_rgb = (
                    c_teal[0] + (c_mint_hi[0] - c_teal[0]) * spec,
                    c_teal[1] + (c_mint_hi[1] - c_teal[1]) * spec,
                    c_teal[2] + (c_mint_hi[2] - c_teal[2]) * spec,
                )
                col_f = _blend(col_f, rim_rgb, rim_cov * rim_a)

            # 3. Flanking soundwave bars (32px+).
            if show_bars:
                dx_abs = abs(x - mx)
                d_b1 = _sd_segment(dx_abs, y, bar1_dx, bar_cy - bar1_hh, bar1_dx, bar_cy + bar1_hh) - bar_r
                d_b2 = _sd_segment(dx_abs, y, bar2_dx, bar_cy - bar2_hh, bar2_dx, bar_cy + bar2_hh) - bar_r
                c_b1 = _clamp(0.5 - d_b1 / aa)
                c_b2 = _clamp(0.5 - d_b2 / aa)
                if c_b1 > 0.0:
                    col_f = _blend(col_f, c_mint, c_b1 * 0.50)
                if c_b2 > 0.0:
                    col_f = _blend(col_f, c_mint, c_b2 * 0.26)

            # 4. Microphone capsule (translucent glass tint inside; solid at 16px).
            d_cap = _sd_round_rect(x, y, mx, cap_cy, cap_hx, cap_hy, cap_r)
            fill_cov = _clamp(0.5 - d_cap / aa)
            if fill_cov > 0.0:
                if tiny:
                    col_f = _blend(col_f, mark_rgb, fill_cov)
                elif small:
                    col_f = _blend(col_f, c_mint, fill_cov * 0.26)
                else:
                    col_f = _blend(col_f, c_mint, fill_cov * 0.19 * (1.0 - ct * 0.60))

            # 5. Exact boolean union of capsule stroke, U-cradle, stem and base.
            d_cap_stroke = d_cap if tiny else (abs(d_cap) - sw)
            d_cradle = _sd_u_cradle(x, y, mx, cradle_cy, cradle_r, cradle_top) - sw
            d_stem = _sd_segment(x, y, mx, stem_top, mx, stem_bot) - sw
            d_base = _sd_segment(x, y, mx - base_half, stem_bot, mx + base_half, stem_bot) - sw
            d_mark = min(d_cap_stroke, d_cradle, d_stem, d_base)
            mark_cov = _clamp(0.5 - d_mark / aa)
            if mark_cov > 0.0:
                col_f = _blend(col_f, mark_rgb, mark_cov)

            bits.extend((
                round(_clamp(col_f[0]) * 255),
                round(_clamp(col_f[1]) * 255),
                round(_clamp(col_f[2]) * 255),
                round(_clamp(col_f[3] * tile_cov) * 255),
            ))

    # Windows 10+ and Linux desktops read PNG-compressed frames natively.
    def chunk(kind, data):
        crc = zlib.crc32(kind + data) & 0xFFFFFFFF
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', crc)

    ihdr = struct.pack('>IIBBBBB', size, size, 8, 6, 0, 0, 0)
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', ihdr) + chunk(b'IDAT', zlib.compress(bits, 9)) + chunk(b'IEND', b'')


def build_ico(sizes=DEFAULT_ICO_SIZES):
    """Pack multiple PNG-compressed sizes into one Windows .ico container."""
    frames = [render_png(size) for size in sizes]
    offset = 6 + 16 * len(sizes)
    entries = bytearray()
    for size, data in zip(sizes, frames):
        entries.extend(struct.pack('<BBBBHHII', size % 256, size % 256, 0, 0, 1, 32, len(data), offset))
        offset += len(data)
    return struct.pack('<HHH', 0, 1, len(sizes)) + entries + b''.join(frames)


def main():
    parser = argparse.ArgumentParser(description='Generate MicFilter PNG and ICO application icons.')
    parser.add_argument('--ico', type=Path, help='Write a multi-size Windows .ico file to this path.')
    parser.add_argument('--png', type=Path, help='Write a 256x256 PNG icon to this path.')
    parser.add_argument('--png-dir', type=Path, help='Write icon-<size>.png files into this directory.')
    parser.add_argument(
        '--sizes',
        type=str,
        default=','.join(str(s) for s in DEFAULT_PNG_SIZES),
        help='Comma-separated PNG sizes to generate with --png-dir (default: 256,48,24,16).',
    )
    args = parser.parse_args()

    script_dir = Path(__file__).resolve().parent
    in_repo_scripts = script_dir.name == 'scripts' and (script_dir.parent / 'assets').is_dir()

    if args.ico is None and args.png is None and args.png_dir is None:
        if in_repo_scripts:
            args.ico = script_dir.parent / 'assets' / 'micfilter.ico'
            args.png = script_dir.parent / 'assets' / 'micfilter.png'
        else:
            args.png_dir = script_dir

    if args.ico is not None:
        args.ico.parent.mkdir(parents=True, exist_ok=True)
        args.ico.write_bytes(build_ico(DEFAULT_ICO_SIZES))
        print(f'Generated {args.ico.name}: {len(DEFAULT_ICO_SIZES)} sizes')

    if args.png is not None:
        args.png.parent.mkdir(parents=True, exist_ok=True)
        args.png.write_bytes(render_png(256))
        print(f'Generated {args.png.name}: 256x256 RGBA PNG')

    if args.png_dir is not None:
        sizes = [int(part.strip()) for part in args.sizes.split(',') if part.strip()]
        args.png_dir.mkdir(parents=True, exist_ok=True)
        for size in sizes:
            out = args.png_dir / f'icon-{size}.png'
            out.write_bytes(render_png(size))
            print(f'Generated {out.name}: {size}x{size} RGBA PNG')


if __name__ == '__main__':
    main()
