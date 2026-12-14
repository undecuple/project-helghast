#!/usr/bin/env python3
"""Render the RecompLauncher cover, backdrop, logo, icon, and contact sheet."""

import argparse
import random
from dataclasses import dataclass
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw, ImageFilter

import installer_art as art

TITLE_TRACK = 0.06
LABEL_TRACK = 0.08
TAGLINE_TRACK = 0.04
TAGLINE = art.TAG_WIDE
SS = art.SS


@dataclass(frozen=True)
class Panel:
    size: tuple[int, int]
    frame: int
    bracket_inset: int
    bracket_length: int
    horizon: int
    tag_box: tuple[int, int, int, int]  # x, y, width, height
    tag_top: int
    tag_cap: int
    title_box: tuple[int, int, int, int]
    title_cap: int
    rule_y: int
    tagline_top: int
    tagline_cap: int
    band: tuple[int, int, int, int]
    shade_end: int = 0


COVER = Panel(
    size=(600, 900), frame=24, bracket_inset=14, bracket_length=72,
    horizon=540, tag_box=(40, 555, 282, 28),
    tag_top=562, tag_cap=14, title_box=(40, 610, 520, 142), title_cap=64,
    rule_y=762, tagline_top=782, tagline_cap=18,
    band=(40, 828, 560, 844),
)
BACKDROP = Panel(
    size=(1920, 620), frame=16, bracket_inset=8, bracket_length=96,
    horizon=460, tag_box=(96, 88, 321, 32),
    tag_top=96, tag_cap=16, title_box=(96, 150, 764, 204), title_cap=92,
    rule_y=380, tagline_top=402, tagline_cap=26,
    band=(96, 580, 1824, 594), shade_end=989,
)
ICON_SIZE = (512, 512)
ICON_SAFE = (32, 32, 480, 480)
LOGO_SIZE = (1600, 240)
LOGO_SAFE = (40, 40, 1560, 200)


def skyline(draw, width, horizon, max_height, scale, seed, fill, light):
    """Build a stepped skyline with sparse lit windows and mast lights."""
    rng = random.Random(seed)
    x = 0
    while x < width:
        tower_width = rng.randint(round(28 * scale), round(90 * scale))
        height = rng.randint(max_height // 4, max_height)
        top = horizon - height
        draw.rectangle((x, top, x + tower_width, horizon - 1), fill=fill)
        if rng.random() < 0.6:
            step_width = round(tower_width * rng.uniform(0.35, 0.7))
            step_x = x + (tower_width - step_width) // 2
            step_top = top - round(height * rng.uniform(0.08, 0.2))
            draw.rectangle((step_x, step_top, step_x + step_width, top), fill=fill)
            top = step_top
        if rng.random() < 0.35:
            center = x + tower_width // 2
            mast_top = top - round(max_height * rng.uniform(0.1, 0.25))
            thickness = max(1, round(2 * scale))
            draw.rectangle((center - thickness, mast_top, center + thickness, top), fill=fill)
            radius = max(2, round(3 * scale))
            draw.ellipse((center - radius, mast_top - radius, center + radius, mast_top + radius), fill=light)
        for y in range(horizon - height + 14, horizon - 10, 26):
            if rng.random() < 0.25:
                window_x = x + rng.randint(4, tower_width - 10)
                draw.rectangle((window_x, y, window_x + 5, y + 2), fill=light)
        x += tower_width + rng.randint(0, 10)


def scene(size, horizon, seed, max_height):
    width, height = size
    img = art.ground(width, height, glow_ry=0.92)
    draw = ImageDraw.Draw(img)
    draw.rectangle((0, horizon + 1, width - 1, height - 1), fill=art.rgb("bg"))
    scale = min(size) / 600
    skyline(draw, width, horizon, max_height, scale, seed + 1, art.rgb("line"), art.rgb("glow"))
    skyline(draw, width, horizon, max_height * 2 // 3, scale, seed, art.rgb("glow"), art.rgb("red"))
    return art.scanlines(img)


def brackets(draw, size, inset, length):
    # The helper takes inclusive rectangle coordinates and a distance between endpoints.
    art.brackets(draw, inset, inset, size[0] - inset - 1, size[1] - inset - 1,
                 length - 1, 4, art.rgb("red-hi"))


def hazard(img, bounds):
    left, top, right, bottom = bounds
    img.paste(art.stripes(right - left, bottom - top, 26, art.rgb("red"), art.rgb("line")), (left, top))


def letters(fonts, role, text, cap, track):
    """Rasterize an uppercase run at 4x, then use the ink bounds for grid placement."""
    font, width, _ = art.fit(fonts, role, text, 10000 * SS, round(cap * SS), track)
    mask = Image.new("L", (round(width) + 2 * SS, (round(cap) + 4) * SS))
    art.draw_text(ImageDraw.Draw(mask), (SS, 2 * SS), text, font, 255, track)
    return mask.crop(mask.getbbox())


def text_at(img, fonts, text, x, top, cap, max_width, role, track, ink, *, centered=False):
    mask = letters(fonts, role, text, cap, track)
    width = round(mask.width * cap / mask.height)
    if width > max_width:
        raise ValueError(f"{text} is {width}px wide at cap {cap}; the grid allows {max_width}px")
    if centered:
        x += (max_width - width) // 2
    img.paste(art.rgb(ink), (x, top, x + width, top + cap),
              mask.resize((width, cap), Image.Resampling.LANCZOS))


def make_panel(fonts, grid, seed, max_height):
    width, height = grid.size
    img = scene(grid.size, grid.horizon, seed, max_height)
    text_x, title_top, column_width, title_height = grid.title_box
    if grid.shade_end:
        # Uniform shade in the text column, fading to the untouched sky at its right edge.
        column_end = text_x + column_width
        mask = Image.new("L", (grid.shade_end, 1))
        mask.putdata([round(186 * min(1, (grid.shade_end - x) / (grid.shade_end - column_end)))
                      for x in range(grid.shade_end)])
        img.paste(art.rgb("bg"), (0, 0, grid.shade_end, grid.horizon),
                  mask.resize((grid.shade_end, grid.horizon), Image.Resampling.NEAREST))

    draw = ImageDraw.Draw(img)
    draw.line((0, grid.horizon, width - 1, grid.horizon), fill=art.rgb("red"))
    inset = grid.frame
    draw.rectangle((inset, inset, width - inset - 1, height - inset - 1), outline=art.rgb("line"), width=2)
    brackets(draw, grid.size, grid.bracket_inset, grid.bracket_length)

    x, y, tag_width, tag_height = grid.tag_box
    draw.rectangle((x, y, x + tag_width - 1, y + tag_height - 1), fill=art.rgb("red-hi"))
    text_at(img, fonts, art.TAG_TEXT, x, grid.tag_top, grid.tag_cap, tag_width, "small", LABEL_TRACK, "bg",
            centered=True)
    first, second = art.WORDMARK
    text_at(img, fonts, first, text_x, title_top, grid.title_cap, column_width, "head", TITLE_TRACK, "text")
    second_top = title_top + title_height - grid.title_cap
    text_at(img, fonts, second, text_x, second_top, grid.title_cap, column_width, "head", TITLE_TRACK, "red-hi")
    draw.rectangle((text_x, grid.rule_y, text_x + column_width - 1, grid.rule_y + 3), fill=art.rgb("red"))
    text_at(img, fonts, TAGLINE, text_x, grid.tagline_top, grid.tagline_cap, column_width, "small", TAGLINE_TRACK,
            "text")
    hazard(img, grid.band)
    return img


def make_icon(fonts):
    img = scene(ICON_SIZE, 420, seed=11, max_height=140)
    # Isolate the chevrons from the tile's own frame and dark ground.
    tile = art.tile(fonts, *ICON_SIZE, bar=False)
    left, top, right, _ = ICON_SAFE
    emblem = tile.crop((left, top, right, 332))
    ground = max(art.rgb("glow"))
    red = art.rgb("red")[0]
    mask = emblem.getchannel("R").point(lambda value: min(255, max(0, round(255 * (value - ground) / (red - ground)))))
    img.paste(emblem, (left, 72), mask)
    ImageDraw.Draw(img).line((0, 420, 511, 420), fill=art.rgb("red"))
    brackets(ImageDraw.Draw(img), ICON_SIZE, 10, 120)
    hazard(img, (left, 448, right, 476))
    return img


def make_logo(fonts):
    cap = 117.5
    left, top, right, bottom = LOGO_SAFE
    width, height = right - left, bottom - top
    first, second = art.WORDMARK
    font, advance, _ = art.fit(fonts, "head", f"{first} {second}", 10000 * SS, round(cap * SS), TITLE_TRACK)
    layers = []
    raw_size = (round(advance) + 2 * SS, (round(cap) + 4) * SS)
    second_x = SS + art.text_w(font, first + " ", TITLE_TRACK) + font.size * TITLE_TRACK
    for word, x, ink in ((first, SS, "text"), (second, second_x, "red-hi")):
        layer = Image.new("L", raw_size)
        art.draw_text(ImageDraw.Draw(layer), (x, 2 * SS), word, font, 255, TITLE_TRACK)
        layers.append((layer, ink))
    bounds = ImageChops.lighter(layers[0][0], layers[1][0]).getbbox()
    # Fit the one-line mark to the padded width while keeping its grid cap height.
    ink_size = (width - 32, round(cap))
    masks = []
    for layer, ink in layers:
        fitted = Image.new("L", (width, height))
        fitted.paste(layer.crop(bounds).resize(ink_size, Image.Resampling.LANCZOS),
                     ((width - ink_size[0]) // 2, (height - ink_size[1]) // 2))
        masks.append((fitted, ink))
    combined = ImageChops.lighter(masks[0][0], masks[1][0])
    edge = combined.filter(ImageFilter.MaxFilter(11)).filter(ImageFilter.GaussianBlur(3))
    mark = Image.new("RGBA", (width, height), art.rgb("bg"))
    mark.putalpha(edge.point(lambda alpha: round(alpha * 0.8)))
    for mask, ink in masks:
        layer = Image.new("RGBA", mark.size, art.rgb(ink))
        layer.putalpha(mask)
        mark.alpha_composite(layer)
    img = Image.new("RGBA", LOGO_SIZE)
    img.paste(mark, (left, top))
    return img


def contact_sheet(cover, backdrop, logo, icon):
    sheet = Image.new("RGB", (1960, 1600), art.rgb("bg"))
    sheet.paste(backdrop, (20, 20))
    sheet.paste(cover, (20, 660))
    sheet.paste(icon, (640, 660))
    logo_preview = logo.resize((740, 111), Image.Resampling.LANCZOS)
    board = Image.new("RGB", (780, 151), art.rgb("text"))
    board.paste(logo_preview, (20, 20), logo_preview)
    sheet.paste(board, (1160, 660))
    return sheet


def render(fonts_dir, out):
    fonts = art.Fonts(fonts_dir)
    cover = make_panel(fonts, COVER, seed=3, max_height=290)
    backdrop = make_panel(fonts, BACKDROP, seed=7, max_height=318)
    logo, icon = make_logo(fonts), make_icon(fonts)
    out.mkdir(parents=True, exist_ok=True)
    for name, img in {
        "cover-600x900.png": cover, "backdrop-1920x620.png": backdrop,
        "logo.png": logo, "icon-512x512.png": icon,
        "preview-contact-sheet.png": contact_sheet(cover, backdrop, logo, icon),
    }.items():
        img.save(out / name, optimize=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fonts", required=True, type=Path, help="directory with Rajdhani Bold and Medium TTFs")
    parser.add_argument("--out", required=True, type=Path, help="output directory for the five PNGs")
    args = parser.parse_args()
    try:
        render(args.fonts, args.out)
    except (OSError, ValueError) as exc:
        parser.exit(1, f"hub_art: {exc}\n")


if __name__ == "__main__":
    main()
