# Editable Ashfall weapons

Original low-poly Blender sources, with packed palette textures and separate mechanical parts. These files contain no licensed character geometry. Open in Blender 5.2 or newer.

| Source | Preview | Firing / recovery motion | Secondary action |
| --- | --- | --- | --- |
| [Revolver](revolver.blend) | [Image](revolver.png) | Recoil, trigger, six-chamber cylinder and hammer | Coin toss |
| [Shotgun](shotgun.blend) | [Image](shotgun.png) | Recoil, trigger and pump rack | Explosive lob and breech latch |
| [Nailgun](nailgun.blend) | [Image](nailgun.png) | Recoil and rotating four-barrel cluster | Burst, spin-down and feed latch |
| [Railgun](railgun.blend) | [Image](railgun.png) | Recoil and five coils recovering over six seconds | Raise into scoped position |
| [Rocket launcher](rocket-launcher.blend) | [Image](rocket-launcher.png) | Recoil, launch and replacement rocket | Rocket-hold actuator |

Each file has five named actions: `<weapon>.idle`, `.equip`, `.fire`, `.alt_fire`, and `.recover`. Actions are marked as assets and retained with fake users. The labeled NLA preview reel plays them in sequence; press Space in the timeline. Its markers identify each clip. The adjacent JSON file records action names, local frame ranges, preview frame ranges, and cooldown timing. All clips use 60 fps. Primary fire clips include the recovery interval; the separate recovery clip is available for editing/reuse, rather than an extra delay to append after firing.

To edit one clip, select the weapon armature, mute its **Preview reel** NLA track, and choose the action in the Action Editor. The root moves the whole weapon. Other bones drive the trigger and moving mechanisms. These are weapon-only animations; they do not include a character's hands or full-body firing poses. Coin/charge/rocket motion is a visual preview, not a gameplay projectile simulation. The game has resource-based ammunition and automatic cooldowns, so these assets use recovery animations rather than inventing a manual reload mechanic.

Coordinates are meters, Z up, -Y forward. Named empties locate `socket_grip`, `socket_support`, and `socket_muzzle`. For the runtime's held-tool coordinates, convert Blender `(x, y, z)` to `(x, z, y)`, including the handedness change in normals/winding. Do not use the character exporter's different axis mapping for weapons.

The game currently uses procedural weapon meshes and animation in `src/renderer.cpp`. It does **not** read these `.blend` files or actions. The character exporter skips this directory. A weapon mesh/clip export and runtime loader are still needed to use these exact assets in gameplay.

From the repository root:

```sh
ALSOFT_DRIVERS=null blender -b -noaudio --factory-startup --disable-autoexec --python-exit-code 1 \
    --python tools/create_weapon_models.py -- --render
```

The builder preserves existing sources by default. `--only shotgun` builds one weapon; `--force` deliberately replaces generated files and any manual edits. `tools/blender_assets.py` supplies the shared modeling helpers. `tools/validate_blender_assets.py` reopens the saved sources, checks skinning and packed images, samples the actions, and checks that NLA playback matches them.
