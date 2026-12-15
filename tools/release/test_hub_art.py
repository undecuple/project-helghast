#!/usr/bin/env python3
"""Check the rendered RecompLauncher grid and PNG bytes with the Rajdhani faces."""

import argparse
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

import installer_art as art

try:
    from PIL import Image, ImageChops
except ImportError:
    # Same rule as test_installer_art: Pillow is a .#re / art-job dependency, not a runner one (the Windows release job
    # runs this folder before it fetches anything). A skip is printed and exits 0; it is not a pass of the render checks.
    print("test_hub_art: SKIP (no Pillow; run in the .#re shell)")
    sys.exit(0)

import hub_art


def color_mask(img, color, tolerance=0):
    bands = ImageChops.difference(img, Image.new(img.mode, img.size, color)).split()
    distance = bands[0]
    for band in bands[1:]:
        distance = ImageChops.lighter(distance, band)
    return distance.point(lambda value: 255 if value <= tolerance else 0)


class HubArtTest(unittest.TestCase):
    fonts = art.FONTS

    @classmethod
    def setUpClass(cls):
        cls.images = {}
        slots = {
            "cover-600x900.png": ((600, 900), "RGB"),
            "backdrop-1920x620.png": ((1920, 620), "RGB"),
            "icon-512x512.png": ((512, 512), "RGB"),
            "logo.png": ((1600, 240), "RGBA"),
            "preview-contact-sheet.png": ((1960, 1600), "RGB"),
        }
        with tempfile.TemporaryDirectory(prefix="hub-art-test-") as tmp:
            snapshots = []
            for run in ("first", "second"):
                out = Path(tmp) / run
                subprocess.run(
                    [sys.executable, "-B", str(Path(hub_art.__file__)), "--fonts", str(cls.fonts), "--out", str(out)],
                    check=True,
                )
                snapshots.append({p.name: p.read_bytes() for p in out.iterdir()})
            cls.snapshots = snapshots
            for name, (size, mode) in slots.items():
                with Image.open(Path(tmp) / "first" / name) as img:
                    if (img.format, img.size, img.mode) != ("PNG", size, mode):
                        raise AssertionError(f"{name}: expected PNG {size} {mode}, got {img.format} {img.size} {img.mode}")
                    cls.images[name] = img.copy()

    def test_deterministic(self):
        first, second = self.snapshots
        self.assertEqual(first.keys(), self.images.keys())
        self.assertEqual(first.keys(), second.keys())
        for name in first:
            with self.subTest(name=name):
                self.assertTrue(first[name] == second[name], "PNG bytes differ between independent renders")

    def check_brackets(self, img, inset, length):
        expected = Image.new("L", (length + 2, 6))
        expected.paste(255, (1, 1, length + 1, 5))
        expected.paste(255, (1, 5, 5, 6))
        low, high = inset - 1, inset + length + 1
        for corner in (img, img.transpose(Image.Transpose.ROTATE_180)):
            for oriented in (corner, corner.transpose(Image.Transpose.TRANSPOSE)):
                sample = oriented.crop((low, low, high, low + 6))
                self.assertTrue(color_mask(sample, art.rgb("red-hi")).tobytes() == expected.tobytes())

    def check_band(self, img, bounds):
        left, top, right, bottom = bounds
        band = img.crop(bounds)
        self.assertEqual({color for _, color in band.getcolors(3)}, {art.rgb("red"), art.rgb("line")})
        for y in (top - 1, bottom):
            self.assertIsNone(color_mask(img.crop((left, y, right, y + 1)), art.rgb("red")).getbbox())
        for x in (left - 1, right):
            sample = img.crop((x, top, x + 1, bottom))
            for ink in ("red", "line"):
                self.assertIsNone(color_mask(sample, art.rgb(ink)).getbbox())

    def check_panel(self, img, *, frame, bracket, horizon, safe, tag, tag_caps, title_box, title_caps, rule_y,
                    tagline_caps, band):
        self.check_brackets(img, *bracket)
        w, h = img.size
        for image in (img, img.transpose(Image.Transpose.ROTATE_180)):
            for points in ([(w // 2, frame + offset) for offset in (-1, 0, 1, 2)],
                           [(frame + offset, h // 2) for offset in (-1, 0, 1, 2)]):
                self.assertEqual([image.getpixel(p) == art.rgb("line") for p in points],
                                 [False, True, True, False])
        self.assertEqual(img.getpixel((1, horizon)), art.rgb("red"))
        for y in (horizon - 1, horizon + 1):
            self.assertNotEqual(img.getpixel((1, y)), art.rgb("red"))

        x, y, right, bottom = tag
        around_tag = img.crop((x - 1, y - 1, right + 1, bottom + 1))
        self.assertEqual(color_mask(around_tag, art.rgb("red-hi")).getbbox(), (1, 1, right - x + 1, bottom - y + 1))
        label = color_mask(img.crop(tag), art.rgb("bg")).getbbox()
        self.assertEqual((y + label[1], y + label[3]), tag_caps)
        self.assertLessEqual(abs(label[0] - (right - x - label[2])), 2)

        x, first_top, right, second_base = title_box
        first_base, second_top = title_caps
        text_rgb = art.rgb("text")
        first = color_mask(img.crop((0, first_top - 1, w, first_base + 1)), text_rgb, tolerance=65).getbbox()
        self.assertEqual((first[0], first[1], first[3]), (x, 1, first_base - first_top + 1))
        self.assertLessEqual(first[2], right)
        second_row = img.crop((0, second_top - 1, w, second_base + 1))
        second = color_mask(second_row.crop((0, 0, right + 1, second_row.height)),
                            art.rgb("red-hi"), tolerance=65).getbbox()
        self.assertEqual((second[0], second[1], second[3]), (x, 1, second_base - second_top + 1))
        self.assertLessEqual(second[2], right)
        self.assertIsNone(color_mask(second_row.crop((right, 0, w, second_row.height)), art.rgb("red-hi")).getbbox())
        self.assertEqual(color_mask(img.crop((x - 1, rule_y - 1, right + 1, rule_y + 5)),
                                    art.rgb("red")).getbbox(), (1, 1, right - x + 1, 5))

        top, baseline = tagline_caps
        tagline = color_mask(img.crop((0, top - 1, w, baseline + 1)), text_rgb, tolerance=65).getbbox()
        self.assertEqual((tagline[0], tagline[1], tagline[3]), (x, 1, baseline - top + 1))
        self.assertLessEqual(tagline[2], right)
        white = color_mask(img.crop(safe), text_rgb)
        self.assertEqual(white.histogram()[255], color_mask(img, text_rgb).histogram()[255])
        self.assertGreaterEqual(y, safe[1])
        self.assertLessEqual(tag[2], safe[2])
        self.assertLessEqual(tag[3], safe[3])
        self.check_band(img, band)

    def test_cover_grid(self):
        self.check_panel(self.images["cover-600x900.png"], frame=24, bracket=(14, 72), horizon=540,
                         safe=(40, 40, 560, 860), tag=(40, 555, 322, 583), tag_caps=(562, 576),
                         title_box=(40, 610, 560, 752), title_caps=(674, 688), rule_y=762,
                         tagline_caps=(782, 800), band=(40, 828, 560, 844))

    def test_backdrop_grid(self):
        img = self.images["backdrop-1920x620.png"]
        self.check_panel(img, frame=16, bracket=(8, 96), horizon=460, safe=(96, 64, 1824, 556),
                         tag=(96, 88, 417, 120), tag_caps=(96, 112),
                         title_box=(96, 150, 860, 354), title_caps=(242, 262), rule_y=380,
                         tagline_caps=(402, 428), band=(96, 580, 1824, 594))
        unshaded = hub_art.scene((1920, 620), 460, seed=7, max_height=318)
        for x in (96, 859, 950):
            self.assertLess(img.getpixel((x, 52))[0], unshaded.getpixel((x, 52))[0])
        self.assertEqual(img.crop((989, 40, 1800, 80)).tobytes(), unshaded.crop((989, 40, 1800, 80)).tobytes())

    def test_icon_grid(self):
        img = self.images["icon-512x512.png"]
        self.check_brackets(img, 10, 120)
        self.assertEqual(img.getpixel((256, 420)), art.rgb("red"))
        self.assertNotEqual(img.getpixel((256, 419)), art.rgb("red"))
        self.assertNotEqual(img.getpixel((256, 421)), art.rgb("red"))
        self.check_band(img, (32, 448, 480, 476))
        safe = img.crop((32, 32, 480, 480))
        white = color_mask(safe, art.rgb("text"))
        self.assertEqual(white.histogram()[255], color_mask(img, art.rgb("text")).histogram()[255])
        self.assertGreater(white.histogram()[255], 1000)

    def test_logo_grid(self):
        img = self.images["logo.png"]
        alpha = img.getchannel("A")
        self.assertEqual(alpha.getextrema(), (0, 255))
        x, y, right, bottom = alpha.getbbox()
        self.assertTrue(40 <= x < right <= 1560 and 40 <= y < bottom <= 200)
        self.assertGreater(right - x, 1490)
        for ink in ("text", "red-hi"):
            box = color_mask(img, (*art.rgb(ink), 255)).getbbox()
            self.assertTrue(117 <= box[3] - box[1] <= 118)
        self.assertIsNotNone(color_mask(img, (*art.rgb("bg"), 204)).getbbox())

    def test_contact_sheet(self):
        sheet = self.images["preview-contact-sheet.png"]
        for name, (x, y) in (("backdrop-1920x620.png", (20, 20)), ("cover-600x900.png", (20, 660)),
                             ("icon-512x512.png", (640, 660))):
            source = self.images[name]
            self.assertTrue(sheet.crop((x, y, x + source.width, y + source.height)).tobytes() == source.tobytes())
        logo = self.images["logo.png"].resize((740, 111), Image.Resampling.LANCZOS)
        preview = Image.new("RGB", logo.size, art.rgb("text"))
        preview.paste(logo, (0, 0), logo)
        self.assertTrue(sheet.crop((1180, 680, 1920, 791)).tobytes() == preview.tobytes())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fonts", type=Path, default=art.FONTS)
    HubArtTest.fonts = parser.parse_args().fonts
    if art.missing_fonts(HubArtTest.fonts):
        print(f"test_hub_art: SKIP (fonts missing in {HubArtTest.fonts}; python3 tools/release/installer_art.py --fetch-fonts)")
        sys.exit(0)
    unittest.main(argv=[sys.argv[0]], verbosity=2)
