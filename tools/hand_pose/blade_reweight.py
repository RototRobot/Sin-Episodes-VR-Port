"""Blade with bending fingers: a reweighted copy of blade.mdl for SiN VR.

    python blade_reweight.py ["<game folder>"] [--character jessica] [--report]

Blade's glove was made for third person: every finger vertex follows exactly
ONE bone (measured 2026-12-20 -- no finger joint blends at all), so a bent
finger pulls the polygons across the joint apart instead of curving them.
This writes SE1\\models\\sinvr\\blade_vr.* from the game's own blade.* with
each finger joint blended between the two bones either side of it, like a
modern rig (blend widths measured on a Genesis 8 hand; nothing of that model
is used or shipped -- only the widths, as fractions of the hand's length):

    knuckle (palm -> finger)   from 0.06 before the joint to 0.22 after it
    middle joint               0.06 before .. 0.08 after
    last joint                 0.08 before .. 0.08 after
    the thumb's base joint is already blended in Blade, and is left alone

Only the weights change: the .vvd's per-vertex bones and weights, and the
matching per-vertex bone slots in the .dx90.vtx (the copy is DirectX 9 only,
which the VR mod always is). Positions, triangles, the
skeleton and the checksum stay the same. The originals are never touched;
the mod draws blade_vr.mdl when it exists (body_reweighted = 1).
"""
import argparse
import math
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from source_model import _find_ci  # noqa: E402

DEFAULT_GAME = r"C:\Program Files (x86)\Steam\steamapps\common\SiN Episodes Emergence"
VVD_VERTEX = 48
CHARACTERS = {"blade": ("Blade", "blade"), "jessica": ("Jessica", "Jessica"),
              "elexis": ("Elexis", "elexis"), "viktor": ("CrimeLord", "crimelord")}
SOFT_GAIN = 5.5   # Jessica's chest bones carry 14% at most: too weak to show
ZONES = {0: (-0.06, 0.22), 1: (-0.06, 0.08), 2: (-0.08, 0.08)}


def sub(a, b): return [a[i] - b[i] for i in range(3)]
def dot(a, b): return sum(a[i] * b[i] for i in range(3))
def norm(a): return math.sqrt(dot(a, a))
def unit(a):
    n = norm(a)
    return [x / n for x in a]
def smooth(x):
    x = max(0.0, min(1.0, x))
    return x * x * (3 - 2 * x)


def read_bones(mdl):
    nb, bi = struct.unpack_from("<ii", mdl, 0x9C)
    names, parents, pos = [], [], []
    for i in range(nb):
        o = bi + i * 216
        no = o + struct.unpack_from("<i", mdl, o)[0]
        names.append(mdl[no:mdl.index(b"\0", no)].decode("latin-1"))
        parents.append(struct.unpack_from("<i", mdl, o + 4)[0])
        p2b = [struct.unpack_from("<4f", mdl, o + 96 + 16 * r) for r in range(3)]
        # boneToModel translation = -R^T t
        pos.append([-sum(p2b[r][c] * p2b[r][3] for r in range(3)) for c in range(3)])
    return names, parents, pos


def vtx_vertices(mdl, x):
    """Every VTX vertex: (file offset, vvd vertex index, {bone: hw slot} of its strip)."""
    out = []
    nbp_vtx, bp_off = struct.unpack_from("<ii", x, 28)
    nbp, bpi = struct.unpack_from("<ii", mdl, 0xE8)
    for p in range(min(nbp, nbp_vtx)):
        mbp = bpi + p * 16
        nmodels, _, modelindex = struct.unpack_from("<iii", mdl, mbp + 4)
        xnm, xmo = struct.unpack_from("<ii", x, bp_off + p * 8)
        for mi in range(min(nmodels, xnm)):
            m = mbp + modelindex + mi * 148
            nmesh, meshindex, _, vertexindex = struct.unpack_from("<iiii", mdl, m + 72)
            xm = bp_off + p * 8 + xmo + mi * 8
            nlod, lodoff = struct.unpack_from("<ii", x, xm)
            for lod in range(nlod):
                xl = xm + lodoff + lod * 12
                xnmesh, xmeshoff = struct.unpack_from("<ii", x, xl)
                for k in range(min(nmesh, xnmesh)):
                    vertoffset = struct.unpack_from("<i", mdl, m + meshindex + k * 116 + 12)[0]
                    xmesh = xl + xmeshoff + k * 9
                    nsg, sgoff = struct.unpack_from("<ii", x, xmesh)
                    for g in range(nsg):
                        sg = xmesh + sgoff + g * 25
                        nv, voff, _, _, nstrip, soff = struct.unpack_from("<6i", x, sg)
                        # The strips' bone palette; a vertex can only use bones in it.
                        # A strip changes slots of one table; the rest carry over.
                        table, strips = {}, []
                        for s in range(nstrip):
                            st = sg + soff + s * 27
                            nbsc, bsco = struct.unpack_from("<ii", x, st + 19)
                            for q in range(nbsc):
                                h, b = struct.unpack_from("<ii", x, st + bsco + q * 8)
                                table[h] = b
                            hw = {}
                            for h in sorted(table):
                                hw.setdefault(table[h], h)
                            snv, svo = struct.unpack_from("<ii", x, st + 8)
                            strips.append((svo, svo + snv, hw))
                        for vi in range(nv):
                            vo = sg + voff + vi * 9
                            orig = struct.unpack_from("<H", x, vo + 4)[0]
                            hw = {}
                            for a, b, pal in strips:
                                if a <= vi < b:
                                    hw = pal
                            out.append((vo, vertexindex // VVD_VERTEX + vertoffset + orig, hw))
    return out


def plan(names, parents, pos, verts):
    """New weights: {vvd index: [(bone, weight), ...]} for finger vertices."""
    def idx(n):
        return names.index(n) if n in names else -1
    changes = {}
    for side in "RL":
        pre = "ValveBiped.Bip01_%s_" % side
        hand = idx(pre + "Hand")
        if hand < 0:
            continue
        hand_len = norm(sub(pos[idx(pre + "Finger2")], pos[hand]))
        joints = []   # (finger, k, parent bone, child bone, joint pos, axis)
        for f in range(5):
            chain = [idx(pre + "Finger%d%s" % (f, s)) for s in ("", "1", "2")]
            if min(chain) < 0:
                continue
            for k in range(3):
                if f == 0 and k == 0:
                    continue          # Blade's thumb base already blends
                c = chain[k]
                par = parents[c]
                a = chain[k + 1] if k < 2 else c
                b = c if k < 2 else chain[k - 1]
                axis = unit(sub(pos[a], pos[b]))
                joints.append((f, k, par, c, pos[c], axis))
        for vi, (w, b, n, p) in enumerate(verts):
            if n != 1 or w[0] < 0.999:
                continue
            bone = b[0]
            best = None
            for f, k, par, c, j, axis in joints:
                if bone not in (par, c):
                    continue
                t = dot(sub(p, j), axis) / hand_len
                t0, t1 = ZONES[k]
                if not (t0 < t < t1):
                    continue
                lat = norm(sub(sub(p, j), [axis[q] * t * hand_len for q in range(3)])) / hand_len
                if par == hand and lat > 0.3:
                    continue
                # the palm belongs to the finger whose line it is nearest
                score = lat if par == hand else abs(t)
                if best is None or score < best[0]:
                    best = (score, par, c, t, t0, t1)
            if best is None:
                continue
            _, par, c, t, t0, t1 = best
            s = smooth((t - t0) / (t1 - t0))
            if s < 0.02 or s > 0.98:
                continue
            changes[vi] = [(c, s), (par, 1.0 - s)]
    return changes


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("game", nargs="?", default=DEFAULT_GAME)
    ap.add_argument("--report", action="store_true", help="only say what would change")
    ap.add_argument("--character", choices=sorted(CHARACTERS), default="blade")
    a = ap.parse_args()
    folder, stem = CHARACTERS[a.character]
    src_dir = _find_ci(os.path.join(a.game, "SE1", "models", "characters", folder))
    if not src_dir:
        print(folder + "'s model folder not found under " + a.game)
        return 1
    src = os.path.join(src_dir, stem)
    mdl = bytearray(open(_find_ci(src + ".mdl"), "rb").read())
    vvd = bytearray(open(_find_ci(src + ".vvd"), "rb").read())
    names, parents, pos = read_bones(mdl)
    vstart = struct.unpack_from("<i", vvd, 56)[0]
    if struct.unpack_from("<i", vvd, 48)[0]:
        print(stem + ".vvd has vertex fixups; not handled")
        return 1
    nverts = struct.unpack_from("<i", vvd, 16)[0]
    verts = []
    for i in range(nverts):
        o = vstart + i * VVD_VERTEX
        verts.append((struct.unpack_from("<3f", vvd, o), struct.unpack_from("<3b", vvd, o + 12),
                      vvd[o + 15], struct.unpack_from("<3f", vvd, o + 16)))
    changes = plan(names, parents, pos, verts)

    # Each .vtx must give both bones a slot, or the vertex keeps its weights.
    vtx_files = {}
    # DirectX 9 only -- the VR mod always runs DX9. The dx80 and sw files split
    # Blade into smaller bone palettes; the copy simply has none, rather than
    # files whose weights would disagree with its .vvd.
    for ext in ("dx90",):
        path = _find_ci(src + "." + ext + ".vtx")
        if path:
            vtx_files[ext] = bytearray(open(path, "rb").read())
    users = {}
    for ext, x in vtx_files.items():
        for vo, vi, hw in vtx_vertices(mdl, x):
            users.setdefault(vi, []).append((ext, vo, hw))
    dropped = 0
    for vi in list(changes):
        if vi not in users or any(any(b not in hw for b, _ in changes[vi]) for _, _, hw in users[vi]):
            del changes[vi]
            dropped += 1
    print("finger vertices reweighted: %d (%d skipped: a bone outside their strip's palette)"
          % (len(changes), dropped))
    per = {}
    for vi, bw in changes.items():
        per[names[bw[0][0]]] = per.get(names[bw[0][0]], 0) + 1
    for k in sorted(per):
        print("   %-34s %d" % (k, per[k]))
    if a.report:
        return 0

    for vi, bw in changes.items():
        o = vstart + vi * VVD_VERTEX
        struct.pack_into("<3f", vvd, o, bw[0][1], bw[1][1], 0.0)
        struct.pack_into("<3b", vvd, o + 12, bw[0][0], bw[1][0], 0)
        vvd[o + 15] = 2
        for ext, vo, hw in users[vi]:
            x = vtx_files[ext]
            x[vo:vo + 4] = bytes([0, 1, 2, 2])
            struct.pack_into("<3b", x, vo + 6, hw[bw[0][0]], hw[bw[1][0]], 0)
    # Jessica's chest: the same bones, a stronger share (the mod's soft body).
    soft = 0
    for vi in range(nverts):
        o = vstart + vi * VVD_VERTEX
        n = min(vvd[o + 15], 3)
        if n < 2:
            continue
        w = struct.unpack_from("<3f", vvd, o)
        b = struct.unpack_from("<3b", vvd, o + 12)
        k = next((q for q in range(n) if "Pectoral" in names[b[q]]), -1)
        if k < 0 or not 0.0 < w[k] < 0.5:
            continue
        nw = min(w[k] * SOFT_GAIN, 0.85)
        for q in range(n):
            struct.pack_into("<f", vvd, o + 4 * q, nw if q == k else w[q] * (1.0 - nw) / (1.0 - w[k]))
        soft += 1
    print("soft chest vertices strengthened: %d" % soft)
    # The copy's own name, so the engine caches it apart from the original.
    name = ("sinvr/%s_vr.mdl" % a.character).encode()
    mdl[0x0C:0x0C + 64] = name + b"\0" * (64 - len(name))

    out_dir = os.path.join(a.game, "SE1", "models", "sinvr")
    os.makedirs(out_dir, exist_ok=True)
    out = os.path.join(out_dir, a.character + "_vr")
    files = {".mdl": mdl, ".vvd": vvd}
    files.update({"." + ext + ".vtx": x for ext, x in vtx_files.items()})
    for suffix, data in files.items():
        tmp = out + suffix + ".tmp"
        with open(tmp, "wb") as f:
            f.write(data)
        os.replace(tmp, out + suffix)
    print("wrote " + out + ".mdl (+ .vvd, " + ", ".join(e + ".vtx" for e in vtx_files) + ")")
    return 0


if __name__ == "__main__":
    sys.exit(main())
