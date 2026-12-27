#!/usr/bin/env python3
"""Regenerate every ZeroApollo icon from packaging/icons/rocket.svgpath.

Needs rsvg-convert and Pillow. Run from anywhere: python3 packaging/icons/make_icons.py
"""
import io
import pathlib
import subprocess

from PIL import Image

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent.parent
WEB = ROOT / "src_assets/common/assets/web/public/images"
PATH = (HERE / "rocket.svgpath").read_text().strip()

# Bounding box of the rocket inside the 612x612 source image.
X, Y, SIZE = 167, 166, 279
STATES = {"": None, "-playing": "#35c46a", "-pausing": "#e0a83a", "-locked": "#e5534b"}


def svg(dot=None, fill=0.74):
    scale = 512 * fill / SIZE
    pad = (512 - SIZE * scale) / 2
    badge = ""
    if dot:
        badge = f'<circle cx="396" cy="396" r="116" fill="#000"/><circle cx="396" cy="396" r="88" fill="{dot}"/>'
    return (
        '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512">'
        '<rect width="512" height="512" rx="112" fill="#000"/>'
        f'<g transform="translate({pad:.2f} {pad:.2f}) scale({scale:.5f}) translate({-X} {-Y})">'
        '<g transform="translate(0 612) scale(.025 -.025)">'
        f'<path fill="#fff" d="{PATH}"/></g></g>{badge}</svg>\n'
    )


def render(source, px):
    png = subprocess.run(
        ["rsvg-convert", "-w", str(px), "-h", str(px)], input=source.encode(), capture_output=True, check=True
    ).stdout
    return Image.open(io.BytesIO(png)).convert("RGBA")


def ico(path, dot):
    sizes = [16, 20, 24, 32, 40, 48, 64, 128, 256]
    # Small sizes get a larger rocket so it stays readable in the tray.
    images = [render(svg(dot, 0.86 if s <= 32 else 0.74), s) for s in sizes]
    images[-1].save(path, format="ICO", sizes=[(s, s) for s in sizes], append_images=images[:-1])


for state, dot in STATES.items():
    base = f"apollo{state}"
    (WEB / (f"{base}.svg" if state else "logo-apollo.svg")).write_text(svg(dot))
    small = f"{base}" if state else "logo-apollo"
    render(svg(dot, 0.86), 16).save(WEB / f"{small}-16.png")
    render(svg(dot), 90).save(WEB / f"{small}-45.png")
    if state:
        render(svg(dot), 512).save(WEB / f"{base}.png")
    ico(WEB / f"{base}.ico", dot)

(ROOT / "apollo.svg").write_text(svg())
render(svg(), 512).save(ROOT / "apollo.png")
render(svg(), 1024).save(ROOT / "apollo.icns")
ico(ROOT / "apollo.ico", None)
