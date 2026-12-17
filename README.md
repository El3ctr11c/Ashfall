# Ashfall

A persistent survival game in C++20 and OpenGL where all of the ground can be dug, raised, and blown apart. The rendering is inspired by ULTRAKILL and the terrain by Astroneer.

## Build

You need CMake 3.20+, a C++20 compiler, GLFW 3.3+, GLEW, GLM, and SQLite. On Arch Linux:

```sh
sudo pacman -S --needed base-devel cmake glfw glew glm sqlite
```

```sh
cmake -S . -B build
cmake --build build -j
./build/ashfall
```

It finds `config/t420.cfg` and the character models from any folder, but `saves/` is created in the folder you start it from. The game needs OpenGL 3.1 or newer and is tuned for a ThinkPad T420 (Intel HD 3000).

## Controls

| Input | Action |
| --- | --- |
| WASD, mouse, Space, Shift | Move, look, jump, sprint |
| Q | Switch between tools and guns |
| 1–5, wheel | Pick a tool (raise ground, flatten, place beacon, throw charge, use medkit) or a gun |
| Left mouse | With a tool: dig, strike a creature in reach, or pack up a beacon. With a gun: fire |
| Right mouse | Use the selected tool, or the gun's second trick |
| F | Punch, or parry a close fireball |
| E | Search a wreck, scrap heap, machine, or crystal |
| Tab or I | Inventory and workbench; click or press a number to build, Q to switch between gear and guns |
| [ and ] | Brush size |
| R / G | Quickly build a beacon / a charge |
| V / C | Cycle far, close, and first-person view / change character |
| F1 / F3 | Toggle guide / performance details |
| F5 / F9 | Save / reload the last save |
| Esc, then Q | Pause, then save and quit |

## The world

People lived here once. What is left of them:

- **Ruined cities:** streets of broken buildings, towers, rubble, and burnt-out cars. Buildings have floors and ramps inside.
- **Burnt forests:** charred trees, shell craters, winding trenches with sandbags and wire, and concrete bunkers.
- **Lone ruins:** concrete towers and broken colonnades scattered through the wilderness.

Everything that is part of a ruin can be dug through or blown up.

| Build | Cost | Effect |
| --- | --- | --- |
| Beacon | 3 iron, 2 crystal | Light and respawn point |
| Charge | 2 iron, 1 crystal | Thrown explosive |
| Medkit | 2 scrap, 1 crystal | Restores 50 health |
| Drill motor (3 levels) | 6 scrap, 3 electronics, 2 iron | Digs 35% faster per level |
| Armor plate (3 levels) | 10 scrap, 4 iron | Blocks 15% of damage per level |
| Thrusters | 8 scrap, 6 electronics, 3 crystal | Jump again in midair |

Scrap comes from wrecks, scrap heaps, and rusted rubble. Electronics come mostly from machines inside ruins.

## Guns

You start with the revolver and build the rest. Each gun recovers on its own, so switching beats waiting. Killing something up close heals you.

| Gun | Cost | Left mouse | Right mouse |
| --- | --- | --- | --- |
| Revolver | Starting gun | Precise shot, double damage to the head. No ammunition needed | Toss a coin. Shoot it, and the shot doubles and finds a target |
| Shotgun | 8 scrap, 6 iron | Twelve pellets. Four shots per iron | Lob an explosive (1 iron) |
| Nailgun | 10 scrap, 3 electronics, 6 iron | Stream of nails. Twenty per iron | Wide burst (1 iron) |
| Railgun | 12 scrap, 8 electronics, 8 crystal | Pierces every creature in line and bores into the ground. Recharges in 6 seconds | Zoom |
| Rocket launcher | 14 scrap, 5 electronics, 10 iron | Explosive rocket (1 iron) | Hold to stop rockets in midair |

Shooting a rocket or a thrown charge sets it off early. A rocket at your own feet hurts a little and throws you into the air.

## Survival

- **Soil:** digging fills your soil supply, up to 500; raising ground spends it. Flatten keeps the height where you started, which makes floors and ramps.
- **Ore:** iron shows as orange seams in rock, and crystal grows in caves and occasionally on the surface.
- **Beacons:** they light their surroundings, and you respawn at the newest one.
- **Charges:** they blast a wide crater. Stand back.
- **Health:** it returns slowly after six seconds without damage. Falls over about 3.5 units hurt. You keep your items when you die.
- **Husk:** walks at you and swings. It raises its arms first, so step back or hit it to interrupt.
- **Ember:** hovers and throws fireballs, which also carve the ground. Parry one to send it where you are looking.
- **Night:** creatures appear on the surface after dark and burn at dawn. Deep caves are never safe.
- **Kills:** each gives one iron. Finishing a creature with a strike also heals you.

## Characters

The player is a rigged model seen from behind. Models are not in this repository, because their license forbids redistributing them. Put each one in `models/NAME/` with its `.blend` file, then export them (needs Blender):

```sh
./tools/export_characters.sh
```

This writes `assets/characters/NAME.char`. Choose one with `character = NAME` in the config, or press C while playing. Without any models, the game runs in first person.

The mouse orbits the camera, so you can look at your character from any side. The character faces where it walks, and turns to face the view when you dig, fight, or use a tool.

**Armored Neto:** `models/neto-armored/neto-armored.blend` is a separate local copy with dark medieval plate armor, exposed hair, an olive scarf, rounded shoulder plates, and leather straps. It uses the original rig, with textures packed into the file. Select the exported variant with C, or set `character = neto-armored`. The original `models/neto/neto.blend` is preserved. Like the original, this derivative stays out of Git.

To build the variant from your local Neto source:

```sh
ALSOFT_DRIVERS=null blender -b -noaudio --factory-startup --disable-autoexec --python-exit-code 1 \
    --python tools/create_armored_neto.py -- --render
./tools/export_characters.sh
```

The builder refuses to replace an existing variant unless you pass `--force`; rebuilding replaces manual edits. Armor is in its own collection, with each plate weighted to the rig. Switch the armature from Rest Position to Pose Position to use the original controls. Facial textures use a fixed neutral expression.

## Editable weapon models

The five original weapon sources and their animation clips are in [models/weapons](models/weapons/README.md). Each `.blend` contains separate editable parts, an armature, attachment sockets, packed textures, and a labeled animation preview timeline. Open a file and play the timeline to see idle, equip, fire, secondary fire, and recovery clips.

These are Blender source assets. The game still renders weapons and their motion in C++; it does not yet load these weapon meshes or animation clips. Armored Neto works through the existing character exporter.

```sh
# Generate missing weapon sources and still previews. Use --force only to rebuild.
ALSOFT_DRIVERS=null blender -b -noaudio --factory-startup --disable-autoexec --python-exit-code 1 \
    --python tools/create_weapon_models.py -- --render

# Check all five weapon rigs/clips and the local armored character.
ALSOFT_DRIVERS=null blender -b -noaudio --factory-startup --disable-autoexec --python-exit-code 1 \
    --python tools/validate_blender_assets.py
```

The null audio driver keeps background Blender independent of the desktop audio service. No Blender auto-execution is needed to build, export, or validate these assets.

## Configuration

Settings are in `config/t420.cfg`. Useful ones: `creatures = false` for peaceful digging, `render_scale`, `color_levels`, and `dither` for the retro look, and `view_radius` for distance. `./build/ashfall --help` lists the command-line options.

Worlds are saved to `saves/frontier.sqlite3`. Worlds from before the ruins were added are upgraded when opened: land you had already dug in stays as it was, ruins appear around it, and the original is kept beside the save as `.v3-backup`. Worlds from before the guns gain a revolver and leave a `.v4-backup`. Worlds from the earlier block-based version cannot be opened; the game refuses them without changing the file.

## Tests

```sh
ctest --test-dir build --output-on-failure
```

Add `-DASHFALL_GL_SMOKE_TEST=ON` when configuring to include an off-screen rendering test (needs EGL), or `-DASHFALL_SANITIZERS=ON` for memory and undefined-behavior checks.

## Documentation

[Architecture](docs/ARCHITECTURE.md) · [Roadmap](docs/ROADMAP.md) · [Art direction and model guidelines](docs/ART_DIRECTION.md)
