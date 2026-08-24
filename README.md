# radion-examples

Demos, tutorials and art for the [Radion](https://github.com/akadjoker/Radion) engine.

They live here rather than in the engine so a clone of Radion stays small: the assets below are most of a gigabyte, and someone who only wants the engine should not pay for them.

## What is in here

| Path | Contents |
|------|----------|
| `examples/` | 49 demos, one directory each, from a bare window to the bistro scene with shadows, the physics and ragdoll tests, the AI and pathfinding scenes, and the character controllers |
| `tutorials/` | Shorter, single-subject programs |
| `scenes/` | Scene files the demos load |
| `runner/` | Runs a scene without building a demo for it |
| `assets/` | Models, textures, shaders and fonts, ~840 MB |

## Building

Clone the engine next to this repository:

```sh
git clone https://github.com/akadjoker/Radion
git clone https://github.com/akadjoker/radion-examples
cd radion-examples
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

If the engine is somewhere else, point CMake at it:

```sh
cmake -S . -B build -DRADION_DIR=/path/to/Radion
```

The binaries land in `bin/`. Run them from the repository root so the relative asset paths resolve.

## Adding a demo

A demo is a directory with a `main.cpp` and a `CMakeLists.txt` that links `radion_engine`, plus a line in `examples/CMakeLists.txt`. Copy the closest existing one rather than editing it: the old ones carry fixes that are easy to lose.
