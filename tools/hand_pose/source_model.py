"""Reads SiN Episodes' Source models (studio v44 .mdl + .vvd + .dx90.vtx) and
their VTF textures, for the hand pose tool.

Only what the tool draws: bones (name, parent, bind pose), skinned triangles
per material (LOD 0, first model of each body part), and textures as PNG.
Layouts are the 2004 Source SDK's (src_mod/public/studio.h, optimize.h).

    studiohdr_t          numbones 0x9C, boneindex 0xA0, numtextures 0xCC,
                         textureindex 0xD0, numcdtextures 0xD4, cdtextureindex
                         0xD8, numskinref 0xDC, numskinfamilies 0xE0,
                         skinindex 0xE4, numbodyparts 0xE8, bodypartindex 0xEC
    mstudiobone_t        216 bytes: name +0, parent +4, poseToBone 3x4 +96
    mstudiobodyparts_t   16: nameindex, nummodels, base, modelindex
    mstudiomodel_t       148: name[64], type, radius, nummeshes +72,
                         meshindex +76, numvertices +80, vertexindex +84
    mstudiomesh_t        116: material +0, numvertices +8, vertexoffset +12
    mstudiotexture_t     64: nameindex +0
    vvd vertex           48: weights[3], bones[3], numbones, pos, normal, uv
    vtx (pack 1)         header 36, bodypart 8, model 8, lod 12, mesh 9,
                         stripgroup 25, strip 27, vertex 9
"""
import io
import os
import struct

BONE_SIZE = 216
VVD_VERTEX = 48


class ModelError(Exception):
    pass


def _cstr(data, at):
    end = data.find(b"\0", at)
    return data[at:end if end >= 0 else len(data)].decode("latin-1")


def invert_rigid(m):
    """3x4 row-major [[r00 r01 r02 t0] ...] -> inverse."""
    r = [[m[c][rr] for c in range(3)] for rr in range(3)]
    t = [-(r[k][0] * m[0][3] + r[k][1] * m[1][3] + r[k][2] * m[2][3]) for k in range(3)]
    return [r[k] + [t[k]] for k in range(3)]


class Model:
    def __init__(self, mdl_path):
        self.path = mdl_path
        base = mdl_path[:-4]
        with open(mdl_path, "rb") as f:
            d = f.read()
        if d[:4] != b"IDST" or struct.unpack_from("<i", d, 4)[0] != 44:
            raise ModelError("not a studio v44 model: " + mdl_path)
        self.name = _cstr(d, 12)
        self._read_bones(d)
        self._read_textures(d)
        vvd = self._read_vvd(base + ".vvd")
        vtx_path = base + ".dx90.vtx"
        if not os.path.exists(vtx_path):
            # Some files on disk differ in case ("Blade.dx90.vtx" for blade.mdl).
            folder, stem = os.path.split(base)
            for n in os.listdir(folder):
                if n.lower() == (stem + ".dx90.vtx").lower():
                    vtx_path = os.path.join(folder, n)
        with open(vtx_path, "rb") as f:
            vtx = f.read()
        self._read_meshes(d, vvd, vtx)

    # ---- bones -------------------------------------------------------------
    def _read_bones(self, d):
        nb, bi = struct.unpack_from("<ii", d, 0x9C)
        self.bones = []
        for i in range(nb):
            o = bi + i * BONE_SIZE
            name = _cstr(d, o + struct.unpack_from("<i", d, o)[0])
            parent = struct.unpack_from("<i", d, o + 4)[0]
            p2b = [list(struct.unpack_from("<4f", d, o + 96 + 16 * r)) for r in range(3)]
            self.bones.append({"name": name, "parent": parent,
                               "poseToBone": p2b, "boneToModel": invert_rigid(p2b)})

    # ---- textures ------------------------------------------------------------
    def _read_textures(self, d):
        nt, ti, ncd, cdi = struct.unpack_from("<iiii", d, 0xCC)
        self.textures = [_cstr(d, ti + i * 64 + struct.unpack_from("<i", d, ti + i * 64)[0])
                         for i in range(nt)]
        self.cdtextures = [_cstr(d, struct.unpack_from("<i", d, cdi + 4 * i)[0])
                           for i in range(ncd)]
        nref, nfam, si = struct.unpack_from("<iii", d, 0xDC)
        self.skin0 = list(struct.unpack_from("<%dh" % nref, d, si)) if nref else []

    # ---- vertices --------------------------------------------------------------
    def _read_vvd(self, path):
        with open(path, "rb") as f:
            v = f.read()
        if v[:4] != b"IDSV":
            raise ModelError("bad vvd: " + path)
        num_lods = struct.unpack_from("<i", v, 12)[0]
        lod_verts = struct.unpack_from("<8i", v, 16)
        num_fixups, fixup_start, vert_start = struct.unpack_from("<iii", v, 48)
        raw = []
        if num_fixups:
            for i in range(num_fixups):
                lod, src, count = struct.unpack_from("<iii", v, fixup_start + 12 * i)
                if lod >= 0:   # LOD 0 takes every fixup
                    for k in range(count):
                        raw.append(vert_start + (src + k) * VVD_VERTEX)
        else:
            raw = [vert_start + k * VVD_VERTEX for k in range(lod_verts[0])]
        out = []
        for o in raw:
            w = struct.unpack_from("<3f", v, o)
            b = struct.unpack_from("<3b", v, o + 12)
            n = v[o + 15]
            pos = struct.unpack_from("<3f", v, o + 16)
            nrm = struct.unpack_from("<3f", v, o + 28)
            uv = struct.unpack_from("<2f", v, o + 40)
            out.append((w, b, n, pos, nrm, uv))
        return out

    # ---- triangles ------------------------------------------------------------
    def _read_meshes(self, d, vvd, x):
        if struct.unpack_from("<i", x, 0)[0] != 7:
            raise ModelError("unexpected vtx version")
        nbp_vtx, bp_off = struct.unpack_from("<ii", x, 28)
        nbp, bpi = struct.unpack_from("<ii", d, 0xE8)
        # Each material: positions, normals, uvs, bone index x3, weight x3, tris.
        mats = {}
        for p in range(min(nbp, nbp_vtx)):
            mbp = bpi + p * 16
            nmodels, _, modelindex = struct.unpack_from("<iii", d, mbp + 4)
            xbp = bp_off + p * 8
            xnm, xmo = struct.unpack_from("<ii", x, xbp)
            if nmodels == 0 or xnm == 0:
                continue
            m = mbp + modelindex          # first model only (the default bodygroup)
            nmesh, meshindex, _, vertexindex = struct.unpack_from("<iiii", d, m + 72)
            model_vert0 = vertexindex // VVD_VERTEX
            xm = xbp + xmo
            nlod, lodoff = struct.unpack_from("<ii", x, xm)
            xl = xm + lodoff               # LOD 0
            xnmesh, xmeshoff = struct.unpack_from("<ii", x, xl)
            for k in range(min(nmesh, xnmesh)):
                mesh = m + meshindex + k * 116
                material, _, _, vertoffset = struct.unpack_from("<iiii", d, mesh)
                xmesh = xl + xmeshoff + k * 9
                nsg, sgoff = struct.unpack_from("<ii", x, xmesh)
                tex = self.skin0[material] if material < len(self.skin0) else material
                mat = mats.setdefault(tex, {"verts": [], "tris": []})
                for g in range(nsg):
                    sg = xmesh + sgoff + g * 25
                    nv, voff, ni, ioff, nstrip, soff = struct.unpack_from("<6i", x, sg)
                    base = len(mat["verts"])
                    for vi in range(nv):
                        vo = sg + voff + vi * 9
                        orig = struct.unpack_from("<h", x, vo + 4)[0]
                        mat["verts"].append(vvd[model_vert0 + vertoffset + orig])
                    idx = struct.unpack_from("<%dH" % ni, x, sg + ioff)
                    for s in range(nstrip):
                        st = sg + soff + s * 27
                        sni, sio, snv, svo = struct.unpack_from("<4i", x, st)
                        flags = x[st + 18]
                        seg = idx[sio:sio + sni]
                        if flags & 2:      # triangle strip
                            for t in range(len(seg) - 2):
                                a, b, c = seg[t], seg[t + 1], seg[t + 2]
                                if t & 1:
                                    a, b = b, a
                                mat["tris"].append((base + a, base + b, base + c))
                        else:              # triangle list
                            for t in range(0, len(seg) - 2, 3):
                                mat["tris"].append((base + seg[t], base + seg[t + 1],
                                                    base + seg[t + 2]))
        self.materials = mats

    # ---- helpers ----------------------------------------------------------------
    def bone_index(self, name):
        for i, b in enumerate(self.bones):
            if b["name"] == name:
                return i
        return -1

    def texture_path(self, material_index, materials_dir):
        """The VMT for a material, searched through the cd texture folders."""
        name = self.textures[material_index]
        for cd in self.cdtextures or [""]:
            p = os.path.join(materials_dir, cd.replace("\\", "/"), name + ".vmt")
            p = _find_ci(p)
            if p:
                return p
        return None


def _find_ci(path):
    """Case-insensitive file lookup (the game's folders mix case)."""
    path = os.path.normpath(path)
    if os.path.exists(path):
        return path
    drive, rest = os.path.splitdrive(path)
    parts = rest.replace("\\", "/").strip("/").split("/")
    cur = drive + os.sep
    for part in parts:
        try:
            names = os.listdir(cur)
        except OSError:
            return None
        hit = next((n for n in names if n.lower() == part.lower()), None)
        if hit is None:
            return None
        cur = os.path.join(cur, hit)
    return cur


def vmt_basetexture(vmt_path):
    import re
    with open(vmt_path, "r", encoding="latin-1") as f:
        for line in f:
            m = re.search(r'"?\$basetexture"?\s+"?([^"\r\n]+?)"?\s*$', line, re.IGNORECASE)
            if m:
                return m.group(1).strip()
    return None


VTF_FORMATS = {0: "RGBA8888", 2: "RGB888", 3: "BGR888", 12: "BGRA8888",
               13: "DXT1", 14: "DXT3", 15: "DXT5"}


def vtf_to_png(vtf_path):
    """The largest mip of the first frame as PNG bytes."""
    from PIL import Image
    with open(vtf_path, "rb") as f:
        v = f.read()
    if v[:4] != b"VTF\0":
        raise ModelError("bad vtf")
    header_size = struct.unpack_from("<I", v, 12)[0]
    w, h = struct.unpack_from("<HH", v, 16)
    frames = struct.unpack_from("<H", v, 24)[0]
    fmt = struct.unpack_from("<i", v, 52)[0]
    mips = v[56]
    low_fmt = struct.unpack_from("<i", v, 57)[0]
    lw, lh = v[61], v[62]

    def size_of(fm, ww, hh):
        ww, hh = max(ww, 1), max(hh, 1)
        if fm == 13:
            return max(1, (ww + 3) // 4) * max(1, (hh + 3) // 4) * 8
        if fm in (14, 15):
            return max(1, (ww + 3) // 4) * max(1, (hh + 3) // 4) * 16
        return ww * hh * {0: 4, 2: 3, 3: 3, 12: 4}.get(fm, 4)

    off = header_size + (size_of(low_fmt, lw, lh) if low_fmt >= 0 and lw else 0)
    for m in range(mips - 1, 0, -1):          # smallest mips first
        off += size_of(fmt, w >> m, h >> m) * max(frames, 1)
    data = v[off:off + size_of(fmt, w, h)]
    if fmt == 13:
        img = Image.frombytes("RGBA", (w, h), data, "bcn", 1)
    elif fmt == 14:
        img = Image.frombytes("RGBA", (w, h), data, "bcn", 2)
    elif fmt == 15:
        img = Image.frombytes("RGBA", (w, h), data, "bcn", 3)
    elif fmt == 12:
        img = Image.frombytes("RGBA", (w, h), data, "raw", "BGRA")
    elif fmt == 0:
        img = Image.frombytes("RGBA", (w, h), data, "raw", "RGBA")
    elif fmt == 3:
        img = Image.frombytes("RGB", (w, h), data, "raw", "BGR")
    elif fmt == 2:
        img = Image.frombytes("RGB", (w, h), data, "raw", "RGB")
    else:
        raise ModelError("unsupported vtf format %d" % fmt)
    if max(w, h) > 1024:
        img = img.resize((w // 2, h // 2))
    buf = io.BytesIO()
    img.save(buf, "PNG")
    return buf.getvalue()


if __name__ == "__main__":
    import sys
    m = Model(sys.argv[1])
    print(m.name, len(m.bones), "bones")
    for t, mat in m.materials.items():
        print("  material", t, m.textures[t], len(mat["verts"]), "verts", len(mat["tris"]), "tris")
