# Art direction

Two references guide the look. ULTRAKILL inspires the rendering: chunky low-resolution 3D, crushed color, harsh light, and a red-on-black palette. Astroneer inspires the land: smooth, faceted, colorful ground that can be reshaped anywhere. Nothing from either game is used. Character models are supplied locally and are not part of this repository; everything else is original.

## Implemented

| Element | Where | Notes |
| --- | --- | --- |
| Low-resolution scene | `render_scale` in the config | 0.5 gives even 2×2 pixels. Values such as 0.75 produce uneven pixel sizes. |
| Color reduction | `color_levels` | Levels per channel; lower is harsher, 0 disables it. |
| Ordered dithering | `dither` | 4×4 Bayer pattern locked to scene pixels. |
| Hard lighting | `shadeSurface` in `src/renderer.cpp` | Warm key light against cold shadow on flat facets; caves go dark. |
| Burning sky | `SkyFragment` | Gradient, sun, and thresholded smoke. Terrain fog shares the gradient. |
| Grimy ground | `tilePixels()` | Generated 16×16 textures. Colors are in the `Materials` table in `src/terrain.cpp`; rock shows sediment bands. |
| Scenery and held tool | `ModelBuilder` | Tapered boxes built in code. |

Everything uses PS1-style vertex wobble, snapping to whole scene pixels. Terrain can now do this too, because its surface has no gaps for the effect to open.

## Character models

**Player:** neto and rn-miku, exported with `tools/export_characters.sh` and animated in code. See [ARCHITECTURE.md](ARCHITECTURE.md). Their lighting is biased toward the key light so painted faces stay readable.

**Armored Neto:** the local `neto-armored` variant follows the supplied helmet-free reference: exposed original hair, a low olive scarf, a curved breastplate, domed shoulders with overlapping lames, leather baldric and belt, gauntlets, tassets, and leg armor. Separate armor and clothing pieces follow the original deform bones. Face and hair retain the source textures; clothing becomes a charcoal underlayer. Warm dark steel, edge highlights, cloth, leather, and rivets share one packed palette image. Build it with `tools/create_armored_neto.py`; the licensed source and derivative remain local.

**Weapon sources:** [five editable Blender models](../models/weapons/README.md), 1,016–1,388 triangles each, follow the current gun silhouettes and colors. Mechanism bones animate the cylinder, pump, spinning barrels, charging coils, and launcher actuator. Each has five actions at 60 fps and a preview reel. The runtime still uses `ModelBuilder::gun`; importing these meshes/actions is a separate engine task.

**Creatures:** the Husk and Ember are still placeholders built from tapered boxes in `ModelBuilder::creature`. Collision sizes are in `info(CreatureKind)` in `src/creatures.cpp`: the Husk is 0.7 wide and 1.9 tall, the Ember 0.8 by 0.8.

What the exporter expects from a model:

- **Orientation:** Z up, facing -Y in Blender, standing at the origin.
- **Rig:** Rigify deform bones (`DEF-*`). New bone names need a line in `RULES`.
- **Geometry:** about 500–3,000 triangles, with visible facets.
- **Textures:** the first image in each material, up to 256×256, with hard cut-out transparency. Shader node effects are ignored.

Not supported by the runtime yet: authored animation clips, changing facial expressions, finger poses, and alternative textures. Weapon clips can be edited and played in Blender.
