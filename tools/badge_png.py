"""Rasterizes the rail badge (ui/imgui/RedSquirrel/Assets/Images/RedSquirrelBadge.svg) to PNGs at 32, 64 and 128 px.

The status dot is left out (the app draws it in the cut-out, in the state's colour); the mask's cut-out stays.
Needs Playwright with chromium. Run from the repository root:  python3 -I tools/badge_png.py
"""
import pathlib
import re
import sys

from playwright.sync_api import sync_playwright

ROOT = pathlib.Path(__file__).resolve().parent.parent
IMAGES = ROOT / "ui" / "imgui" / "RedSquirrel" / "Assets" / "Images"
SOURCE = IMAGES / "RedSquirrelBadge.svg"
SIZES = (32, 64, 128)


def main():
    svg = SOURCE.read_text(encoding="utf-8")
    # The dot is the circle with id="status": drawn by the app, not baked in.
    without_dot, removed = re.subn(r'<circle\s+id="status"[^>]*/>', "", svg)
    if removed != 1:
        sys.exit("badge_png: expected one <circle id=\"status\"> in " + str(SOURCE))
    with sync_playwright() as playwright:
        browser = playwright.chromium.launch()
        for size in SIZES:
            page = browser.new_page(viewport={"width": size, "height": size}, device_scale_factor=1)
            sized = re.sub(r'width="64" height="64"', 'width="%d" height="%d"' % (size, size), without_dot, count=1)
            page.set_content("<html><body style='margin:0;background:transparent'>" + sized + "</body></html>")
            target = IMAGES / ("RedSquirrelBadge%d.png" % size)
            page.screenshot(path=str(target), omit_background=True, clip={"x": 0, "y": 0, "width": size, "height": size})
            page.close()
            print(target.relative_to(ROOT))
        browser.close()


if __name__ == "__main__":
    main()
