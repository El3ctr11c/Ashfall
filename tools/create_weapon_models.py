"""Build the five original weapon sources and editable 60 fps animation actions.

ALSOFT_DRIVERS=null blender -b -noaudio --factory-startup --disable-autoexec --python-exit-code 1 \
    --python tools/create_weapon_models.py -- [--force] [--render] [--only revolver]
"""
import argparse
import json
import math
from pathlib import Path
import sys

import bpy

sys.path.insert(0, str(Path(__file__).resolve().parent))
from blender_assets import collection, palette, box, tube, skin, studio, viewport, save, render

ROOT = Path(__file__).resolve().parents[1]
WEAPONS = {"revolver": (.38, .47), "shotgun": (.95, .61), "nailgun": (.07, .47),
           "railgun": (6.0, .76), "rocket-launcher": (.90, .58)}


def build(name, render_preview):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    parts = collection("Weapon · " + name)
    guides = collection("Rig and attachment sockets")
    materials = palette({"Steel": (.46,.49,.55), "Dark steel": (.11,.13,.17), "Grip": (.18,.09,.065),
                         "Red enamel": (.56,.045,.03), "Ochre enamel": (.61,.36,.065),
                         "Olive enamel": (.20,.25,.16), "Black": (.018,.022,.027),
                         "Energy": (.32,.83,1), "Brass": (.75,.48,.13), "Flash": (1,.72,.24)})
    steel, dark, grip, red, yellow, olive, black, energy, brass, flash = materials.values()
    for mat in (energy, flash):
        shader = mat.node_tree.nodes.get("Principled BSDF")
        shader.inputs["Emission Color"].default_value = mat.diffuse_color
        shader.inputs["Emission Strength"].default_value = 2
    wait, muzzle = WEAPONS[name]
    skeleton = bpy.data.armatures.new(name + " skeleton")
    rig = bpy.data.objects.new(name + " rig", skeleton)
    guides.objects.link(rig)
    rig.show_in_front = True
    bpy.context.view_layer.objects.active = rig
    rig.select_set(True)
    bpy.ops.object.mode_set(mode="EDIT")
    grip_offset = .16 if name == "nailgun" else 0
    pivots = {"Root": (0,0,0), "Trigger": (0,.015+grip_offset,-.07), "Mechanism": (0,-.06,.025),
              "Secondary": (.09,-.04,.08), "Projectile": (-.16,-.12,-.03),
              "MuzzleFlash": (0,-muzzle,.025)}
    if name == "shotgun": pivots["Mechanism"] = (0,-.37,-.035)
    if name == "railgun":
        pivots |= {f"Coil{i+1}": (0,-.22-i*.10,.025) for i in range(5)}
    if name == "rocket-launcher": pivots["Projectile"] = (0,-.49,.025)
    for bone_name, point in pivots.items():
        bone = skeleton.edit_bones.new(bone_name)
        bone.head, bone.tail = point, (point[0],point[1]+.06,point[2])
        if bone_name != "Root": bone.parent = skeleton.edit_bones["Root"]
    bpy.ops.object.mode_set(mode="OBJECT")
    skeleton.display_type = "STICK"

    def bind(obj, bone="Root"):
        skin(obj, rig, bone)
        return obj

    def block(label, center, size, mat=steel, bone="Root", bevel=.004):
        return bind(box(label,center,size,mat,parts,bevel),bone)

    def barrel(label, x, back, front, z, radius, mat=steel, bone="Root"):
        obj = bind(tube(label,(x,back,z),(x,front,z),((radius,radius),(radius,radius)),mat,parts,sides=10,cap=False),bone)
        # Recessed black bore and a bright rim make an actual open muzzle readable.
        bind(tube(label+" bore",(x,front+.008,z),(x,front+.035,z),
                  ((radius*.73,radius*.73),(radius*.73,radius*.73)),black,parts,sides=10),bone)
        vertices, faces = [], []
        for r in (radius,radius*.72):
            for i in range(10):
                a=i*math.tau/10
                vertices.append((x+r*math.cos(a),front,z+r*math.sin(a)))
        for i in range(10): faces.append((i,(i+1)%10,(i+1)%10+10,i+10))
        from blender_assets import mesh
        bind(mesh(label+" muzzle rim",vertices,faces,steel,parts),bone)
        return obj

    def rivets(x, ys, z):
        for i,y in enumerate(ys):
            block(f"Receiver pin {x} {i}",(x,y,z),(.008,.012,.012),steel,bevel=.002)

    handle = box("Angled grip",(0,.025+grip_offset,-.11),(.062,.085,.19),grip,parts,.009)
    handle.rotation_euler.x = -.24
    bind(handle)
    for i in range(4): block(f"Grip groove {i}",(0,.070+grip_offset-i*.009,-.055-i*.032),(.064,.008,.012),dark,bevel=.001)
    block("Trigger guard base",(0,-.046+grip_offset,-.13),(.018,.10,.012),dark,bevel=.002)
    block("Trigger guard front",(0,-.09+grip_offset,-.087),(.018,.014,.095),dark,bevel=.003)
    block("Trigger",(0,-.03+grip_offset,-.072),(.015,.02,.065),steel,"Trigger",.003)
    if name == "revolver":
        block("Receiver",(0,-.025,.018),(.082,.23,.10),steel,bevel=.008)
        bind(tube("Six chamber cylinder",(0,-.012,.025),(0,-.123,.025),((.067,.067),(.067,.067)),dark,parts,sides=12),"Mechanism")
        for i in range(6):
            angle = i*math.tau/6
            x,z = .047*math.cos(angle),.025+.047*math.sin(angle)
            bind(tube(f"Chamber flute {i}",(x,-.02,z),(x,-.11,z),((.013,.013),(.013,.013)),steel,parts,sides=6),"Mechanism")
            bind(tube(f"Cartridge {i}",(x,-.008,z),(x,.004,z),((.009,.009),(.009,.009)),brass,parts,sides=6),"Mechanism")
        barrel("Long barrel",0,-.12,-.46,.057,.026)
        block("Underlug",(0,-.265,.012),(.035,.28,.036),dark)
        block("Front sight",(0,-.43,.096),(.012,.035,.025),red)
        block("Rear sight",(0,.066,.09),(.042,.018,.016),dark)
        block("Hammer",(0,.105,.073),(.022,.04,.06),dark,"Secondary")
        bind(tube("Ricochet coin",(-.16,-.12,-.035),(-.16,-.12,-.025),((.029,.029),(.029,.029)),brass,parts,sides=12),"Projectile")
        rivets(.044,[-.08,.06],.03)
    elif name == "shotgun":
        block("Breech",(0,0,.025),(.115,.31,.12),dark,bevel=.009)
        block("Receiver top",(0,-.03,.09),(.095,.25,.028),steel)
        for x in (-.033,.033): barrel("Twin barrel "+str(x),x,-.13,-.60,.04,.029)
        block("Pump",(0,-.36,-.027),(.12,.19,.078),grip,"Mechanism",.009)
        for i in range(6): block(f"Pump rib {i}",(0,-.285-i*.028,-.025),(.126,.009,.084),dark,"Mechanism",.002)
        block("Breech latch",(.067,.02,.06),(.025,.065,.035),red,"Secondary")
        block("Stock",(0,.245,-.012),(.074,.23,.105),grip,bevel=.012)
        block("Butt pad",(0,.365,-.02),(.09,.025,.13),dark)
        barrel("Explosive port",0,-.10,-.25,-.055,.033,dark)
        bind(tube("Lobbed charge",(-.16,-.12,-.03),(-.16,-.20,-.03),((.026,.026),(.026,.026)),red,parts),"Projectile")
        block("Sight bead",(0,-.57,.08),(.012,.014,.016),brass)
        rivets(.06,[-.08,.08],.04)
    elif name == "nailgun":
        block("Industrial receiver",(0,-.035,.02),(.155,.32,.15),yellow,bevel=.012)
        block("Feed magazine",(0,-.08,-.12),(.12,.17,.19),dark,bevel=.008)
        block("Magazine latch",(.071,-.08,-.12),(.02,.065,.06),red,"Secondary")
        bind(tube("Rotor hub",(0,-.17,.025),(0,-.44,.025),((.025,.025),(.025,.025)),dark,parts),"Mechanism")
        for i in range(4):
            angle=i*math.pi/2
            barrel(f"Nail barrel {i}",.04*math.cos(angle),-.17,-.46,.025+.04*math.sin(angle),.016,steel,"Mechanism")
        for i in range(5):
            block(f"Cooling vent {i}",(.079,-.12+i*.045,.04),(.006,.021,.052),black,bevel=.001)
        block("Carry rail",(0,-.02,.13),(.04,.20,.02),dark)
        block("Rail mount front",(0,-.10,.105),(.04,.025,.06),dark)
        block("Rail mount rear",(0,.07,.105),(.04,.025,.06),dark)
        block("Pressure gauge",(-.086,.04,.035),(.015,.07,.07),steel)
    elif name == "railgun":
        block("Capacitor housing",(0,.005,.018),(.13,.36,.14),dark,bevel=.01)
        for x in (-.055,.055):
            block("Accelerator rail "+str(x),(x,-.43,.025),(.034,.65,.075),steel,bevel=.006)
            block("Rail inset "+str(x),(x,-.43,.068),(.018,.56,.008),dark,bevel=.001)
        for i in range(5):
            y=-.22-i*.10
            block(f"Coil cage {i+1}",(0,y,.025),(.145,.028,.10),dark)
            block(f"Charged coil {i+1}",(0,y,.025),(.07,.04,.048),energy,f"Coil{i+1}",.003)
        block("Muzzle bridge",(0,-.755,.025),(.15,.045,.11),dark)
        block("Muzzle aperture",(0,-.78,.025),(.07,.006,.046),energy)
        barrel("Scope",0,.10,-.10,.145,.031,dark,"Secondary")
        block("Scope mount",(0,0,.10),(.04,.09,.035),steel)
        block("Capacitor end",(0,.20,.025),(.105,.055,.105),red)
        rivets(.069,[-.10,.09],.045)
    else:
        barrel("Launcher tube",0,.30,-.48,.025,.093,olive)
        barrel("Muzzle collar",0,-.41,-.55,.025,.112,dark)
        barrel("Exhaust collar",0,.35,.23,.025,.103,dark)
        for y in (-.15,.15):
            barrel("Tube band "+str(y),0,y+.015,y-.015,.025,.098,red)
        block("Shoulder rest",(0,.21,-.09),(.13,.23,.06),dark,bevel=.008)
        block("Hold actuator",(.113,-.025,.095),(.035,.13,.04),steel,"Secondary")
        block("Hold indicator",(.132,-.025,.12),(.01,.055,.018),energy,"Secondary",.001)
        bind(tube("Rocket nose",(0,-.47,.025),(0,-.63,.025),((.062,.062),(.006,.006)),red,parts),"Projectile")
        block("Folding sight",(0,-.10,.15),(.055,.025,.11),steel)
        block("Sight notch",(0,-.115,.175),(.025,.006,.045),black)

    for angle in (0,math.pi/3,2*math.pi/3):
        flare=box("Muzzle flash vane",(0,-muzzle-.06,.025),(.15,.15,.012),flash,parts)
        flare.rotation_euler.y=angle
        bind(flare,"MuzzleFlash")
    for label,position in {"socket_grip": (0,.02+grip_offset,-.08),"socket_support": (0,-.32,-.04),
                           "socket_muzzle": (0,-muzzle,.025)}.items():
        obj=bpy.data.objects.new(label,None)
        guides.objects.link(obj)
        obj.empty_display_type="ARROWS"
        obj.empty_display_size=.04
        obj.parent=rig
        obj.parent_type="BONE"
        obj.parent_bone="Root"
        # Bone parenting is relative to the tail.
        obj.location=(position[0],position[1]-.06,position[2])
        obj.hide_render=True
    rig["coordinates"]="Meters; Z up; -Y forward; grip near origin. Weapon-only rig; socket empties locate hands and muzzle."
    clips=animate(rig,name,wait)
    scene=bpy.context.scene
    scene.render.fps=60
    scene["asset_notes"]="Original Ashfall weapon source. Play the timeline for the clip reel. Each named action is also available in the Action Editor; mute the Preview reel NLA track when editing an action."
    scene["runtime_status"]="Blender source only: the game currently draws procedural weapons and does not import these animation actions."
    studio(collection("Preview studio"),distance=2,center=(0,-.15,0),ortho=1.25,resolution=(900,650))
    scene.camera.location=(1.2,-1.3,.8)
    from mathutils import Vector
    scene.camera.rotation_euler=(Vector((0,-.15,0))-scene.camera.location).to_track_quat("-Z","Y").to_euler()
    viewport((0,-.18,0),1.5)
    bpy.ops.object.select_all(action="DESELECT")
    rig.select_set(True)
    bpy.context.view_layer.objects.active=rig
    scene.frame_set(1)
    output=ROOT/"models/weapons"/(name+".blend")
    save(output)
    (output.with_suffix(".json")).write_text(json.dumps({"weapon":name,"fps":60,"units":"meters",
        "forward":"-Y","up":"Z","primary_cooldown_seconds":wait,"clips":clips,
        "runtime_imported":False},indent=2)+"\n")
    if render_preview: render(output.with_suffix(".png"))
    print(f"Created {output}: {len(clips)} animation actions")


def animate(rig,name,wait):
    data=rig.animation_data_create()
    scene=bpy.context.scene
    durations={"idle":121,"equip":31,"fire":max(5,round(wait*60)+1),
               "alt_fire":85 if name=="shotgun" else 121 if name=="nailgun" else 61,
               "recover":max(19,round(wait*60)+1)}
    actions=[]
    for clip,end in durations.items():
        action=bpy.data.actions.new(name+"."+clip)
        action.use_fake_user=True
        data.action=action
        for bone in rig.pose.bones:
            bone.rotation_mode="XYZ"
            bone.location=(0,0,0)
            bone.rotation_euler=(0,0,0)
            hidden=bone.name=="MuzzleFlash" or (bone.name=="Projectile" and name!="rocket-launcher")
            bone.scale=(.001,.001,.001) if hidden else (1,1,1)
            for frame in (1,end):
                for channel in ("location","rotation_euler","scale"):
                    bone.keyframe_insert(channel,frame=frame,group=bone.name)

        def key(bone,channel,values):
            obj=rig.pose.bones[bone]
            for frame,value in values:
                setattr(obj,channel,value)
                obj.keyframe_insert(channel,frame=frame,group=bone)

        if clip=="idle":
            key("Root","location",[(1,(0,0,0)),(31,(0,0,.004)),(61,(0,0,0)),(91,(0,0,-.004)),(121,(0,0,0))])
            key("Root","rotation_euler",[(1,(0,0,0)),(61,(0,.012,.008)),(121,(0,0,0))])
        elif clip=="equip":
            key("Root","location",[(1,(.07,.15,-.27)),(21,(0,-.015,.012)),(31,(0,0,0))])
            key("Root","rotation_euler",[(1,(-.5,.3,.2)),(21,(.025,0,0)),(31,(0,0,0))])
        elif clip in {"fire","recover"}:
            peak=min(4,end-2)
            kick={"revolver":.15,"shotgun":.23,"nailgun":.035,"railgun":.20,"rocket-launcher":.18}[name]
            if clip=="fire":
                key("Root","location",[(1,(0,0,0)),(peak,(0,kick*.4,kick*.12)),(end,(0,0,0))])
                key("Root","rotation_euler",[(1,(0,0,0)),(peak,(-kick,0,0)),(end,(0,0,0))])
                key("Trigger","rotation_euler",[(1,(0,0,0)),(peak,(-.3,0,0)),(end,(0,0,0))])
                key("MuzzleFlash","scale",[(1,(.001,)*3),(2,(1,)*3),(min(4,end),(.001,)*3)])
            if name in {"revolver","nailgun"}:
                key("Mechanism","rotation_euler",[(1,(0,0,0)),(end,(0,math.pi/3 if name=="revolver" else math.pi/2,0))])
                if name=="revolver": key("Secondary","rotation_euler",[(1,(0,0,0)),(end//2,(.4,0,0)),(end,(0,0,0))])
            elif name=="shotgun":
                key("Mechanism","location",[(1,(0,0,0)),(end//3,(0,.12,0)),(end*2//3,(0,.12,0)),(end,(0,0,0))])
            elif name=="railgun":
                for i in range(5):
                    key(f"Coil{i+1}","scale",[(1,(1,)*3),(3,(.001,)*3),
                        (int(end*(i+1)/5)-3,(.001,)*3),(int(end*(i+1)/5),(1,)*3)])
            else:
                key("Projectile","location",[(1,(0,0,0)),(5,(0,-.8,0)),(6,(0,.5,0)),(end-8,(0,.5,0)),(end,(0,0,0))])
                key("Projectile","scale",[(1,(1,)*3),(4,(1,)*3),(5,(.001,)*3),(end-9,(.001,)*3),(end-8,(1,)*3)])
        else:
            if name in {"revolver","shotgun"}:
                key("Projectile","scale",[(1,(.001,)*3),(3,(1,)*3),(28,(1,)*3),(29,(.001,)*3),(end,(.001,)*3)])
                key("Projectile","location",[(1,(0,0,0)),(15,(0,-.35,.40)),(28,(0,-.70,.05)),(end,(0,0,0))])
                key("Projectile","rotation_euler",[(1,(0,0,0)),(28,(math.tau*2,0,0)),(end,(math.tau*2,0,0))])
                key("Root","rotation_euler",[(1,(0,0,0)),(9,(-.12,0,.10)),(35,(0,0,0)),(end,(0,0,0))])
                if name=="shotgun": key("Secondary","rotation_euler",[(1,(0,0,0)),(12,(0,0,.55)),(40,(0,0,0))])
            elif name=="nailgun":
                key("Mechanism","rotation_euler",[(1,(0,0,0)),(30,(0,math.tau*3,0)),(end,(0,math.tau*4,0))])
                key("Root","rotation_euler",[(1,(0,0,0)),(8,(-.12,0,0)),(35,(-.08,0,0)),(end,(0,0,0))])
                key("Secondary","location",[(1,(0,0,0)),(9,(.025,0,0)),(40,(0,0,0))])
                key("MuzzleFlash","scale",[(1,(.001,)*3),(3,(1.4,)*3),(8,(.001,)*3)])
            elif name=="railgun":
                key("Root","location",[(1,(0,0,0)),(15,(-.16,.10,.08)),(45,(-.16,.10,.08)),(end,(0,0,0))])
            else:
                key("Secondary","rotation_euler",[(1,(0,0,0)),(12,(0,-.6,0)),(45,(0,-.6,0)),(end,(0,0,0))])
        # Linear rotation preserves continuous barrel motion and avoids spline overshoot.
        for layer in action.layers:
            for strip in layer.strips:
                for bag in strip.channelbags:
                    for curve in bag.fcurves:
                        for point in curve.keyframe_points:
                            point.interpolation="LINEAR"
        action.asset_mark()
        action.asset_data.description=f"{name}: {clip.replace('_',' ')} at 60 fps; weapon mechanism animation"
        actions.append((clip,action,end))
    data.action=None
    track=data.nla_tracks.new()
    track.name="Preview reel · mute to edit individual actions"
    cursor=1
    result={}
    for clip,action,end in actions:
        strip=track.strips.new(clip,cursor,action)
        strip.action_slot=action.slots[0]
        strip.extrapolation="NOTHING"
        scene.timeline_markers.new(clip.upper(),frame=cursor)
        result[clip]={"action":action.name,"frames":[1,end],"preview_frames":[cursor,cursor+end-1]}
        cursor+=end+12
    scene.frame_start,scene.frame_end=1,cursor-13
    return result


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--force",action="store_true",help="Replace generated sources, including manual edits")
    parser.add_argument("--render",action="store_true")
    parser.add_argument("--only",choices=list(WEAPONS))
    args=parser.parse_args(sys.argv[sys.argv.index("--")+1:] if "--" in sys.argv else [])
    names=[args.only] if args.only else list(WEAPONS)
    for name in names:
        output=ROOT/"models/weapons"/(name+".blend")
        if output.exists() and not args.force:
            raise SystemExit(f"Preserving {output}; pass --force to rebuild it")
    for name in names: build(name,args.render)


if __name__=="__main__":
    main()
