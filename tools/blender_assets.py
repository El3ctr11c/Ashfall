"""Small Blender-only helpers shared by the local asset builders."""
import math
from pathlib import Path

import bmesh
import bpy
from mathutils import Vector


def collection(name):
    result = bpy.data.collections.new(name)
    bpy.context.scene.collection.children.link(result)
    return result


def move_to(obj, target):
    for old in list(obj.users_collection):
        old.objects.unlink(obj)
    target.objects.link(obj)


def palette(colors):
    """One packed image, with a swatch per material, works with the .char exporter."""
    image = bpy.data.images.new("Ashfall palette", width=len(colors), height=1)
    image.pixels = [v for color in colors.values() for v in (*color, 1)]
    image.pack()
    result = {}
    for i, (name, color) in enumerate(colors.items()):
        material = bpy.data.materials.new(name)
        material.diffuse_color = (*color, 1)
        material.use_nodes = True
        nodes = material.node_tree.nodes
        shader = nodes.get("Principled BSDF")
        shader.inputs["Roughness"].default_value = 0.48
        shader.inputs["Metallic"].default_value = 0.55 if name not in ("Cloth", "Grip", "Black") else 0.0
        tex = nodes.new("ShaderNodeTexImage")
        tex.image = image
        tex.interpolation = "Closest"
        material.node_tree.links.new(tex.outputs["Color"], shader.inputs["Base Color"])
        material["swatch_u"] = (i + 0.5) / len(colors)
        result[name] = material
    return result


def finish(obj, name, material, target):
    obj.name = name
    move_to(obj, target)
    obj.data.materials.clear()
    obj.data.materials.append(material)
    uv = obj.data.uv_layers.active or obj.data.uv_layers.new(name="UVMap")
    for corner in uv.data:
        corner.uv = (material.get("swatch_u", 0.5), 0.5)
    return obj


def mesh(name, vertices, faces, material, target):
    data = bpy.data.meshes.new(name)
    data.from_pydata(vertices, [], faces)
    data.update()
    bm = bmesh.new()
    bm.from_mesh(data)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.to_mesh(data)
    bm.free()
    obj = bpy.data.objects.new(name, data)
    target.objects.link(obj)
    return finish(obj, name, material, target)


def box(name, center, size, material, target, bevel=0.0):
    bpy.ops.mesh.primitive_cube_add(size=1, location=center)
    obj = bpy.context.object
    obj.scale = size
    bpy.ops.object.transform_apply(location=False, rotation=False, scale=True)
    if bevel:
        mod = obj.modifiers.new("Forged edges", "BEVEL")
        mod.width, mod.segments = bevel, 1
        bpy.ops.object.modifier_apply(modifier=mod.name)
    return finish(obj, name, material, target)


def tube(name, start, end, radii, material, target, sides=8, cap=True):
    """Tapered elliptical prism along an arbitrary axis."""
    a, b = Vector(start), Vector(end)
    axis = (b - a).normalized()
    x = Vector((1, 0, 0))
    x = (x - axis * x.dot(axis)).normalized()
    y = axis.cross(x)
    vertices = []
    for point, (rx, ry) in zip((a, b), radii):
        for i in range(sides):
            angle = 2 * math.pi * i / sides
            vertices.append(point + x * (rx * math.cos(angle)) + y * (ry * math.sin(angle)))
    faces = [(i, (i + 1) % sides, (i + 1) % sides + sides, i + sides) for i in range(sides)]
    if cap:
        faces += [tuple(reversed(range(sides))), tuple(range(sides, 2 * sides))]
    return mesh(name, vertices, faces, material, target)


def rings(name, levels, material, target, sides=12, arc=None):
    """Levels are (z, center_y, radius_x, radius_y); optionally leave a face opening."""
    angles = [2 * math.pi * i / sides for i in range(sides)] if arc is None else [
        math.radians(arc[0] + (arc[1] - arc[0]) * i / (sides - 1)) for i in range(sides)]
    vertices = [(rx * math.sin(a), cy - ry * math.cos(a), z)
                for z, cy, rx, ry in levels for a in angles]
    faces = []
    for row in range(len(levels) - 1):
        for i in range(sides if arc is None else sides - 1):
            j = (i + 1) % sides
            faces.append((row * sides + i, row * sides + j, (row + 1) * sides + j, (row + 1) * sides + i))
    return mesh(name, vertices, faces, material, target)


def plate(name, outline, ridge, material, target):
    """Faceted convex plate with real thickness and an editable outline."""
    n = len(outline)
    verts = list(outline) + [ridge] + [(x, y + 0.012, z) for x, y, z in outline]
    faces = [(i, (i + 1) % n, n) for i in range(n)]
    faces += [(i, n + 1 + i, n + 1 + (i + 1) % n, (i + 1) % n) for i in range(n)]
    faces.append(tuple(range(n + 1, 2 * n + 1)))
    return mesh(name, verts, faces, material, target)


def skin(obj, rig, bone):
    # Apply object transforms before weighting, so the rest coordinates are explicit.
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
    obj.vertex_groups.new(name=bone).add(list(range(len(obj.data.vertices))), 1, "REPLACE")
    mod = obj.modifiers.new("Follow skeleton", "ARMATURE")
    mod.object = rig
    obj.parent = rig


def studio(target, distance=3.5, center=(0, 0, 0.85), ortho=2.15, resolution=(700, 800)):
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = 24
    scene.cycles.use_denoising = True
    scene.render.resolution_x, scene.render.resolution_y = resolution
    scene.render.resolution_percentage = 100
    if hasattr(scene.render.image_settings, "media_type"):
        scene.render.image_settings.media_type = "IMAGE"
    scene.render.image_settings.file_format = "PNG"
    scene.world = bpy.data.worlds.new("Studio world")
    scene.world.use_nodes = True
    scene.world.node_tree.nodes["Background"].inputs[0].default_value = (0.16, 0.19, 0.25, 1)
    scene.world.node_tree.nodes["Background"].inputs[1].default_value = 0.35
    scene.view_settings.view_transform = "AgX"
    bpy.ops.object.camera_add(location=Vector(center) + Vector((distance * 0.62, -distance, distance * 0.32)))
    camera = bpy.context.object
    camera.name = "Preview camera"
    camera.rotation_euler = (Vector(center) - camera.location).to_track_quat("-Z", "Y").to_euler()
    camera.data.type, camera.data.ortho_scale = "ORTHO", ortho
    move_to(camera, target)
    scene.camera = camera
    for name, offset, energy, color, size in [
        ("Key", (-2, -3, 4), 350, (0.82, 0.89, 1), 3),
        ("Fill", (3, -1, 2), 220, (1, 0.83, 0.68), 2),
        ("Rim", (1, 3, 3), 500, (0.57, 0.69, 1), 2),
    ]:
        bpy.ops.object.light_add(type="AREA", location=Vector(center) + Vector(offset))
        light = bpy.context.object
        light.name, light.data.energy, light.data.color, light.data.shape, light.data.size = name, energy, color, "DISK", size
        light.rotation_euler = (Vector(center) - light.location).to_track_quat("-Z", "Y").to_euler()
        move_to(light, target)
    return camera


def viewport(center, distance):
    from mathutils import Quaternion
    for screen in bpy.data.screens:
        for area in screen.areas:
            if area.type == "VIEW_3D":
                space = area.spaces.active
                space.shading.type = "MATERIAL"
                space.region_3d.view_location = center
                space.region_3d.view_distance = distance
                space.region_3d.view_rotation = Quaternion((0.89, 0.37, 0.10, 0.23)).normalized()


def save(path):
    path = Path(path).resolve()
    path.parent.mkdir(parents=True, exist_ok=True)
    bpy.context.preferences.filepaths.save_version = 0
    bpy.ops.wm.save_as_mainfile(filepath=str(path), compress=True)


def render(path):
    bpy.context.scene.render.filepath = str(Path(path).resolve())
    bpy.ops.render.render(write_still=True)
