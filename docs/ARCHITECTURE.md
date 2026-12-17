# Architecture

Ashfall's first milestone is a local, playable voxel world: explore, excavate, collect materials, build a shelter, and reopen the same save. The larger persistent multiplayer sandbox remains the direction for later milestones. The current code deliberately has no empty multiplayer, machinery, or faction subsystems.

## Engine decision

The two practical directions were assessed before choosing this prototype's structure. This is an architectural comparison, not a benchmark of competing engines.

| Direction | What it provides | Cost and uncertainty for this project |
| --- | --- | --- |
| Existing C++ game engine | Editor workflows, asset import, scene management, audio, animation, physics integration, and mature debugging tools | Its graphics baseline must be verified on the target laptop. A large editable voxel world still needs specialized generation, meshing, persistence, interest management, and simulation scheduling. Adapting engine scene or entity abstractions to many chunks can require substantial integration work. |
| Small custom C++ voxel runtime using established libraries | Direct control over chunk layout, streaming priorities, draw submission, compatibility, and memory use | The project owns its renderer, world tools, gameplay integration, profiling, and future editor workflow. Advanced physics, animation, audio, and networking are additional engineering work rather than inherited capabilities. |

The chosen direction is a small custom runtime built around existing libraries. It gives this milestone a narrow rendering surface and measurable chunk costs. It does not assume that writing every supporting system from scratch is beneficial: GLFW, GLEW, GLM, and SQLite already handle platform input, OpenGL entry points, math, and transactional storage. Jolt, an ECS library, a networking transport, Lua, and an audio library should be evaluated when their corresponding playable milestones need them.

There is no Vulkan backend. The client requests an OpenGL 3.3 core context, then tries a 3.1 context if creation fails. The renderer uses GLSL 1.40 and features available to that fallback. Hardware and driver details, build instructions, and launch settings are in the [README](../README.md).

## Modules and ownership

| Location | Responsibility |
| --- | --- |
| `include/ashfall/types.hpp` | Block IDs, material properties, chunk/voxel coordinates, voxel storage, mesh format, inventory, persisted player state |
| `src/terrain.cpp` | Deterministic terrain, tree, cave, and ore generation; block definitions |
| `src/mesh.cpp` | Hidden-face removal and material-aware greedy meshing |
| `src/world.cpp` | Resident columns, streaming jobs, edit overlays, revision tracking, mesh delivery |
| `src/persistence.cpp` | SQLite schema, validation, sparse terrain deltas, atomic checkpoints |
| `src/player.cpp` | Collision, movement, ray traversal, timed mining, placement, two crafting recipes |
| `src/creatures.cpp` | Creature spawning and behavior, projectiles, combat, particles |
| `src/renderer.cpp` | GPU resources, textures, fog and daylight, frustum culling, selection outline, HUD |
| `src/config.cpp`, `config/t420.cfg` | Validated runtime configuration and conservative laptop settings |
| `src/main.cpp` | Window and input lifecycle, fixed-step scheduling, session reload, save controls, rendered benchmark |
| `tests/` | Core behavior regressions and the optional renderer smoke test |
| `tools/benchmark.cpp` | Reproducible generation/meshing measurements independent of graphics |

`ashfall_core` depends on GLM, SQLite, and the C++ thread library; it does not depend on a window or graphics context. `ashfall_render` adds OpenGL and GLEW. The `ashfall` executable adds GLFW. A graphics-free core build is useful for tests and CPU profiling, but it is **not a dedicated server**.

The local player is a concrete class with a small persisted state. Creatures, projectiles, and particles are small bounded vectors owned by one `Creatures` object, so no ECS framework is present. Add one when many creature types, dropped items, machines, or replicated actors create real iteration and lifetime requirements. Stable saved IDs must remain independent of ECS implementation details.

## World representation

The current chunk is a vertical column of **16 × 96 × 16** voxels. It has a one-voxel halo on every side, giving a stored array of **18 × 98 × 18 = 31,752 bytes**. Each block ID occupies one byte. This fixed height keeps indexing, job sizes, and initial memory use simple; independently streamable vertical sections are a future change for deeper worlds.

Horizontal voxel coordinates are signed integers within `[-8,000,000, 8,000,000)`. The available coordinate range is not a claim that the whole world is resident or pre-generated. Only nearby columns are loaded. Negative-coordinate division is explicitly floored, preventing seams and wrong chunk ownership west or north of the origin. Y=0 is an unmineable bedrock floor; editable cells are Y=1 through Y=95.

Generation uses the saved seed, hashed value noise, height and surface caches, a coarse cave field, clustered ore, and deterministic tree candidates. Neighboring columns independently generate the same halo. Tree placement includes roots outside the current column when their crowns can cross its edge. The first environment set contains grassy hills, dry sandy regions, trees, rockier high terrain, and underground cavities; it does not yet implement the full biome, river, ocean, weather, or landmark catalog.

Player position and collision math use double precision. GPU vertices remain chunk-local. The renderer subtracts an origin near the camera before converting world positions to floats. This avoids sending large absolute coordinates through the vertex pipeline.

## Streaming and concurrency

The main thread owns gameplay mutations, the world map, SQLite access, GLFW, and every OpenGL call. Worker threads only generate terrain and mesh immutable snapshots. There is no shared OpenGL context or background GPU upload.

The spawn column loads synchronously so the player has collision immediately. Other columns are scheduled nearest-first. Edited resident columns have priority over distant new terrain. Default settings request a radius of four columns: 81 active columns, with a one-column retention band to reduce boundary churn. At most 121 columns fit within that retention square; the block-array payload alone is approximately 2.45–3.66 MiB for those counts, before snapshots, meshes, maps, and allocator overhead.

The outstanding job count is limited to `2 * workers + 2`. The main thread accepts at most two completed jobs per update. These are limits on work items, not guaranteed millisecond budgets: a heavily excavated column can produce much more mesh data than untouched terrain. Workers propagate errors to the main thread, and shutdown joins all workers.

Each column has a revision and each job has a ticket. Results belonging to unloaded or superseded columns are discarded. If an edit touches data still used by a worker, the main thread clones the voxel snapshot before changing it. Border edits also modify resident neighbor halos and invalidate their meshes. Pending edits survive unloading and are applied again after regeneration, even before an explicit save.

Unloaded columns act as collision barriers and cannot be targeted for mining. This may temporarily stop travel at a loading boundary, but prevents falling into ungenerated terrain.

## Rendering

Only faces next to air are emitted. Coplanar faces with the same material merge into larger rectangles, independently for all six orientations. A vertex is eight bytes: local XYZ, material ID, face direction, directional shade, and two reserved bytes. Indices are 32-bit. The mesher's regression tests check material boundaries, halo occlusion, complete-column merging, and outward winding.

Each resident mesh uses a vertex buffer, index buffer, and vertex array. Draws are culled against the view frustum and sorted roughly front to back. Back-face culling and the depth buffer reject additional work. This is **not** occlusion-query culling or a hierarchical occlusion system; no terrain LOD exists yet.

Materials use small generated pixel textures in a texture array. The scene renders to a framebuffer below window resolution, while the HUD stays at window resolution. The default 1280 × 720 window with a 0.5 render scale shades a 640 × 360 scene. Day/night changes global daylight and sky color; terrain fog uses the same gradient as the sky, so distant columns dissolve into it. See [ART_DIRECTION.md](ART_DIRECTION.md) for the retro presentation pass and its settings. Face-direction shading adds shape at low cost. There are no dynamic shadows, propagated voxel light, emissive lights, or ambient-occlusion calculations. Glass is an opaque patterned building material in this milestone, not a transparent render pass.

## Simulation and interactions

Movement uses a 120 Hz fixed step with bounded catch-up. A player AABB resolves against solid voxel cells; large movement is subdivided to limit tunneling. Jumping, sprinting, gravity, walls, floors, ceilings, and unloaded-column barriers share this collision path. There is no general rigid-body engine or structural collapse.

Creatures run in the same fixed step. At most six exist, 14–26 blocks from the player when they appear: on the surface at night, or more than four blocks below natural ground at any time. They steer directly at the player and hop single blocks; there is no pathfinding. Daylight destroys surface creatures. They are not saved, so a reload starts with none.

A voxel DDA ray selects blocks within five units. Mining validates the current target and accumulates material-dependent time; completion removes the block and grants its drop. Placement validates adjacency, available material, editable coordinates, empty space, and player overlap before consuming an inventory item. Recipes check availability and count overflow before changing inventories. These checks support reliable local interactions; they are not a multiplayer security boundary.

The inventory contains block counts and a nine-slot hotbar. Current recipes are one log to four planks, and two sand plus one ore to one patterned glass block. These recipes and material definitions are compiled C++ data. A registry and data-driven recipe format belong to the next gameplay phase; the current build does not claim modding support.

## Persistence and world history

SQLite stores the schema version, terrain-generator version, seed, sparse voxel overrides, one player, inventory, selected slot, camera orientation, and day time. Repeated changes to one voxel overwrite its latest value. Untouched terrain is reconstructed from the generator, so exploration alone does not require storing complete columns. This is sparse storage, **not compressed region-file storage**.

Terrain edits, player state, and inventory commit in one transaction. The database uses write-ahead logging and `synchronous=FULL`. Pending edits are cleared only after commit succeeds. Manual saves, periodic autosaves, and normal exit create checkpoints. Reload deliberately discards changes since the last successful checkpoint. On an unexpected termination, only committed progress is durable; world simulation does not advance while the program is closed.

Save operations and delta reads currently run on the main thread. A large edit batch or slow disk can therefore stall a frame. Before construction volume grows substantially, measure these stalls, then introduce a storage worker with ordered checkpoint acknowledgements and bounded staging memory. Moving SQLite calls to another thread without preserving inventory/terrain transaction ordering would introduce duplication or loss risks.

Schema version and generator version are checked before normal writes. An incompatible version is rejected rather than silently reinterpreting a player's world. Existing saves retain their original seed even when configuration requests a different one. Schema 1 worlds upgrade automatically to schema 2, which added player health: an untouched copy is written beside the save as `<save>.v1-backup`, then the change commits in one transaction. Older builds reject schema 2 saves, so keep that copy if you need to go back. **There is no generator migration yet.** The current save contains one local player and has not been validated for years of unattended operation.

The long-term no-mandatory-wipe goal requires explicit compatibility work:

- Preserve old generator implementations or materialize untouched regions before changing their generation rules. Bump generator versions whenever generated terrain semantics change.
- Treat block IDs as persistent identifiers; do not reorder or reuse them when new materials arrive.
- Add transactional, backed-up schema migrations with reopen and rollback tests before shipping changed schemas.
- Evaluate palette/RLE plus general-purpose compression in region files when edit density makes per-voxel rows inefficient. Coordinate region manifests and database transactions so recovery can identify the last complete checkpoint.
- Add tested backups, restore verification, corruption detection, administration, and durability/load testing before claiming long-lived public worlds.

These are required future capabilities, not promises that the present format already handles every expansion without conversion.

## Performance policy

60 FPS corresponds to a 16.67 ms frame. The objective is to stay below that threshold on the intended laptop settings, including streaming and interaction; no frame rate is guaranteed from source-level optimizations alone. Hardware rendering measurements are required. CPU terrain results and a software-renderer smoke test cannot establish laptop GPU performance.

Initial profiling budgets are provisional: approximately 1 ms for input/local simulation, 3 ms for render preparation and submission, and 2 ms for accepting streamed meshes. A GPU scene cost below approximately 10 ms leaves some headroom for UI, presentation, and workload variation. CPU and GPU work can overlap, so these are diagnostic thresholds rather than additive guarantees. Save latency must be measured separately and then reduced if it interrupts play.

Use the built-in frame-time statistics and rendered benchmark for GPU-facing changes, and `ashfall_bench` for generation or meshing changes. Record the renderer/driver, resolution, render scale, view radius, world seed, build type, and warmup. Inspect p95 frame time while moving and editing; a high stationary mean FPS can hide loading stalls. The main known growth risks are synchronous saves, whole-column rebuilding, pathological exposed-face counts, excessive mesh uploads, and increasing draw count with view radius.

## Multiplayer evolution

Networking is intentionally absent from this milestone. The next architecture boundary is an explicit command layer around simulation changes. A future server must validate movement, mining duration and reach, recipes, inventory changes, placement, permissions, and combat using its own world state. Clients send intentions and receive authoritative revisions; they must not submit trusted inventory totals or terrain outcomes.

The dedicated server can reuse the graphics-free world and persistence modules, after separating player identity and simulation scheduling from the current local session. Add bounded command queues, per-client interest sets, revisioned chunk snapshots/deltas, reconnect recovery, and rate limits. Predicted local movement must reconcile with server results; remote actors need interpolation. A networking library should provide transport and packet primitives rather than replace these authority rules.

Later machinery should use scheduled simulation for active regions and explicit catch-up rules for inactive ones. Persistent ownership, machines, inventories, and economic transfers need stable IDs and atomic operations. Those requirements should be proven with small functional server scenarios before increasing population, world complexity, or simulation scope.
