"""Turn the menu platform model into the two files the mod loads at run time
(sinvr_menu/platform.mesh and platform.tex beside sinvr.dll).

    python tools/make_menu_platform.py [out_dir]

The source is the user's own model, assets/menu_source/platform.zip: a zip with
one .fbx (binary, one mesh, Y up, about one unit across) and one .png.

platform.mesh: b"SVM1", uint32 vertex count, then per vertex 8 floats:
    position (Z up), normal (Z up), u, v. Triangle list, not indexed.
platform.tex:  b"SVT1", uint32 width, height, mip levels, then DXT5 blocks,
    largest level first. Alpha is how much the texel GLOWS, not transparency.
"""
import io
import os
import struct
import sys
import zipfile
import zlib

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "..", "assets", "menu_source", "platform.zip")
TEX_SIZE = 1024


def read_fbx(d):
    """The top-level nodes of a binary FBX: (name, props, children)."""
    if d[:18] != b"Kaydara FBX Binary":
        raise ValueError("not a binary FBX")
    wide = struct.unpack_from("<I", d, 23)[0] >= 7500
    scalar = {"Y": "<h", "C": "<b", "I": "<i", "F": "<f", "D": "<d", "L": "<q"}

    def node(o):
        head = "<QQQ" if wide else "<III"
        end, count, _ = struct.unpack_from(head, d, o)
        o += struct.calcsize(head)
        n = d[o]
        name = d[o + 1:o + 1 + n].decode("ascii", "replace")
        o += 1 + n
        if end == 0:
            return None, o
        props = []
        for _ in range(count):
            t = chr(d[o])
            o += 1
            if t in scalar:
                props.append(struct.unpack_from(scalar[t], d, o)[0])
                o += struct.calcsize(scalar[t])
            elif t in "SR":
                k = struct.unpack_from("<I", d, o)[0]
                props.append(d[o + 4:o + 4 + k])
                o += 4 + k
            else:
                c, packed, size = struct.unpack_from("<III", d, o)
                raw = d[o + 12:o + 12 + size]
                o += 12 + size
                props.append(np.frombuffer(zlib.decompress(raw) if packed else raw,
                                           {"f": "<f4", "d": "<f8", "l": "<i8", "i": "<i4", "b": "i1"}[t], c))
        kids = []
        while o < end:
            k, o = node(o)
            if k is None:
                break
            kids.append(k)
        return (name, props, kids), end

    o, top = 27, []
    while True:
        k, o = node(o)
        if k is None:
            return top
        top.append(k)


def child(n, *path):
    for p in path:
        n = next(k for k in n[2] if k[0] == p)
    return n


def z_up(v):
    return np.stack([v[:, 0], -v[:, 2], v[:, 1]], axis=1)


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "..", "build", "sinvr_menu")
    os.makedirs(out, exist_ok=True)
    z = zipfile.ZipFile(SRC)
    fbx = z.read(next(n for n in z.namelist() if n.lower().endswith(".fbx")))
    png = z.read(next(n for n in z.namelist() if n.lower().endswith(".png")))

    objects = next(t for t in read_fbx(fbx) if t[0] == "Objects")
    geo = child(objects, "Geometry")
    pos = z_up(child(geo, "Vertices")[1][0].reshape(-1, 3))
    index = child(geo, "PolygonVertexIndex")[1][0]
    nrm = z_up(child(geo, "LayerElementNormal", "Normals")[1][0].reshape(-1, 3))
    nidx = child(geo, "LayerElementNormal", "NormalsIndex")[1][0]
    uv = child(geo, "LayerElementUV", "UV")[1][0].reshape(-1, 2)
    uidx = child(geo, "LayerElementUV", "UVIndex")[1][0]

    corners, poly = [], []
    for i, v in enumerate(index):
        poly.append(i)
        if v < 0:   # the last corner of a polygon is stored as -(index) - 1
            for k in range(1, len(poly) - 1):
                corners += [poly[0], poly[k], poly[k + 1]]
            poly = []
    corners = np.array(corners)
    vi = np.where(index < 0, -index - 1, index)
    t = uv[uidx[corners]]
    verts = np.concatenate([pos[vi[corners]], nrm[nidx[corners]],
                            np.stack([t[:, 0], 1.0 - t[:, 1]], axis=1)], axis=1).astype("<f4")
    with open(os.path.join(out, "platform.mesh"), "wb") as f:
        f.write(b"SVM1" + struct.pack("<I", len(verts)) + verts.tobytes())
    print("platform.mesh: %d triangles, z %.3f .. %.3f" % (len(verts) // 3, verts[:, 2].min(), verts[:, 2].max()))

    img = Image.open(io.BytesIO(png)).convert("RGB").resize((TEX_SIZE, TEX_SIZE), Image.LANCZOS)
    a = np.asarray(img).astype(np.float32) / 255.0
    r, b = a[..., 0], a[..., 2]
    glow = np.clip((b - 0.45) / 0.35, 0, 1) * np.clip((b - r * 1.25) / 0.15, 0, 1)
    mask = Image.fromarray((glow * 255).astype(np.uint8))
    data, levels, size = b"", 0, TEX_SIZE
    while size >= 4:
        buf = io.BytesIO()
        # Apart: resizing them together weights the colour by the alpha, and
        # everything that does not glow turns black.
        level = img.resize((size, size), Image.BOX)
        level.putalpha(mask.resize((size, size), Image.BOX))
        level.save(buf, "DDS", pixel_format="DXT5")
        data += buf.getvalue()[128:]
        levels += 1
        size //= 2
    with open(os.path.join(out, "platform.tex"), "wb") as f:
        f.write(b"SVT1" + struct.pack("<III", TEX_SIZE, TEX_SIZE, levels) + data)
    print("platform.tex: %d x %d, %d levels, %d KB" % (TEX_SIZE, TEX_SIZE, levels, len(data) // 1024))


if __name__ == "__main__":
    main()
