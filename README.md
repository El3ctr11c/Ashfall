# Ashfall

A persistent voxel survival game in C++20 and OpenGL, with visuals inspired by ULTRAKILL. Mine, build a shelter, and survive the night.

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

Run it from the project root so it finds `config/t420.cfg`. The game needs OpenGL 3.1 or newer and is tuned for a ThinkPad T420 (Intel HD 3000).

## Controls

| Input | Action |
| --- | --- |
| WASD, mouse, Space, Shift | Move, look, jump, sprint |
| Left mouse (hold) | Mine, or strike a creature in reach |
| Left mouse (click) | Parry a fireball that is close and in front of you |
| Right mouse | Place the selected block |
| F | Fire one iron ore as a long-range shot |
| 1–9, wheel | Select a block |
| R / G | Craft 1 log into 4 planks / 2 sand + 1 ore into glass |
| F1 / F3 | Toggle guide / performance details |
| F5 / F9 | Save / reload the last save |
| Esc, then Q | Pause, then save and quit |

## Survival

- **Health:** it returns slowly after six seconds without damage. Falls over about 3.5 blocks hurt. After death you respawn at the world origin with your items.
- **Husk:** walks at you and swings. It raises its arms first, so step back or hit it to interrupt.
- **Ember:** hovers and throws fireballs. Parry one to send it where you are looking.
- **Night:** creatures appear on the surface after dark and burn at dawn. Deep caves are never safe.
- **Kills:** each gives one iron ore. Finishing a creature with a strike also heals you.

## Configuration

Settings are in `config/t420.cfg`. Useful ones: `creatures = false` for peaceful building, `render_scale`, `color_levels`, and `dither` for the retro look, and `view_radius` for distance. `./build/ashfall --help` lists the command-line options.

Worlds are saved to `saves/`. Saves from before health was added are upgraded when opened, and the original is kept beside them as `.v1-backup`.

## Tests

```sh
ctest --test-dir build --output-on-failure
```

Add `-DASHFALL_GL_SMOKE_TEST=ON` when configuring to include an off-screen rendering test (needs EGL), or `-DASHFALL_SANITIZERS=ON` for memory and undefined-behavior checks.

## Documentation

[Architecture](docs/ARCHITECTURE.md) · [Roadmap](docs/ROADMAP.md) · [Art direction and model guidelines](docs/ART_DIRECTION.md)
