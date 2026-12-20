# PS2-Engine

A lightweight **C99 / OpenGL** 3D game engine and character animation studio combining PlayStation 2–inspired retro rendering (`PS2-RETRO` / `CRISP`) with modern **Unreal Engine 5–style skeletal animation workflows** — including **Layered Blend Per Bone**, **Control Rig**, **Analytical Two-Bone IK**, **AAA Ground Foot IK**, and **AI Video-to-Animation (GVHMR + MediaPipe-3D)**.

---

## Showcase: Games Made With PS2-Engine

- **Pen Fighter** — [https://penfighter.vercel.app/](https://penfighter.vercel.app/)

> Have a game or demo built with PS2-Engine? Open a pull request to add it here!

---

## Screenshots & Gameplay Demonstrations

### 3D Viewport, Hierarchy & Gizmos (`PS2-RETRO` Shading)
![PS2-Engine 3D Viewport, Hierarchy, and Transform Gizmos](Screenshot%202026-12-20%20120444.png)

### Imported Rigged Character, 3D Grass/Tree Foliage & Dynamic Sky/Shadows
![Imported Rigged Character in 3D Grass and Tree Foliage with Dynamic Sky and Shadows](Screenshot%202026-12-20%20120629.png)

---

## Core Engine Features

### Skeletal Animation & Rigging (UE5-Inspired)
- **Layered Blend Per Bone** (`src/anim_layers.h`, `src/anim_layers.c`):
  - **Bone Mask System**: `Full Body`, `Upper Body`, `Lower Body`, `Left Arm`, `Right Arm`, `Spine`, `Head`, plus custom per-bone weights `[0.0 .. 1.0]` with recursive child-branch toggling and live 3D skeleton mask visualization (`MaskVis`).
  - **Multi-Layer Stack**: Blend multiple animations concurrently (e.g., walking legs + left arm raising + right arm aiming) using quaternion `SLERP` and linear position/scale blending with zero per-frame heap allocations.
- **Control Rig & Analytical Two-Bone IK** (`src/control_rig.h`, `src/control_rig.c`):
  - Runtime procedural bone transforms (rotation, position, scale) in **Local**, **Component**, or **World** space with topological parent-child propagation.
  - **Two-Bone IK Solver**: Law-of-Cosines IK chains for arms and legs with pole vectors, soft extension clamping, blend weight `[0..1]`, and live movable scene target objects (`PinTgt`).
- **AAA Ground Foot IK** (`src/rig.c`):
  - Pelvis vertical drop compensation, stance foot-plant locking against mocap jitter, knee sagittal bend preservation, and terrain-normal ankle slope alignment (`GroundIK:ON/OFF`).
- **AI Video-to-Animation (`GVHMR` + `MediaPipe-3D`)** (`src/gvhmr_net.c`, `colab/`):
  - Google Colab GPU notebook (`colab/PS2_Engine_GVHMR_Colab.ipynb`) hosting GVHMR with automatic MediaPipe-3D Pose + Hands fallback, multi-tunnel HTTPS failover (`cloudflared` -> Pinggy -> localhost.run), and Firebase Realtime Database live URL sync.
  - Toggleable hand/finger animation (`Hands:ON/OFF`) and automatic `.ps2anim` retarget export.

### Asset Import, World & Editor
- **Model & Animation Importers** (`src/model_loader.c`, `src/mesh.c`, `src/tex_loader.c`):
  - Imports `.glb` (glTF 2.0), Binary & ASCII `.fbx` (including Zlib-compressed arrays, Tripo AI & Autodesk `Transform`/`TransformLink` rigs), `.obj`/`.mtl`, `.stl`, and `.ps2anim` clips.
  - Preserves imported Mixamo/Tripo/custom skeletons (`anim_match_bone`) and safely handles missing optional bones.
- **Terrain, Foliage & Atmosphere** (`src/terrain.c`, `src/sky_shadow.c`):
  - Sculptable infinite terrain (`Raise`, `Lower`, `Smooth`, `Flatten`, `Noise`), wind-animated 3D **Grass** & **Pine Tree** foliage brushes, dynamic sun elevation/azimuth, clouds, and shadows.
- **Project Persistence & Undo/Redo** (`src/project.c`, `src/ui.c`):
  - Binary `.ps2scene` save/load (`Ctrl+S` / `Ctrl+O`), 48-step Undo/Redo history (`Ctrl+Z` / `Ctrl+Y`), object & bone gizmos, and a scrollable Right Inspector.

---

## Installation & Build Instructions

### Prerequisites (Windows)
- **MinGW-w64 / GCC** (`gcc` with C99 support on `PATH`)
- Windows system libraries (included with MinGW-w64): OpenGL (`opengl32`), GDI (`gdi32`, `gdiplus`), Win32 (`user32`, `comdlg32`, `shell32`, `ole32`), and WinHTTP (`winhttp`).

### Build & Run
1. Clone the repository:
   ```bash
   git clone https://github.com/liladhiee-web/PS2-Engine.git
   cd PS2-Engine
   ```
2. Compile with `build.bat` or `make`:
   ```bat
   build.bat
   ```
   *(Or using `Makefile`:)*
   ```bash
   make
   ```
3. Launch the editor:
   ```bat
   ps2_engine.exe
   ```

### Optional: Colab Video-to-Animation Setup
1. Copy `gvhmr_config.ini.example` to `gvhmr_config.ini` and set your Firebase RTDB endpoint if using a custom database.
2. Open `colab/PS2_Engine_GVHMR_Colab.ipynb` in Google Colab (**T4 GPU** runtime) and run Cells 1–4.
3. Click **Sync** in PS2-Engine's `VIDEO -> ANIM` inspector panel to connect.

---

## Editor Controls & Shortcuts

| Shortcut | Action |
| :--- | :--- |
| `Ctrl+S` / `Ctrl+O` | Save / Load `.ps2scene` |
| `Ctrl+Z` / `Ctrl+Y` | Undo / Redo |
| `Q` / `G` / `R` / `S` | Select / Move / Rotate / Scale gizmo |
| `P` | Toggle Bone Pose / IK mode |
| `T` | Toggle Terrain & Foliage Brush mode |
| `F` | Focus camera on selected object |

---

## Project Structure

```text
├── src/
│   ├── main.c          # Win32/OpenGL loop, 3D viewport rendering, gizmos & input
│   ├── rig.h / rig.c   # Skeletons, BonePose skinning, CCD IK, AAA Ground Foot IK
│   ├── anim.h / anim.c # Animation tracks, cross-rig matching, .ps2anim & GVHMR retargeting
│   ├── anim_layers.*   # Bone Masks & Layered Blend Per Bone stack
│   ├── control_rig.*   # Procedural Control Rig transforms & Analytical Two-Bone IK
│   ├── model_loader.c  # glTF 2.0 (.glb) & Binary/ASCII FBX mesh/rig/anim importer
│   ├── mesh.c / tex_loader.c
│   ├── scene.h / scene.c
│   ├── terrain.h / terrain.c
│   ├── sky_shadow.h / sky_shadow.c
│   ├── project.h / project.c
│   ├── ui.h / ui.c
│   └── gvhmr_net.h / gvhmr_net.c
├── colab/              # GVHMR + MediaPipe-3D Colab server & notebook
├── assets/             # Built-in 3D foliage textures (grass.png, tree.png)
├── build.bat
├── Makefile
└── gvhmr_config.ini.example
```

---

## Roadmap

- [ ] **GPU Hardware Skinning Shader** — Move vertex skinning and blend shapes into GLSL vertex shaders for higher character counts.
- [ ] **Animation State Machine & 1D/2D Blend Spaces** — Locomotion speed/direction blend spaces and transition rules built on top of `AnimLayerStack`.
- [ ] **Rigid-Body Physics & Ragdoll** — Collision shapes, character controller capsule, and physics-driven ragdoll blending.
- [ ] **Audio Engine & Gameplay Scripting** — Spatial 3D audio and lightweight C/Lua gameplay scripting hooks.
- [ ] **Cross-Platform Window/Input Backend** — Optional SDL2/GLFW backend for Linux & macOS builds alongside Win32.
