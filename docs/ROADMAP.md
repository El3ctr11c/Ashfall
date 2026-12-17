# Incremental development roadmap

The project advances through playable, testable milestones. No date, concurrent-player count, or frame-rate promise is assigned without measurement. Each milestone must preserve existing saves through an explicit compatible path or a tested migration; silently regenerating established player terrain is unacceptable.

## Milestone 1 — First shelter

**Implemented in the current prototype:**

- C++20/CMake modules and a graphics-free core test target.
- OpenGL client, first-person controls, gravity, jumping, sprinting, and voxel collision.
- Seeded hills and dry regions, trees, underground cavities, and ore deposits.
- Column streaming, bounded background generation and meshing, unloading, revision checks, and border-safe edits.
- Greedy meshes, hidden-face removal, frustum/back-face culling, small pixel textures, fog, and reduced-resolution scene rendering.
- Material-dependent mining, collection, nine-slot hotbar, block placement, and two crafting recipes.
- SQLite checkpoints for world edits, player position, inventory, selection, orientation, and day time.
- Manual save/reload, autosave, pause, a controls guide, performance counters, and CPU/rendered benchmark modes.
- Global day/night illumination and original generated texture/UI assets.
- ULTRAKILL-inspired presentation: low-resolution scene, dithered color reduction, high-contrast lighting, and a procedural burning sky.

Acceptance scenario: create a world, collect timber and terrain materials, craft planks, build a small shelter across a column boundary, walk away until it unloads, return, save, restart the process, and verify the shelter and inventory. Automated tests cover core parts of that path, including stale-worker results and checkpoint rollback. A full interactive playthrough and hardware profiling remain distinct verification steps.

Current scope is single-player. Hunger, thirst, stamina depletion, temperature, farming, audio, multiplayer, structural physics, machinery, factions, economy, and modding are **not implemented**. Nor are terrain LOD, hierarchical occlusion, dynamic shadows, water simulation, transparent glass, or the full proposed biome set. A core-only executable is not a game server. The procedural world has a fixed 96-voxel vertical height and explicit horizontal bounds.

## Milestone 2 — Survival and maintainable content

**Implemented so far:**

- Health, fall damage, delayed regeneration, death, and respawn at the world origin. Policy: the player keeps all items.
- Night and deep-cave creatures (Husk, Ember), strikes, parries, and an ore-powered ranged shot.
- A backed-up, transactional save migration from schema 1 to schema 2.

**Remaining:**

Introduce stable item/material registries and data-driven recipes before expanding the content catalog. Add equipment and stack limits, crafting stations, storage containers, and survival needs. Make material strength and tool effectiveness distinct from mining duration. Add a small renewable food loop and localized sound feedback before broad wildlife or farming systems.

Improve save and content compatibility alongside gameplay: schema migration tests, generator fixtures across supported compiler builds, backup/restore tooling, and profiling of large edit checkpoints. Evaluate compressed regions and independent vertical sections only with benchmarks demonstrating the need.

Gate: a player can complete a repeatable survival session, produce food and building materials, use a station and container, die and recover according to documented rules, and reopen a migrated world without inventory duplication or terrain loss. Measure frame-time spikes during construction, travel, and autosave on target hardware.

## Milestone 3 — Authoritative multiplayer

Extract explicit simulation commands from local interaction code. Build a headless dedicated server with player identities, configuration, persistent inventories, authentication/session handling appropriate to the chosen deployment, and basic administration. Select a networking transport after evaluating reliable messages, congestion handling, packet limits, and platform support.

Add client input sequencing, authoritative validation, movement prediction/reconciliation, remote interpolation, interest-managed actor replication, and revisioned chunk snapshots plus deltas. Start with local text chat. Proximity voice is a separate later integration because it adds capture, codec, bandwidth, moderation, and platform requirements.

Gate: multiple test clients can join, move, mine the same block, build together, disconnect, reconnect, and restart the server while preserving agreed results. Inject latency, loss, duplication, reordering, stale revisions, malformed packets, and conflicting actions. Confirm that client-supplied inventory totals or impossible movement cannot alter authoritative state. Publish measured server and client limits before expanding population targets.

## Milestone 4 — Engineering and automation

Introduce machine entities with stable IDs, server-owned inventories, permissions, and explicit update schedules. Start with one generator, one energy store, one consuming machine, and one item-transfer mechanism. Add power graphs and resource accounting before more machine types. Grow from a furnace/refinery and conveyors into mining, manufacturing, fluids, switches, timers, and logic.

Use a separate physics integration evaluation for pistons, rotating mechanisms, elevators, and moving grids. Static voxel collision cannot deliver those features by itself. Restrict programmable controllers through execution budgets and a deliberately small API when scripting arrives.

Gate: players can construct a production line whose item and energy balances remain correct during load/unload, power changes, reconnects, and server restarts. Offline or distant-region catch-up must follow documented rules and produce bounded work; it must not simulate every missed frame. Profile connected factories and maliciously dense automation graphs before increasing scale.

## Milestone 5 — Factions, economy, and conflict

Add factions, roles, permissions, territory policies, shared storage, and ownership transfer before public trading or raiding. Implement atomic player trades and then vending/shops. Keep server rules explicit for PvP, offline protection, destruction, and contested land. Add a small combat loop and material-dependent structure damage before large explosive events or structural collapse.

Introduce diplomatic relations, signs/messages, settlement metadata, and historical records as persistent player-authored data. Voice, extensive character customization, governments, books, and transport logistics can follow when their supporting systems are stable.

Gate: test trade cancellation, simultaneous purchases, ownership changes, faction membership changes, raid permissions, contested edits, and crash recovery without resource duplication or permission leaks. Destruction must leave persistent remains and process within bounded simulation and replication budgets. Administrative recovery must preserve evidence needed to investigate incidents.

## Milestone 6 — World scale, modding, and production operation

Expand geography with biome transitions, rivers, oceans, wetlands, snow, landmarks, and resource regions that support travel and specialization. Add larger structures, transportation, richer audio, and selective visual upgrades under measured laptop presets. Evaluate terrain LOD, occlusion, light propagation, mesh allocation strategies, and alternative region layouts with representative worlds, including heavily modified ones.

Add a versioned mod API for blocks, items, recipes, machines, generation, and server plugins. Evaluate Lua for gameplay scripting with resource limits and explicit persistence contracts. Build content validation, server diagnostics, configuration documentation, backup rotation, and restoration workflows before public persistent operation.

Gate: run long-duration server tests with growing edits, industry, travel, reconnects, and controlled failures. Restore backups into a separate instance and verify world/player consistency. Test upgrade and rollback paths with old worlds. Publish hardware-specific frame-time, memory, storage growth, bandwidth, and server-tick measurements rather than extrapolating from empty-world benchmarks.

## Expansion rules

The world-history vision depends on preservation work as much as new features. A generator change, block registry change, storage rewrite, or networking protocol revision is a compatibility project with its own tests. Keep each milestone playable, keep unfinished features labeled, and use measurements to determine the next optimization. The complete multiplayer civilization sandbox is the destination; this repository currently establishes its first-shelter foundation.
