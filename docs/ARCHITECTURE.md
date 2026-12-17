# Architecture

Ashfall is a local, playable survival world with fully deformable terrain: explore, dig, collect ore, shape a shelter, fight, and reopen the same save. The larger persistent multiplayer sandbox remains the direction for later milestones. The current code deliberately has no empty multiplayer, machinery, or faction subsystems.

## Engine decision

The two practical directions were assessed before choosing this prototype's structure. This is an architectural comparison, not a benchmark of competing engines.

| Direction | What it provides | Cost and uncertainty for this project |
| --- | --- | --- |
| Existing C++ game engine | Editor workflows, asset import, scene management, audio, animation, physics integration, and mature debugging tools | Its graphics baseline must be verified on the target laptop. A large editable voxel world still needs specialized generation, meshing, persistence, interest management, and simulation scheduling. Adapting engine scene or entity abstractions to many chunks can require substantial integration work. |
| Small custom C++ terrain runtime using established libraries | Direct control over chunk layout, streaming priorities, draw submission, compatibility, and memory use | The project owns its renderer, world tools, gameplay integration, profiling, and future editor workflow. Advanced physics, animation, audio, and networking are additional engineering work rather than inherited capabilities. |

The chosen direction is a small custom runtime built around existing libraries. It gives this milestone a narrow rendering surface and measurable chunk costs. It does not assume that writing every supporting system from scratch is beneficial: GLFW, GLEW, GLM, and SQLite already handle platform input, OpenGL entry points, math, and transactional storage. Jolt, an ECS library, a networking transport, Lua, and an audio library should be evaluated when their corresponding playable milestones need them.

There is no Vulkan backend. The client requests an OpenGL 3.3 core context, then tries a 3.1 context if creation fails. The renderer uses GLSL 1.40 and features available to that fallback. Hardware and driver details, build instructions, and launch settings are in the [README](../README.md).

## Modules and ownership

| Location | Responsibility |
| --- | --- |
| `include/ashfall/types.hpp` | Materials, items, terrain samples, columns, mesh format, props, persisted player state |
| `src/terrain.cpp` | Deterministic landscape, caves, ore, and scenery |
| `src/ruins.cpp`, `src/noise.hpp` | Placement and shapes of ruins; generator noise |
| `src/items.cpp` | Item limits, recipes, loot |
| `src/weapons.cpp` | Gun costs, cooldowns, and firing |
| `src/mesh.cpp` | Smooth surface extraction (naive surface nets) and cave darkness |
| `src/world.cpp` | Streaming, sculpting, edit tracking, field sampling, ray casts, capsule collision |
| `src/persistence.cpp` | SQLite schema, validation, changed columns, atomic checkpoints |
| `src/player.cpp` | Movement, health, terrain tools, crafting, beacons |
| `src/creatures.cpp` | Creature spawning and behavior, projectiles, explosions, particles |
| `src/character.cpp` | Character files, animation, third-person camera |
| `src/renderer.cpp` | GPU resources, lighting, distant landscape, placeholder models, HUD |
| `src/config.cpp`, `config/t420.cfg` | Validated runtime configuration and laptop settings |
| `src/main.cpp` | Window and input, fixed-step scheduling, session reload, rendered benchmark |
| `tools/export_character.py` | Blender to `.char` exporter |
| `tests/`, `tools/benchmark.cpp` | Regression tests, renderer smoke test, CPU terrain timings |

`ashfall_core` depends on GLM, SQLite, and threads, and never on a window or graphics context. `ashfall_render` adds OpenGL and GLEW. The `ashfall` executable adds GLFW. Creatures, projectiles, and particles are small bounded vectors owned by one object; there is no ECS.

## Terrain as a density field

The world is not made of blocks. It is a grid of samples one unit apart, and each stores two bytes: a density and a material. Density approximates the distance to the surface, positive inside the ground and negative in air, clamped at about three units. The visible surface is where the interpolated density crosses zero, so ground can slope and curve at any angle.

A column is 16 × 96 × 16 samples plus a one-sample halo, 63 KB in total. The halo means one column is enough to mesh, or to look up the field, at any point it owns. Neighbors generate identical halos, and every edit updates all halos that contain it.

**Meshing.** Surface nets place one vertex in each cell the surface crosses and one quad across each crossed edge. Each edge belongs to one column, so columns join exactly; a test checks that no edge is left open across 49 generated columns. Vertices take eight bytes. Each stores how deeply it lies below covering ground, which darkens caves.

**Sculpting.** `World::sculpt` applies a `Brush`. Digging and raising move the field toward a carved or filled sphere, and Flatten moves it toward a plane. Held tools limit the change per call, and explosions apply it at once. Rock and ore resist more. Volume is accounted for: digging returns soil, raising spends it, and refilled ground is always soil so ore cannot be duplicated. Bedrock at the bottom cannot be dug.

**Collision.** Bodies are capsules tested as three spheres against the field. Density divided by its gradient estimates the distance to the surface. Walkable slopes push the body straight up, so nothing slides while standing; steeper ones push outward. Columns that have not loaded act as walls.

**Scenery.** Trees, spires, rocks, and crystals are derived from the seed. A prop exists until any sample around its base has been edited, so removing one needs no separate record, and refilling the hole does not bring it back.

**Ruins.** Buildings, towers, columns, mounds, and bunkers are written into the same density field, so collision, digging, explosions, meshing, and saving need no special cases. `Terrain::ruins` lists every ruin that reaches an area, and `Ruin::shape` describes one as distances. Walls sit on whole coordinates and are 1.4 units thick, the thinnest shape one sample can hold. Two biome strengths, city and burnt, blend the ground height.

**Searching.** Taking a prop marks the sample beneath it as edited without changing its density. That is the same rule that removes a prop when its ground is dug, so it needs no extra save data.

**Guns.** `Arsenal` decides whether a gun may fire; `Creatures` owns everything that happens next. Instant shots go through `Creatures::shoot`, which follows one ray at a time and starts another from any coin it hits. Slower shots are `Projectile`s told apart by `ShotKind`. Gun selection continues the numbering of `Tool`, so it is saved with the player; cooldowns are not.

**Known limits.** Unsupported ground does not fall. Thin terrain features near caves can leave small floating fragments. Details smaller than about one unit cannot be represented.

Horizontal coordinates are bounded to ±8,000,000. Positions and collision use double precision; the renderer subtracts an origin near the camera before converting to floats.

## Streaming and concurrency

The main thread owns gameplay, the world map, SQLite, GLFW, and OpenGL. Workers only generate columns and mesh immutable snapshots. The spawn column loads synchronously; others follow nearest first, with edited columns ahead of new ones. Outstanding jobs are limited to `2 * workers + 2`, and at most two results are accepted per update.

Each column has a revision and each job a ticket. Generated data that misses a newer edit is discarded. A mesh that is slightly out of date is still shown and another rebuild follows, so continuous digging stays visible instead of waiting for a pause. If a worker still holds a snapshot, an edit clones it first.

## Rendering

The scene renders below window resolution and is then upscaled, graded, and reduced to a few dithered colors; see [ART_DIRECTION.md](ART_DIRECTION.md). Facet normals come from screen derivatives, so vertices are shared. Light is a sun-following key light scaled by cave darkness, plus up to four beacons and the player's work light, evaluated per vertex. There are no shadow maps.

Beyond the streamed columns, a mesh with one height every eight units covers 20 columns in each direction. It leaves out columns that have detailed terrain and uses skirts to hide the seams. It shows natural ground only: edits are not visible from beyond the streaming radius. Plain boxes stand in for distant ruins.

## Player characters

`tools/export_character.py` runs inside Blender. It applies modifiers, reduces the Rigify rig to the 20 bones in `character.hpp`, scales the model to 1.72 units, and writes geometry and textures to one binary `.char` file. The game therefore needs no glTF, JSON, or PNG code. Files are checked when loaded, and a bad one is skipped.

The source files contain no movement clips, so `CharacterAnimator` computes poses from how the player actually moved. Skinning runs on the GPU.

The player's yaw and pitch are the view direction. The body is only visual: `CharacterAnimator` turns it toward travel, or toward the view for about a second after acting. Gameplay always aims from the player's eyes, in both views. In third person the crosshair is drawn where that line of sight lands, so it can sit slightly off the screen center. `ChaseCamera` shortens its distance to stay out of the ground.

## Simulation and interactions

Movement uses a 120 Hz fixed step with bounded catch-up. At most six creatures exist. They appear 14–26 units away, on the surface at night or in caves at any time, and steer directly at the player without pathfinding. Daylight destroys those under open sky. They are not saved.

Tools reach seven units. Crafting checks all ingredients before taking any. These checks keep local play consistent; they are not a multiplayer security boundary.

## Persistence

SQLite stores versions, the seed, the player, inventory, beacons, and one binary record per edited column holding four bytes per changed sample. Untouched terrain is regenerated. Terrain, player, and inventory commit in one transaction, using write-ahead logging and `synchronous=FULL`. A damaged or unknown record is reported, never reinterpreted.

Schema 5 adds one inventory record per gun, after writing a `.v4-backup` copy.

Schema 4 with generator 3 added ruins and items. Opening a schema 3 world first writes a `.v3-backup` copy. It then lists every 32-unit square holding edits, a beacon, or the player in the `settled` table. `Terrain` leaves those squares unchanged and fades the new biomes in between 12 and 60 units away from them, so old digging never ends up inside a new hill or wall. Item and material numbers are stored in saves, so both lists may only be appended to.

Schema 3 with generator 2 was the first smooth-terrain format. Block worlds (schemas 1 and 2) are refused before anything is written, because a block world has no faithful smooth equivalent. Any later change to generated terrain must bump `GeneratorVersion` and provide a migration.

Saves and column reads run on the main thread. Measure them before worlds with very large edits become common.

## Performance policy

60 FPS corresponds to a 16.67 ms frame. The objective is to stay below that threshold on the intended laptop settings, including streaming and interaction; no frame rate is guaranteed from source-level optimizations alone. Hardware rendering measurements are required. CPU terrain results and a software-renderer smoke test cannot establish laptop GPU performance.

Initial profiling budgets are provisional: approximately 1 ms for input/local simulation, 3 ms for render preparation and submission, and 2 ms for accepting streamed meshes. A GPU scene cost below approximately 10 ms leaves some headroom for UI, presentation, and workload variation. CPU and GPU work can overlap, so these are diagnostic thresholds rather than additive guarantees. Save latency must be measured separately and then reduced if it interrupts play.

On an Intel HD 3000, off-screen 1280 × 720 frames at 0.5 render scale took about 5–7 ms with 80,000–120,000 triangles. Generating a column takes about 2 ms and meshing it about 0.5 ms on a worker; a held digging tool costs about 0.1 ms per update.

Use the built-in frame-time statistics and rendered benchmark for GPU-facing changes, and `ashfall_bench` for generation or meshing changes. Record the renderer/driver, resolution, render scale, view radius, world seed, build type, and warmup. Inspect p95 frame time while moving and editing; a high stationary mean FPS can hide loading stalls. The main known growth risks are synchronous saves, whole-column rebuilding, pathological exposed-face counts, excessive mesh uploads, and increasing draw count with view radius.

## Multiplayer evolution

Networking is intentionally absent from this milestone. The next architecture boundary is an explicit command layer around simulation changes. A future server must validate movement, mining duration and reach, recipes, inventory changes, placement, permissions, and combat using its own world state. Clients send intentions and receive authoritative revisions; they must not submit trusted inventory totals or terrain outcomes.

The dedicated server can reuse the graphics-free world and persistence modules, after separating player identity and simulation scheduling from the current local session. Add bounded command queues, per-client interest sets, revisioned chunk snapshots/deltas, reconnect recovery, and rate limits. Predicted local movement must reconcile with server results; remote actors need interpolation. A networking library should provide transport and packet primitives rather than replace these authority rules.

Later machinery should use scheduled simulation for active regions and explicit catch-up rules for inactive ones. Persistent ownership, machines, inventories, and economic transfers need stable IDs and atomic operations. Those requirements should be proven with small functional server scenarios before increasing population, world complexity, or simulation scope.
