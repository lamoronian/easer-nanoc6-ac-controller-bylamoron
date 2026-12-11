# M5Stack hardware structure files

These files are copied unchanged from the M5Stack hardware repository.

- Repository: https://github.com/m5stack/M5_Hardware
- Commit: `58c395cc375090179de89389dbd74b2b558e4f3c` (2026-12-09)
- License: MIT, Copyright (c) 2021 M5Stack (see `LICENSE` in this folder)

| File | Path in the repository | Size (bytes) |
|---|---|---|
| `NanoC6.stl` | `Products/C125_NanoC6/Structures/NanoC6.stl` | 328684 |
| `Unit_IR.stl` | `Products/U002_Unit_IR/Structures/Unit_IR.stl` | 330284 |
| `LICENSE` | `LICENSE` | 1063 |

The app's 3D models are built from these files with Blender (see `tools/model3d/`).
`app/public/models/nanoc6-unit-ir.glb` is a derived file, built from `NanoC6.stl` and `Unit_IR.stl` by `tools/model3d/build.py`; its licence copy is `app/public/licenses/M5Stack-M5_Hardware-MIT.txt`.
