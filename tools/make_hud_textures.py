"""Cut the VR HUD art out of assets/hud_source into the raw textures the mod
loads at run time (sinvr_hud/*.rgba beside sinvr.dll).

    python tools/make_hud_textures.py [out_dir]

Format of each .rgba: b"SVH1", uint32 width, uint32 height, then width*height
pixels as B,G,R,A bytes (D3DFMT_A8R8G8B8), straight alpha.

The source art is the user's own (hud_sheet.webp: the modular components
sheet; ammo_box.webp: the plain ammo box). Crop boxes below are in the sheet's
pixels; every piece is then trimmed to its alpha.
"""
import os
import struct
import sys

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "..", "assets", "hud_source")

SHEET_CROPS = {
    # name: (box in hud_sheet.webp, output width)
    "wrist_chassis": ((1255, 165, 1745, 535), 512),
    "health_liquid": ((1300, 595, 1480, 775), 256),
    "ammo_box_sockets": ((305, 170, 695, 530), 512),
    "grenade_on": ((100, 612, 190, 690), 64),
    "grenade_off": ((253, 612, 343, 690), 64),
    "bullet": ((610, 610, 675, 694), 48),
}


def trim(img):
    box = img.getchannel("A").point(lambda a: 255 if a > 120 else 0).getbbox()
    return img.crop(box) if box else img


def fit(img, width):
    h = max(1, round(img.size[1] * width / img.size[0]))
    return img.resize((width, h), Image.LANCZOS)


def write(img, path):
    img = img.convert("RGBA")
    w, h = img.size
    raw = img.tobytes("raw", "BGRA")
    with open(path, "wb") as f:
        f.write(b"SVH1")
        f.write(struct.pack("<II", w, h))
        f.write(raw)
    print("%-22s %4d x %-4d %s" % (os.path.basename(path), w, h, path))


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "..", "build", "sinvr_hud")
    os.makedirs(out, exist_ok=True)
    sheet = Image.open(os.path.join(SRC, "hud_sheet.webp")).convert("RGBA")
    for name, (box, width) in SHEET_CROPS.items():
        write(fit(trim(sheet.crop(box)), width), os.path.join(out, name + ".rgba"))
    plain = trim(Image.open(os.path.join(SRC, "ammo_box.webp")).convert("RGBA"))
    write(fit(plain, 512), os.path.join(out, "ammo_box.rgba"))


if __name__ == "__main__":
    main()
