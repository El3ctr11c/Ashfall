# Art direction

The visual target is inspired by ULTRAKILL: chunky low-resolution 3D, crushed color, harsh light, and a red-on-black palette. All assets are original; no ULTRAKILL models, textures, or logos are used.

## Implemented

| Element | Where | Notes |
| --- | --- | --- |
| Low-resolution scene | `render_scale` in the config | 0.5 gives even 2×2 pixels. Values such as 0.75 produce uneven pixel sizes. |
| Color reduction | `color_levels` | Levels per channel; lower is harsher, 0 disables it. |
| Ordered dithering | `dither` | 4×4 Bayer pattern locked to scene pixels. |
| Hard lighting | `WorldFragment` in `src/renderer.cpp` | Warm key light against cold shadow, derived from face direction. |
| Burning sky | `SkyFragment` | Gradient, sun, and thresholded smoke. Terrain fog shares the gradient. |
| Grimy tiles | `tilePixels()` | Generated 16×16 textures. Base colors are in the `Blocks` table in `src/terrain.cpp`. |

Terrain has no PS1-style vertex wobble. Greedy meshing creates T-junctions where large quads meet smaller ones, and snapping those vertices would open visible cracks. The effect suits closed character meshes and belongs in the model shader when one exists.

## Character models (not implemented yet)

The game has no model loader, skinning, or animation. The plan is to keep `.blend` files as sources and export them to glTF binary (`.glb`), which carries the mesh, skeleton, clips, and textures together.

Starting guidelines for models, to be revised against the first real file:

- **Scale:** 1 Blender unit = 1 block. The player is 1.8 units tall. Apply scale and rotation before export.
- **Orientation:** Z up, facing -Y in Blender, with the origin on the floor between the feet.
- **Geometry:** roughly 500–2,000 triangles, with strong silhouettes and visible facets.
- **Textures:** one 64×64 to 256×256 image per character, painted with hard pixels. Bake any procedural materials, because shader node setups do not export.
- **Rig:** one armature, at most 4 bone influences per vertex, and ideally 40 bones or fewer.
- **Animation:** one named action per clip, such as `idle`, `walk`, `attack`, and `death`.
