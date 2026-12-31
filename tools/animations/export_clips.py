"""Exports the animations of a Mixamo-rigged FBX to sinvr_anims.bin, which the
mod's full-body animator (src/sinvr/render/body_anim.h) plays on any character.

    blender -b --factory-startup -P export_clips.py -- <file.fbx> <out.bin> [clip ...]

Nothing here comes from the game. What is stored per bone is how it is turned from
the rig's own rest pose, in character space (x left, -y forward, z up), so that the
mod can put it on a skeleton with other bone axes.

    "SVA1"  int bones, int clips
    bones   char name[24], float rest joint[3]          (metres, rest pose)
    clips   char name[40], int frames, float fps, float speed (m/s, forward)
            frames x ( float hips[3], bones x int16 quaternion xyzw )
"""
import struct
import sys

import bpy
from mathutils import Vector

BONES = ["Hips", "Spine", "Spine1", "Spine2", "Neck", "Head"] + [
    s + b for s in ("Left", "Right") for b in
    ("Shoulder", "Arm", "ForeArm", "Hand", "UpLeg", "Leg", "Foot", "ToeBase", "HandMiddle1")]


def main():
    args = sys.argv[sys.argv.index("--") + 1:]
    fbx, out, wanted = args[0], args[1], args[2:]
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.fbx(filepath=fbx)
    scene = bpy.context.scene
    arm = next(o for o in bpy.data.objects if o.type == "ARMATURE")
    for o in list(bpy.data.objects):
        if o.type == "MESH":
            bpy.data.objects.remove(o)
    world = arm.matrix_world
    turn = world.to_quaternion()
    bones = [arm.data.bones["mixamorig:" + b] for b in BONES]
    rest = [turn @ b.matrix_local.to_quaternion() for b in bones]
    data = bytearray()
    for name, b in zip(BONES, bones):
        data += struct.pack("<24s3f", name.encode(), *(world @ b.head_local))
    clips = 0
    for act in sorted(bpy.data.actions, key=lambda a: a.name):
        name = act.name.split("|")[-1]
        if wanted and name not in wanted:
            continue
        arm.animation_data.action = act
        arm.animation_data.action_slot = act.slots[0]
        f0, f1 = (int(round(f)) for f in act.frame_range)
        hips, quats, toes = [], [], []
        for f in range(f0, f1 + 1):
            scene.frame_set(f)
            pose = [arm.pose.bones[b.name].matrix for b in bones]
            hips.append(world @ pose[0].to_translation())
            quats.append([(turn @ p.to_quaternion()) @ r.inverted() for p, r in zip(pose, rest)])
            toes.append([world @ pose[BONES.index(s + "ToeBase")].to_translation() for s in ("Left", "Right")])
        n = len(hips)
        drift = hips[-1] - hips[0]
        fps = scene.render.fps
        # How fast it goes: the travel (up, on a ladder), or in place, how fast the
        # lower foot goes back.
        speed = -drift.y / ((n - 1) / fps)
        climb = drift.z if "Climb" in name and "Finish" not in name else 0.0
        if climb:
            speed = climb / ((n - 1) / fps)
        if abs(speed) < 0.3:
            back = sorted((toes[i][k] - toes[i - 1][k]).y * fps for i in range(1, n)
                          for k in [0 if toes[i][0].z < toes[i][1].z else 1])
            speed = back[len(back) // 2]
        data += struct.pack("<40siff", name.encode(), n, fps, speed)
        for i in range(n):
            # In place: the player moves the character, not the clip.
            h = hips[i] - Vector((drift.x, drift.y, climb)) * (i / (n - 1))
            data += struct.pack("<3f", *h)
            for q in quats[i]:
                q = q.normalized()
                data += struct.pack("<4h", *(int(round(v * 32767)) for v in (q.x, q.y, q.z, q.w)))
        clips += 1
        print("clip %-40s %3d frames, %.2f m/s" % (name, n, speed))
    with open(out, "wb") as f:
        f.write(b"SVA1" + struct.pack("<2i", len(BONES), clips) + data)
    print("wrote", out, len(data), "bytes")


main()
