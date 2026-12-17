"""Export a rigged character from Blender to the game's .char format.

    blender -b --factory-startup --disable-autoexec models/neto/neto.blend \
        --python-exit-code 1 --python tools/export_character.py -- assets/characters/neto.char

Expects a Rigify skeleton (DEF-* bones), Z up, facing -Y, standing at the origin.
The detailed rig is reduced to the small skeleton in include/ashfall/character.hpp.
"""
import os
import re
import struct
import sys

import bpy
import numpy as np

HEIGHT = 1.72  # every character is scaled to this, matching the player's eye level
SIZE = 256     # texture layers; smaller images are enlarged without smoothing
BONES = ["Hips", "Spine", "Chest", "Head",
         "UpperArmL", "ForearmL", "HandL", "UpperArmR", "ForearmR", "HandR",
         "ThighL", "ShinL", "FootL", "ThighR", "ShinR", "FootR",
         "HairUpperL", "HairLowerL", "HairUpperR", "HairLowerR"]
# Where each game bone pivots; hair is optional.
JOINTS = {"Hips": "DEF-spine", "Spine": "DEF-spine.001", "Chest": "DEF-spine.003", "Head": "DEF-spine.006"}
for side in "LR":
    JOINTS |= {f"UpperArm{side}": f"DEF-upper_arm.{side}", f"Forearm{side}": f"DEF-forearm.{side}",
               f"Hand{side}": f"DEF-hand.{side}", f"Thigh{side}": f"DEF-thigh.{side}",
               f"Shin{side}": f"DEF-shin.{side}", f"Foot{side}": f"DEF-foot.{side}",
               f"HairUpper{side}": f"DEF-back-hair.001.{side.lower()}",
               f"HairLower{side}": f"DEF-back-hair.003.{side.lower()}"}
RULES = [(r"spine$|pelvis|back-ribbon", "Hips"), (r"spine\.00[12]$", "Spine"),
         (r"spine\.00[34]$|shoulder|breast", "Chest"), (r"spine\.00[56]$|eye|front-hair|side-hair", "Head"),
         (r"back-hair\.00[12]", "HairUpper*"), (r"back-hair\.00[34]", "HairLower*"), (r"back-hair", "Head"),
         (r"upper_arm", "UpperArm*"), (r"forearm", "Forearm*"), (r"hand|palm|thumb|f_", "Hand*"),
         (r"thigh", "Thigh*"), (r"shin", "Shin*"), (r"foot|toe", "Foot*")]


def game_bone(name):
    side = re.search(r"\.([LRlr])(\.|$)", name)
    for pattern, target in RULES:
        if re.search(pattern, name):
            if target.endswith("*"):
                if not side:
                    break
                target = target[:-1] + side.group(1).upper()
            return BONES.index(target)
    raise SystemExit(f"No rule for bone {name}; add one to RULES")


def convert(v):  # Blender: -Y forward, Z up. Game: +X forward, +Y up.
    return np.array((-v[1], v[2], -v[0]))


def layer_pixels(image):
    width, height = image.size
    if not width or not height:
        raise SystemExit(f"Texture {image.name} is missing: {image.filepath}")
    pixels = np.empty(width * height * 4, dtype=np.float32)
    image.pixels.foreach_get(pixels)
    pixels = pixels.reshape(height, width, 4)
    rows, columns = np.arange(SIZE) * height // SIZE, np.arange(SIZE) * width // SIZE
    return (np.clip(pixels[rows][:, columns], 0, 1) * 255 + 0.5).astype(np.uint8).tobytes()


def main():
    out = sys.argv[sys.argv.index("--") + 1]
    rig = next(o for o in bpy.data.objects if o.type == "ARMATURE")
    rig.data.pose_position = "REST"
    parts = [o for o in bpy.data.objects if o.type == "MESH" and not o.hide_render and o.find_armature() == rig]
    for part in parts:
        for modifier in part.modifiers:
            if modifier.type == "SUBSURF":
                modifier.show_viewport = False
    bpy.context.view_layer.update()
    graph = bpy.context.evaluated_depsgraph_get()

    deform = {b.name: game_bone(b.name) for b in rig.data.bones if b.use_deform and b.name.startswith("DEF-")}
    heads = {b.name: convert(rig.matrix_world @ b.head_local) for b in rig.data.bones}
    joints = np.array([heads.get(JOINTS[bone], heads[JOINTS["Head"]]) for bone in BONES])
    layers, vertices, lookup, indices, loose = [], [], {}, [], 0
    for part in parts:
        shape = part.evaluated_get(graph)
        mesh = shape.to_mesh()
        mesh.calc_loop_triangles()
        if not mesh.loop_triangles:
            continue
        uvs = mesh.uv_layers.active.data
        groups = [g.name for g in shape.vertex_groups]
        skin = []
        for vertex in mesh.vertices:
            place = convert(shape.matrix_world @ vertex.co)
            total = {}
            for group in vertex.groups:
                if groups[group.group] in deform and group.weight > 0:
                    bone = deform[groups[group.group]]
                    total[bone] = total.get(bone, 0) + group.weight
            if not total:  # follow the nearest joint rather than staying behind
                loose += 1
                total = {int(np.argmin(np.linalg.norm(joints - place, axis=1))): 1.0}
            best = sorted(total.items(), key=lambda item: -item[1])[:4]
            scale = 255 / sum(weight for _, weight in best)
            weights = [int(weight * scale) for _, weight in best]
            weights[0] += 255 - sum(weights)
            pad = [0] * (4 - len(best))
            skin.append((place, [bone for bone, _ in best] + pad, weights + pad))
        for triangle in mesh.loop_triangles:
            material = shape.material_slots[triangle.material_index].material
            image = next(n.image for n in material.node_tree.nodes if n.type == "TEX_IMAGE" and n.image)
            if image not in layers:
                layers.append(image)
            for loop, index in zip(triangle.loops, triangle.vertices):
                place, bones, weights = skin[index]
                u, v = uvs[loop].uv
                key = (*place.round(5), round(u, 5), round(v, 5), layers.index(image), *bones, *weights)
                if key not in lookup:
                    lookup[key] = len(vertices)
                    vertices.append(key)
                indices.append(lookup[key])
        shape.to_mesh_clear()

    if len(vertices) > 65535:
        raise SystemExit("Too many vertices for one character")
    scale = HEIGHT / max(v[1] for v in vertices)
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    with open(out, "wb") as file:
        file.write(b"ASHCHAR1" + struct.pack("<4I", len(vertices), len(indices), len(layers), len(BONES)))
        file.write((joints * scale).astype("<f4").tobytes())
        for v in vertices:
            file.write(struct.pack("<6f8B", *(c * scale for c in v[:3]), *v[3:]))
        file.write(np.array(indices, dtype="<u2").tobytes())
        for image in layers:
            file.write(layer_pixels(image))
    print(f"Exported {out}: {len(indices) // 3} triangles, {len(vertices)} vertices, "
          f"textures {[i.name for i in layers]}, {loose} unweighted vertices")


main()
