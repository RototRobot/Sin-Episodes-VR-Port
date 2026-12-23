"""Hand pose tool for SiN VR: pose Blade's hands on each gun in the browser.

    python hand_pose_tool.py ["<game folder>"] [--port 8766] [--no-browser]

Serves hand_pose.html on 127.0.0.1 (this PC only) and is the only part that
touches files:

  reads   SE1\\models\\...            Blade and the held models (source_model.py)
          SE1\\materials\\...         their textures, as PNG
          sinvr_gamepose\\<gun>.txt  the mod's snapshot of the game's own pose
          sinvr_grips.ini            the saved poses
  writes  sinvr_grips.ini            one [section] at a time, keeping the rest
                                     and every comment; .bak first, then
                                     .tmp + rename, so a crash never leaves
                                     half a file for the mod to read

The mod rereads sinvr_grips.ini within half a second of a save. The pose
rules are in src/sinvr/render/grip_pose.h and hand_pose.html -- keep both
the same.
"""
import argparse
import http.server
import json
import os
import re
import shutil
import sys
import threading
import urllib.parse
import webbrowser

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from source_model import Model, ModelError, _find_ci, vmt_basetexture, vtf_to_png  # noqa: E402

DEFAULT_GAME = r"C:\Program Files (x86)\Steam\steamapps\common\SiN Episodes Emergence"

# What can be posed: section name -> model path under SE1\models.
ITEMS = {
    "v_magnum": "weapons/v_magnum/v_magnum.mdl",
    "v_assault_rifle": "weapons/v_assault_rifle/v_assault_rifle.mdl",
    "v_scattergun": "weapons/v_scattergun/v_scattergun.mdl",
    "frag_grenade": "weapons/grenades/frag_grenade.mdl",
    "mag_v_magnum": "weapons/v_magnum/v_magnum.mdl",
    "mag_v_assault_rifle": "weapons/v_assault_rifle/v_assault_rifle.mdl",
    "mag_v_scattergun": "weapons/v_scattergun/v_scattergun.mdl",
}
# Manual reload items (src/sinvr/input/manual_reload.h): the OFF hand, posed as
# Blade's right hand on one part of the gun. (part bone, show only that part)
ITEM_PART = {
    "mag_v_magnum": ("ValveBiped.Magazine", True),
    "mag_v_assault_rifle": ("ValveBiped.Clip", True),
    "mag_v_scattergun": ("ValveBiped.Clip", True),
}
ITEM_LABELS = {
    "v_magnum": "Magnum (pistol)",
    "v_assault_rifle": "Assault rifle",
    "v_scattergun": "Scattergun",
    "frag_grenade": "Frag grenade (held)",
    "mag_v_magnum": "Reload: magnum magazine in the off hand",
    "mag_v_assault_rifle": "Reload: rifle magazine in the off hand",
    "mag_v_scattergun": "Reload: scattergun magazine in the off hand",
}


def item_kind(key):
    return key.split("_", 1)[0] if key in ITEM_PART else "gun"


def item_gun(key):
    """The gun a reload item belongs to -- its snapshot is the gun's."""
    return key.split("_", 1)[1] if key in ITEM_PART else key
BLADE = "characters/Blade/blade.mdl"
BLADE_VR = "sinvr/blade_vr.mdl"   # blade_reweight.py's copy
HAND_PARTS = ("Forearm", "Hand", "Finger", "Anim_Attachment")
SKELETON_HEADER = """; SiN VR joint moves for Blade's hands -- written by tools/hand_pose (skeleton page).
; bone = dx dy dz: a RIGHT-hand joint moved in the right hand bone's own axes
; (x towards the fingers, y to the back of the hand, z across). The left hand
; gets the mirror. The rules are in src/sinvr/render/skeleton_fix.h.
"""
BONE_RE = re.compile(r"^[A-Za-z0-9_.]{1,63}$")
GRIPS_HEADER = """; SiN VR hand poses -- written by tools/hand_pose (hand_pose_tool.bat).
; One [section] per held model. The rules are in src/sinvr/render/grip_pose.h.
; Hand-editing is fine; the tool keeps comments and other sections.
"""


class Tool:
    def __init__(self, game):
        self.game = game
        self.se1 = os.path.join(game, "SE1")
        self.models = {}
        self.textures = {}
        self.lock = threading.Lock()

    # ---- models ---------------------------------------------------------------
    def model(self, key):
        with self.lock:
            if key not in self.models:
                rel = BLADE if key in ("blade", "blade_orig") else ITEMS[key]
                path = None
                if key == "blade":   # the reweighted copy the mod draws, if made
                    path = _find_ci(os.path.join(self.se1, "models", BLADE_VR))
                path = path or _find_ci(os.path.join(self.se1, "models", rel))
                if not path:
                    raise ModelError("model not found: " + rel)
                self.models[key] = Model(path)
            return self.models[key]

    def model_json(self, key):
        m = self.model(key)
        bones = [{"name": b["name"], "parent": b["parent"], "boneToModel": b["boneToModel"],
                  "poseToBone": b["poseToBone"]} for b in m.bones]
        mats = []
        frame_counts = {}
        for tex, mat in m.materials.items():
            name = m.textures[tex]
            if not key.startswith("blade") and name.lower() == "hands":
                continue   # the viewmodel's own arms -- hidden in game too
            if not key.startswith("blade") and self.additive(m, tex):
                continue   # additive glows (the grenade's light) are light, not surfaces
            verts = mat["verts"]
            tris = mat["tris"]
            if key in ITEM_PART and ITEM_PART[key][1]:
                # Only the magazine: triangles wholly on its bone.
                part = m.bone_index(ITEM_PART[key][0])
                keep = [any(v[1][k] == part and v[0][k] > 0.5 for k in range(v[2])) for v in verts]
                tris = [t for t in tris if keep[t[0]] and keep[t[1]] and keep[t[2]]]
                if not tris:
                    continue
            if key.startswith("blade"):
                if name.lower() != "bladebody":
                    continue
                keep = [all(w <= 0.0001 or any(p in m.bones[b]["name"] for p in HAND_PARTS)
                            for w, b in zip(v[0][:v[2]], v[1][:v[2]])) for v in verts]
                tris = [t for t in tris if keep[t[0]] and keep[t[1]] and keep[t[2]]]
            else:
                for v in verts:
                    frame_counts[v[1][0]] = frame_counts.get(v[1][0], 0) + 1
            used = sorted({i for t in tris for i in t})
            remap = {o: n for n, o in enumerate(used)}
            out = {"texture": tex, "name": name, "pos": [], "nrm": [], "uv": [], "bone": [],
                   "weight": [], "tris": []}
            for o in used:
                w, b, n, pos, nrm, uv = verts[o]
                out["pos"] += [round(x, 4) for x in pos]
                out["nrm"] += [round(x, 4) for x in nrm]
                out["uv"] += [round(uv[0], 5), round(uv[1], 5)]
                out["bone"] += [b[k] if k < n else 0 for k in range(3)]
                out["weight"] += [round(w[k], 4) if k < n else 0.0 for k in range(3)]
            for t in tris:
                out["tris"] += [remap[t[0]], remap[t[1]], remap[t[2]]]
            mats.append(out)
        frame_bone = None
        if frame_counts:
            frame_bone = m.bones[max(frame_counts, key=frame_counts.get)]["name"]
        if key in ITEM_PART:
            frame_bone = ITEM_PART[key][0]
        return {"name": key, "bones": bones, "materials": mats, "frame_bone": frame_bone}

    def additive(self, m, tex):
        vmt = m.texture_path(tex, os.path.join(self.se1, "materials"))
        if not vmt:
            return False
        with open(vmt, "r", encoding="latin-1") as f:
            return re.search(r'"?\$additive"?\s+"?1', f.read(), re.IGNORECASE) is not None

    def texture_png(self, key, tex):
        ck = (key, tex)
        with self.lock:
            if ck in self.textures:
                return self.textures[ck]
        m = self.model(key)
        png = b""
        vmt = m.texture_path(tex, os.path.join(self.se1, "materials"))
        if vmt:
            base = vmt_basetexture(vmt)
            vtf = _find_ci(os.path.join(self.se1, "materials", base + ".vtf")) if base else None
            if vtf:
                import io
                from PIL import Image
                im = Image.open(io.BytesIO(vtf_to_png(vtf))).convert("RGB")
                buf = io.BytesIO()
                im.save(buf, "PNG")
                png = buf.getvalue()
        with self.lock:
            self.textures[ck] = png
        return png

    def left_handed(self):
        try:
            with open(os.path.join(self.game, "sinvr.cfg"), "r", encoding="latin-1") as f:
                for line in f:
                    m = re.match(r"^\s*left_handed\s*=\s*(\S+)", line)
                    if m:
                        return m.group(1) in ("1", "true", "yes", "on")
        except OSError:
            pass
        return False

    # ---- the mod's snapshot ------------------------------------------------------
    def snapshot(self, item):
        path = os.path.join(self.game, "sinvr_gamepose", item_gun(item) + ".txt")
        if not os.path.exists(path):
            return None
        out = {"entity": None, "bones": {}, "blade": {}, "lefthanded": None}
        with open(path, "r", encoding="latin-1") as f:
            for line in f:
                parts = line.split()
                if not parts or parts[0].startswith("#"):
                    continue
                if parts[0] == "entity" and len(parts) == 13:
                    out["entity"] = [float(x) for x in parts[1:]]
                elif parts[0] == "bone" and len(parts) == 15:
                    out["bones"][parts[2]] = [float(x) for x in parts[3:]]
                elif parts[0] == "blade" and len(parts) == 15:
                    out["blade"][parts[2]] = [float(x) for x in parts[3:]]
                elif parts[0] == "lefthanded" and len(parts) == 2:
                    out["lefthanded"] = parts[1] == "1"
        return out

    # ---- the skeleton file -------------------------------------------------------
    @property
    def skeleton_path(self):
        return os.path.join(self.game, "sinvr_skeleton.ini")

    def read_skeleton(self):
        moves = {}
        path = self.skeleton_path
        if not os.path.exists(path):
            return moves
        cur = None
        with open(path, "r", encoding="latin-1") as f:
            for line in f:
                s = line.strip()
                m = re.match(r"^\[(.+)\]$", s)
                if m:
                    cur = m.group(1).strip().lower()
                    continue
                if cur == "blade" and "=" in s and not s.startswith(";"):
                    k, v = s.split("=", 1)
                    try:
                        d = [float(x) for x in v.split()]
                    except ValueError:
                        continue
                    if len(d) == 3:
                        moves[k.strip()] = d
        return moves

    def write_skeleton(self, moves):
        names = {b["name"] for b in self.model("blade").bones}
        lines = SKELETON_HEADER.splitlines() + ["", "[blade]"]
        for k, d in moves.items():
            if not BONE_RE.match(k) or k not in names or "_R_" not in k:
                raise ValueError("bad bone: " + k)
            d = [float(x) for x in d]
            if len(d) != 3 or not all(-10 < x < 10 for x in d):
                raise ValueError("bad move for " + k)
            if any(abs(x) > 1e-6 for x in d):
                lines.append("%s = %.4f %.4f %.4f" % (k, d[0], d[1], d[2]))
        path = self.skeleton_path
        if os.path.exists(path):
            shutil.copyfile(path, path + ".bak")
        tmp = path + ".tmp"
        with open(tmp, "w", encoding="latin-1", newline="\r\n") as f:
            f.write("\n".join(lines) + "\n")
        os.replace(tmp, path)

    # ---- the grips file --------------------------------------------------------
    @property
    def grips_path(self):
        return os.path.join(self.game, "sinvr_grips.ini")

    def read_section(self, item):
        values = {}
        path = self.grips_path
        if not os.path.exists(path):
            return values
        cur = None
        with open(path, "r", encoding="latin-1") as f:
            for line in f:
                s = line.strip()
                m = re.match(r"^\[(.+)\]$", s)
                if m:
                    cur = m.group(1).strip()
                    continue
                if cur and cur.lower() == item.lower() and "=" in s and not s.startswith(";"):
                    k, v = s.split("=", 1)
                    values[k.strip()] = v.strip()
        return values

    def write_section(self, item, values, comments):
        path = self.grips_path
        lines = []
        if os.path.exists(path):
            with open(path, "r", encoding="latin-1") as f:
                lines = f.read().splitlines()
            shutil.copyfile(path, path + ".bak")
        else:
            lines = GRIPS_HEADER.splitlines()
        new = ["[%s]" % item]
        for k, v in values.items():
            if k in comments:
                new.append("; " + comments[k])
            new.append("%s = %s" % (k, v))
        new.append("")
        start = end = None
        for i, line in enumerate(lines):
            m = re.match(r"^\s*\[(.+)\]\s*$", line)
            if m:
                if start is not None and end is None:
                    end = i
                if m.group(1).strip().lower() == item.lower():
                    start = i
        if start is not None:
            if end is None:
                end = len(lines)
            lines[start:end] = new
        else:
            if lines and lines[-1].strip():
                lines.append("")
            lines += new
        tmp = path + ".tmp"
        with open(tmp, "w", encoding="latin-1", newline="\r\n") as f:
            f.write("\n".join(lines).rstrip("\n") + "\n")
        os.replace(tmp, path)


KEY_RE = re.compile(r"^[a-z_0-9]{1,40}$")
VAL_RE = re.compile(r"^[A-Za-z0-9_.\- ]{0,400}$")


def make_handler(tool, page_path):
    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, fmt, *args):
            pass

        def send(self, code, body, ctype):
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(body)

        def send_json(self, obj, code=200):
            self.send(code, json.dumps(obj, separators=(",", ":")).encode(), "application/json")

        def item_arg(self, q):
            item = q.get("item", [""])[0]
            if item not in ITEMS:
                raise ValueError("unknown item")
            return item

        def do_GET(self):
            u = urllib.parse.urlparse(self.path)
            q = urllib.parse.parse_qs(u.query)
            try:
                if u.path in ("/", "/index.html"):
                    with open(page_path, "rb") as f:
                        self.send(200, f.read(), "text/html; charset=utf-8")
                elif u.path in ("/skeleton", "/skeleton.html"):
                    with open(os.path.join(os.path.dirname(page_path), "skeleton.html"), "rb") as f:
                        self.send(200, f.read(), "text/html; charset=utf-8")
                elif u.path == "/api/skeleton":
                    self.send_json({"moves": tool.read_skeleton(), "path": tool.skeleton_path})
                elif u.path == "/api/items":
                    self.send_json({
                        "game": tool.game,
                        "left_handed": tool.left_handed(),
                        "grips": tool.grips_path,
                        "items": [{"id": k, "label": ITEM_LABELS[k], "kind": item_kind(k),
                                   "snapshot": tool.snapshot(k) is not None,
                                   "saved": bool(tool.read_section(k).get("hand"))}
                                  for k in ITEMS]})
                elif u.path == "/api/model":
                    key = q.get("name", [""])[0]
                    if key not in ("blade", "blade_orig") and key not in ITEMS:
                        raise ValueError("unknown model")
                    self.send_json(tool.model_json(key))
                elif u.path == "/api/texture":
                    key = q.get("name", [""])[0]
                    if key not in ("blade", "blade_orig") and key not in ITEMS:
                        raise ValueError("unknown model")
                    png = tool.texture_png(key, int(q.get("i", ["0"])[0]))
                    self.send(200 if png else 404, png, "image/png")
                elif u.path == "/api/snapshot":
                    self.send_json({"snapshot": tool.snapshot(self.item_arg(q))})
                elif u.path == "/api/grip":
                    self.send_json({"values": tool.read_section(self.item_arg(q))})
                else:
                    self.send(404, b"not found", "text/plain")
            except (ValueError, ModelError, OSError) as e:
                self.send_json({"error": str(e)}, 400)

        def do_POST(self):
            u = urllib.parse.urlparse(self.path)
            q = urllib.parse.parse_qs(u.query)
            try:
                n = int(self.headers.get("Content-Length", "0"))
                if u.path == "/api/skeleton":
                    if n <= 0 or n > 64 * 1024:
                        raise ValueError("bad body")
                    body = json.loads(self.rfile.read(n).decode("utf-8"))
                    tool.write_skeleton(body.get("moves", {}))
                    self.send_json({"ok": True, "path": tool.skeleton_path})
                    return
                if u.path != "/api/grip":
                    raise ValueError("unknown endpoint")
                item = self.item_arg(q)
                if n <= 0 or n > 64 * 1024:
                    raise ValueError("bad body")
                body = json.loads(self.rfile.read(n).decode("utf-8"))
                values, comments = {}, {}
                for k, v in body.get("values", {}).items():
                    v = str(v)
                    if not KEY_RE.match(k) or not VAL_RE.match(v):
                        raise ValueError("bad key or value: " + k)
                    values[k] = v
                for k, c in body.get("comments", {}).items():
                    if k in values:
                        comments[k] = re.sub(r"[\r\n;\[\]]", " ", str(c))[:200]
                tool.write_section(item, values, comments)
                self.send_json({"ok": True, "path": tool.grips_path})
            except (ValueError, OSError, json.JSONDecodeError) as e:
                self.send_json({"error": str(e)}, 400)

    return Handler


def main():
    ap = argparse.ArgumentParser(description="SiN VR hand pose tool")
    ap.add_argument("game", nargs="?", default=DEFAULT_GAME,
                    help="the SiN Episodes Emergence folder (with SE1 and sinvr.cfg)")
    ap.add_argument("--port", type=int, default=8766)
    ap.add_argument("--no-browser", action="store_true")
    ap.add_argument("--skeleton", action="store_true", help="open the skeleton page")
    a = ap.parse_args()
    if not os.path.isdir(os.path.join(a.game, "SE1")):
        print("Not a SiN Episodes folder (no SE1 inside): " + a.game)
        print("Pass the game folder: hand_pose_tool.bat \"D:\\Games\\SiN Episodes Emergence\"")
        return 1
    tool = Tool(a.game)
    page = os.path.join(os.path.dirname(os.path.abspath(__file__)), "hand_pose.html")
    server = http.server.ThreadingHTTPServer(("127.0.0.1", a.port), make_handler(tool, page))
    url = "http://127.0.0.1:%d/" % a.port
    print("SiN VR hand pose tool: " + url)
    print("skeleton (joint positions): " + url + "skeleton")
    print("game folder: " + a.game)
    print("Ctrl+C to stop.")
    if not a.no_browser:
        page_url = url + ("skeleton" if a.skeleton else "")
        threading.Timer(0.5, lambda: webbrowser.open(page_url)).start()
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
