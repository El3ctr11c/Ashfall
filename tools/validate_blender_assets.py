"""Check generated sources, packed textures, skinning, and actual clip motion.

ALSOFT_DRIVERS=null blender -b -noaudio --factory-startup --disable-autoexec --python-exit-code 1 \
    --python tools/validate_blender_assets.py
"""
import json
import math
from pathlib import Path

import bpy
from mathutils import Matrix

ROOT = Path(__file__).resolve().parents[1]


def geometry(rig):
    parts = [o for o in bpy.context.scene.objects if o.type == "MESH" and o.find_armature() == rig]
    assert parts, "No skinned meshes"
    triangles = 0
    for obj in parts:
        obj.data.calc_loop_triangles()
        triangles += len(obj.data.loop_triangles)
        assert obj.data.uv_layers.active, f"Missing UVs: {obj.name}"
        for vertex in obj.data.vertices:
            assert all(math.isfinite(x) for x in vertex.co), f"Nonfinite vertex: {obj.name}"
            assert any(g.weight > 0 and obj.vertex_groups[g.group].name in rig.data.bones
                       for g in vertex.groups), f"Unweighted vertex: {obj.name}"
        for face in obj.data.polygons:
            material = obj.data.materials[face.material_index]
            images = [n.image for n in material.node_tree.nodes if n.type == "TEX_IMAGE" and n.image]
            assert images, f"Missing image material: {obj.name}"
            for image in images:
                assert image.size[0] > 0 and image.packed_file, f"Unpacked/missing image: {image.name}"
                assert image.source != "SEQUENCE", f"External sequence: {image.name}"
    return triangles


def pose(rig, frame):
    bpy.context.scene.frame_set(frame)
    bpy.context.view_layer.update()
    return tuple(x for b in rig.pose.bones for row in b.matrix for x in row)


def changed(a, b):
    return max(abs(x-y) for x,y in zip(a,b)) > 1e-5


def weapon(path):
    bpy.ops.wm.open_mainfile(filepath=str(path), load_ui=False, use_scripts=False)
    rig = next(o for o in bpy.context.scene.objects if o.type == "ARMATURE")
    triangles = geometry(rig)
    assert triangles < 5000, f"Weapon exceeds low-poly budget: {triangles}"
    manifest = json.loads(path.with_suffix(".json").read_text())
    assert set(manifest["clips"]) == {"idle", "equip", "fire", "alt_fire", "recover"}
    assert bpy.context.scene.render.fps == 60
    data = rig.animation_data
    track = data.nla_tracks[0]
    for clip, entry in manifest["clips"].items():
        action = bpy.data.actions[entry["action"]]
        assert action.use_fake_user and action.asset_data
        start, end = entry["frames"]
        # Check every authored key time, so even a 4-frame nail shot is exercised.
        frames = sorted({int(p.co.x) for layer in action.layers for strip in layer.strips
                         for bag in strip.channelbags for curve in bag.fcurves for p in curve.keyframe_points})
        assert frames[0] == start and frames[-1] == end
        track.mute = True
        data.action = action
        data.action_slot = action.slots[0]
        snapshots = [pose(rig, frame) for frame in frames]
        assert all(math.isfinite(x) for snapshot in snapshots for x in snapshot), clip
        assert any(changed(snapshots[0], snapshot) for snapshot in snapshots[1:]), f"Static action: {clip}"
        # A saved action is insufficient if the preview NLA slot does not evaluate it.
        sample = frames[len(frames)//2]
        expected = pose(rig, sample)
        data.action = None
        track.mute = False
        actual = pose(rig, entry["preview_frames"][0] + sample - 1)
        assert not changed(expected, actual), f"NLA reel differs from action: {clip}"
    assert all(bpy.data.objects.get(name) for name in ("socket_grip", "socket_support", "socket_muzzle"))
    print(f"Validated {path.name}: {triangles} triangles, 5 moving actions and matching NLA strips", flush=True)


def armor(path):
    bpy.ops.wm.open_mainfile(filepath=str(path), load_ui=False, use_scripts=False)
    rig = bpy.data.objects["rig"]
    triangles = geometry(rig)
    assert triangles < 5000, f"Armor exceeds low-poly budget: {triangles}"
    parts = list(bpy.data.collections["Armor · dark medieval plate"].objects)
    assert len(parts) >= 50
    # Exercise the original Rigify FK controls and measure a plate's evaluated geometry.
    # Rigify needs its animation-data drivers to switch IK/FK; remove only clips.
    if rig.animation_data:
        rig.animation_data.action = None
        for track in rig.animation_data.nla_tracks:
            track.mute = True
    rig.data.pose_position = "POSE"
    for bone in rig.pose.bones:
        bone.matrix_basis = Matrix.Identity(4)
        if "IK_FK" in bone: bone["IK_FK"] = 1.0
    rig.update_tag()
    obj = bpy.data.objects["Vambrace.L"]

    def vertices():
        bpy.context.view_layer.update()
        evaluated = obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
        mesh = evaluated.to_mesh()
        result = tuple(x for v in mesh.vertices for x in evaluated.matrix_world @ v.co)
        evaluated.to_mesh_clear()
        return result

    before = vertices()
    bone = rig.pose.bones["forearm_fk.L"]
    bone.rotation_mode = "XYZ"
    bone.rotation_euler.x = .65
    after = vertices()
    assert changed(before, after), "Armor does not follow the existing rig"
    assert all(math.isfinite(x) for x in after)
    print(f"Validated {path.name}: {triangles} triangles, {len(parts)} armor pieces, packed images, working rig", flush=True)


for source in sorted((ROOT/"models/weapons").glob("*.blend")):
    weapon(source)
assert len(list((ROOT/"models/weapons").glob("*.blend"))) == 5, "Expected all five weapons"
armor(ROOT/"models/neto-armored/neto-armored.blend")
