"""Create a separate, packed Neto variant; never write into the source model.

ALSOFT_DRIVERS=null blender -b -noaudio --factory-startup --disable-autoexec --python-exit-code 1 \
    --python tools/create_armored_neto.py -- [--force] [--render]
"""
import argparse
import math
from pathlib import Path
import shutil
import sys

import bpy
from mathutils import Vector

sys.path.insert(0, str(Path(__file__).resolve().parent))
from blender_assets import collection, palette, box, tube, rings, plate, mesh, skin, studio, viewport, save, render

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--force", action="store_true", help="Replace the generated variant, including any manual edits")
    parser.add_argument("--render", action="store_true")
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else [])
    source = ROOT / "models/neto/neto.blend"
    output = ROOT / "models/neto-armored/neto-armored.blend"
    if output.exists() and not args.force:
        raise SystemExit(f"Preserving {output}; pass --force to rebuild it")
    bpy.ops.wm.open_mainfile(filepath=str(source), load_ui=False, use_scripts=False)
    rig = bpy.data.objects["rig"]
    rig.data.pose_position = "REST"
    # Keep the original rig, actions, face, and hair. Only edit this new file.
    for obj in bpy.data.objects:
        if obj.type in {"CAMERA", "LIGHT"}:
            obj.hide_render = True
    armor = collection("Armor · dark medieval plate")
    mats = palette({"Blackened steel": (0.19, 0.205, 0.19), "Plate facets": (0.28, 0.30, 0.275),
                    "Polished edges": (0.43, 0.45, 0.40), "Cloth": (0.038, 0.047, 0.036),
                    "Rivets": (0.43, 0.37, 0.24), "Scarf": (0.065, 0.080, 0.048),
                    "Scarf folds": (0.090, 0.105, 0.065), "Leather": (0.19, 0.095, 0.045)})
    steel, facet, edge, cloth, rivet, scarf, folds, leather = mats.values()
    for material in (scarf, folds, leather):
        shader = material.node_tree.nodes.get("Principled BSDF")
        shader.inputs["Metallic"].default_value = 0
        shader.inputs["Roughness"].default_value = .85

    def bind(obj, bone="DEF-spine.003"):
        skin(obj, rig, bone)
        obj["part"] = "Removable armor and clothing"
        return obj

    def ribbon(name, points, width, material, bone="DEF-spine.003"):
        """A strip follows the breastplate's curvature, instead of cutting through it."""
        points = [Vector(p) for p in points]
        vertices = []
        for i, point in enumerate(points):
            tangent = points[min(i+1, len(points)-1)] - points[max(0, i-1)]
            across = Vector((tangent.z, 0, -tangent.x)).normalized() * width / 2
            vertices.extend((point-across, point+across))
        faces = [(2*i, 2*i+1, 2*i+3, 2*i+2) for i in range(len(points)-1)]
        # Back faces and edges give straps real thickness for oblique views.
        n = len(vertices)
        vertices += [v + Vector((0,.006,0)) for v in vertices]
        faces += [tuple(n+j for j in reversed(face)) for face in list(faces)]
        for i in range(len(points)-1):
            for j in (0,1):
                k = 2*i+j
                faces.append((k,k+2,k+2+n,k+n))
        faces += [(0,1,n+1,n),(n-2,2*n-2,2*n-1,n-1)]
        return bind(mesh(name, vertices, faces, material, armor), bone)

    # Replace the floral clothing with a dark gambeson, retaining face and hands.
    for name in ("upper-body", "lower-body", "belly"):
        obj = bpy.data.objects[name]
        obj.data.materials.append(cloth)
        slot = len(obj.data.materials) - 1
        uv = obj.data.uv_layers.active
        for face in obj.data.polygons:
            verts = [obj.data.vertices[i] for i in face.vertices]
            if name != "upper-body" or all((obj.matrix_world @ v.co).z < 1.335 for v in verts):
                face.material_index = slot
                for loop in face.loop_indices:
                    uv.data[loop].uv = (cloth["swatch_u"], 0.5)

    bind(rings("Cuirass · sides and back", [(1.06, .03, .13, .12), (1.18, .035, .165, .15),
                                            (1.29, .04, .14, .125)], steel, armor, sides=16))
    # Broad, gently curved plate with a low center ridge and a pointed waist.
    rows = [(1.075,.13,.12), (1.115,.145,.15), (1.18,.162,.165),
            (1.245,.15,.155), (1.295,.115,.12)]
    columns = 11
    vertices = []
    for row, (z, width, depth) in enumerate(rows):
        for j in range(columns):
            angle = -math.pi/2 + math.pi*j/(columns-1)
            center = math.cos(angle)
            height = z - (.026 if row==0 else .012 if row==len(rows)-1 else 0)*center
            vertices.append((width*math.sin(angle), -.015-depth*center, height))
    faces = [(i*columns+j,i*columns+j+1,(i+1)*columns+j+1,(i+1)*columns+j)
             for i in range(len(rows)-1) for j in range(columns-1)]
    bind(mesh("Breastplate · curved", vertices, faces, facet, armor))
    for row, label in ((0,"waist"),(len(rows)-1,"neckline")):
        points = [(x,y-.004,z) for x,y,z in vertices[row*columns:(row+1)*columns]]
        ribbon("Breastplate rolled rim · "+label,points,.008,edge)
    ribbon("Breastplate center seam", [(0,-.138,1.05),(0,-.169,1.115),
           (0,-.184,1.18),(0,-.174,1.245),(0,-.138,1.282)], .004, steel)

    # A soft, low scarf replaces the rigid gorget; the entire head stays uncovered.
    bind(rings("Scarf · wrapped collar", [(1.275,.035,.14,.13), (1.30,.035,.13,.125),
               (1.32,.035,.10,.105), (1.345,.035,.083,.083)], scarf, armor, sides=16))
    bind(rings("Scarf · lower fold", [(1.282,.034,.142,.132), (1.295,.034,.133,.13),
               (1.303,.034,.12,.125)], folds, armor, sides=16))
    bind(rings("Scarf · top fold", [(1.325,.035,.095,.097), (1.338,.035,.089,.091),
               (1.347,.035,.083,.085)], folds, armor, sides=16))
    ribbon("Scarf · tucked end", [(-.065,-.095,1.31),(-.09,-.13,1.27),
           (-.073,-.15,1.235)], .052, scarf)

    ribbon("Leather baldric", [(.12,-.095,1.30),(.096,-.153,1.255),(.048,-.185,1.205),
           (-.023,-.179,1.15),(-.105,-.141,1.085),(-.13,-.10,1.065)], .029, leather)
    for i, (x,y,z) in enumerate([(.103,-.151,1.272),(.074,-.177,1.232),
                                (-.018,-.188,1.158),(-.080,-.161,1.107)]):
        bind(box(f"Baldric stud {i}",(x,y,z),(.006,.005,.006),rivet,armor,bevel=.001))
    for i in range(2):
        z = 1.065 - i*.045
        bind(rings(f"Fauld lame {i+1}", [(z, .035, .14+i*.012, .13), (z-.05, .035, .153+i*.012, .14)],
                   facet if i % 2 else steel, armor), "DEF-spine")
    bind(rings("Leather waist belt", [(1.039,.035,.149,.145),(1.004,.035,.16,.152)],
               leather,armor,sides=16), "DEF-spine")
    for label, center, size in [
        ("top",(.038,-.123,1.04),(.046,.01,.007)),
        ("bottom",(.038,-.13,1.006),(.046,.01,.007)),
        ("left",(.017,-.128,1.023),(.007,.01,.035)),
        ("right",(.059,-.128,1.023),(.007,.01,.035)),
        ("tongue",(.038,-.134,1.023),(.034,.006,.004)),
    ]:
        bind(box("Belt buckle · "+label,center,size,rivet,armor,bevel=.001), "DEF-spine")
    for sign, side in ((1, "L"), (-1, "R")):
        mirror = lambda points: [(sign*x, y, z) for x, y, z in points]
        for i in range(2):
            z = .96-i*.065
            bind(plate(f"Tasset.{side}.{i}", mirror([(.015, -.112, z), (.155, -.085, z+.02),
                       (.18, -.11, z-.07), (.04, -.152, z-.075)]), (sign*.105, -.165, z-.03),
                       facet if i else steel, armor), "DEF-thigh." + side)
        a = rig.data.bones["DEF-upper_arm."+side].head_local
        b = rig.data.bones["DEF-forearm."+side].head_local
        c = rig.data.bones["DEF-hand."+side].head_local
        axis = (b-a).normalized()
        across = Vector((1,0,0))
        across = (across-axis*across.dot(axis)).normalized()
        around = axis.cross(across)
        vertices = []
        for along, radius in [(-.04,.015),(-.025,.065),(.01,.094),(.05,.098),(.085,.085)]:
            center = a+axis*along+Vector((0,0,.012))
            for j in range(12):
                angle = math.tau*j/12
                vertices.append(center+across*radius*math.cos(angle)+around*radius*.92*math.sin(angle))
        faces = [(row*12+j,row*12+(j+1)%12,(row+1)*12+(j+1)%12,(row+1)*12+j)
                 for row in range(4) for j in range(12)]
        faces.append(tuple(reversed(range(12))))
        bind(mesh("Pauldron dome."+side,vertices,faces,facet,armor),"DEF-upper_arm."+side)
        for i in range(2):
            p = a.lerp(b, .38+i*.22)
            q = a.lerp(b, .70+i*.22)
            radius = .084-i*.01
            bind(tube(f"Pauldron lame.{side}.{i}", p, q,
                      ((radius,.077-i*.008),(radius*.94,.072-i*.008)), steel,
                      armor, sides=12), "DEF-upper_arm."+side)
            bind(tube(f"Pauldron rim.{side}.{i}", q, q+(b-a).normalized()*.01,
                      ((radius*.96,.074-i*.008),(radius*.96,.074-i*.008)), edge, armor, sides=12), "DEF-upper_arm."+side)
        bind(tube("Couter."+side, b.lerp(c,-.08), b.lerp(c,.18), ((.067,.068),(.068,.07)), facet, armor), "DEF-forearm."+side)
        bind(tube("Vambrace."+side, b.lerp(c,.42), b.lerp(c,.91), ((.063,.067),(.085,.085)), steel, armor, sides=12), "DEF-forearm."+side)
        bind(tube("Gauntlet cuff."+side, b.lerp(c,.82), c, ((.088,.088),(.067,.065)), edge, armor, sides=12), "DEF-forearm."+side)
        hand = rig.data.bones["DEF-hand."+side]
        bind(tube("Gauntlet."+side, hand.head_local, hand.tail_local, ((.053,.045),(.043,.035)), steel, armor), "DEF-hand."+side)
        x = sign*.087
        bind(plate("Cuisses."+side, [(x-sign*.065,-.066,.85),(x+sign*.065,-.065,.85),
                   (x+sign*.06,-.085,.57),(x-sign*.06,-.085,.57)], (x,-.125,.71), steel, armor), "DEF-thigh."+side)
        bind(plate("Poleyn."+side, [(x-sign*.075,-.075,.55),(x+sign*.075,-.075,.55),
                   (x+sign*.055,-.10,.455),(x,-.125,.43),(x-sign*.055,-.10,.455)],
                   (x,-.145,.50), facet, armor), "DEF-shin."+side)
        bind(plate("Greave."+side, [(x-sign*.065,-.065,.445),(x+sign*.065,-.065,.445),
                   (x+sign*.075,-.08,.10),(x,-.13,.07),(x-sign*.075,-.08,.10)],
                   (x,-.145,.28), steel, armor), "DEF-shin."+side)
        bind(tube("Greave ridge."+side, (x,-.147,.12), (x,-.147,.41), ((.004,.004),(.004,.004)), edge, armor, sides=4), "DEF-shin."+side)
        for i in range(3):
            bind(box(f"Sabatons.{side}.{i}", (x,.07-i*.06,.055-i*.012), (.16,.075,.065),
                     facet if i%2 else steel, armor, bevel=.012), "DEF-foot."+side)

    # Use portable image shaders; the original contains renderer-specific node groups.
    used = set()
    for obj in bpy.data.objects:
        if obj.type != "MESH" or obj.find_armature() != rig:
            continue
        for material in obj.data.materials:
            if not material or material in mats.values() or material in used:
                continue
            used.add(material)
            image = next(n.image for n in material.node_tree.nodes if n.type=="TEX_IMAGE" and n.image)
            # The source's expression images are sequences. Freeze their neutral
            # image so preview frames cannot request nonexistent numbered files.
            if image.source == "SEQUENCE":
                image.source = "FILE"
            if not image.packed_file:
                image.pack()
            nodes = material.node_tree.nodes
            nodes.clear()
            tex, shader, out = nodes.new("ShaderNodeTexImage"), nodes.new("ShaderNodeBsdfPrincipled"), nodes.new("ShaderNodeOutputMaterial")
            tex.image, tex.interpolation = image, "Closest"
            shader.inputs["Roughness"].default_value = .8
            links = material.node_tree.links
            links.new(tex.outputs["Color"], shader.inputs["Base Color"])
            links.new(tex.outputs["Alpha"], shader.inputs["Alpha"])
            links.new(shader.outputs[0], out.inputs["Surface"])
    # Missing, unused painting layers are not dependencies of this self-contained copy.
    for image in list(bpy.data.images):
        if image.source == "FILE" and not image.packed_file and image.size[0] > 0:
            image.pack()
    scene = bpy.context.scene
    scene["asset_notes"] = "Helmet-free dark medieval armor with Neto's original exposed hair, a low olive scarf, curved breastplate, rounded layered pauldrons, leather baldric and waist belt. Armor is a separate collection, weighted to the original Rigify rig. Rest position for editing; switch armature to Pose Position to use the original controls."
    scene["source_credit"] = "neto model created by @evanciao"
    studio(collection("Preview studio"))
    viewport((0,0,.9), 2.8)
    bpy.ops.object.select_all(action="DESELECT")
    rig.select_set(True)
    bpy.context.view_layer.objects.active = rig
    save(output)
    shutil.copy2(source.parent/"LICENSE.txt", output.parent/"LICENSE.txt")
    (output.parent/"README.txt").write_text(scene["asset_notes"]+"\n\n"+scene["source_credit"]+"\nSee LICENSE.txt. Original model preserved in ../neto/.\n")
    if args.render:
        render(output.parent/"preview.png")
    print(f"Created {output}")


if __name__ == "__main__":
    main()
