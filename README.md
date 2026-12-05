# Pomelo

A C++20 smoke and single-phase flow visualizer for Windows 11, built with
Direct3D 12 and Dear ImGui. HLSL compute shaders evolve a density/tracer field,
temperature, and velocity. A full-window ray marcher renders the scalar field.

## Flow previews

These previews are historical captures made before the D3D12 migration.

![Double shear-layer evolution from step 0 to step 360](docs/screenshots/double_shear_layer-timelapse.gif)

**Double shear layer:** a looping timelapse of seven native Vulkan captures,
sampled every **60 steps / 1 simulated second**, from step 0 to 360 (0–6 simulated
seconds). Each snapshot is held for one second; there are no interpolated
frames. The GIF is resized to 640×480 and palette-encoded. The later softening
reflects numerical diffusion in the existing solver.

![Taylor–Green dye sheets after 60 simulation steps](docs/screenshots/taylor_green-evolved.png)

**Taylor–Green:** folding passive-dye sheets after **60 steps / 1 simulated
second**, shown in an unmodified native-renderer capture.

Both previews use the 64³ periodic single-phase solver with 512 pressure
iterations. See [all three demos, full-resolution stills, and reproduction
commands](docs/captures.md) and [the equations and limitations](docs/cfd_showcase.md).

## Build and run

Use Windows 11 with an updated Direct3D 12 graphics driver. Install the Visual
Studio C++ desktop tools (MSVC, NMAKE, and a Windows SDK) and DXC. Put
`dxc.exe` on PATH. From an x64 Native Tools Command Prompt for Visual Studio,
run these commands in the repository root:

```bat
nmake
build\debug\pomelo.exe
nmake release
build\release\pomelo.exe
nmake clean
```

The GPU must support Shader Model 6.0 and typed UAV loads for
`R32_FLOAT` and `R32G32B32A32_FLOAT` volume textures. NMAKE compiles the shaders
to DXIL and embeds them in the executable. DXC is required only at build
time. Dear ImGui and its Win32 and D3D12 backends are vendored.

To check the D3D12 debug layer, install the Windows **Graphics Tools** optional
feature and use the debug build.

Left-click and drag in the viewport to orbit around the volume. The camera stays
where you leave it; there is no automatic rotation or panning. All six faces of the
domain box show a grid with eight divisions per axis. Rear-face lines fade behind
the smoke. The grid shares the volume draw and the frame command buffer.

## Input decks

Supply a JSON deck as the optional first argument:

```bat
build\debug\pomelo.exe inputs\twin_plumes.json
```

```json
{
  "domain_box_opacity": 0.45,
  "sources": [
    { "x": -0.35, "y": -0.85, "z": 0.0 },
    { "x": 0.35, "y": -0.85, "z": 0.0 }
  ]
}
```

The two fields above remain required. Opacity ranges from zero (hidden) to one (opaque grid
lines), without changing smoke opacity. Source centers use world coordinates,
with positive Y upward; the default domain spans `[-1, 1]` on each axis. The whole
emitter must fit inside the box. A deck replaces the built-in source list; an
empty list disables injection. Multiple sources add density and heat, with
cooling, dissipation, and buoyancy applied once per step.

JSON comments, trailing commas, duplicate keys, and unknown fields are rejected.
Invalid decks stop startup with a field-specific error. The application loads
and validates the deck before creating the window or GPU resources, then passes
sources to the simulator. No new library dependency is needed. Running without
a deck keeps the default single source. See [the input format](plans/input_format.md)
for optional flow, camera, and thermal settings.

| Deck | Setup |
| --- | --- |
| `inputs/twin_plumes.json` | Two separated plumes |
| `inputs/ring.json` | Six emitters in a ring |
| `inputs/staggered.json` | Three emitters at different heights and depths |
| `inputs/smoke_only.json` | Two overlapping emitters with the box hidden |
| `inputs/empty_box.json` | Fully visible box with no smoke injection |

## Classic flow demos

The same executable accepts three additional decks:

```bat
build\debug\pomelo.exe inputs\taylor_green.json
build\debug\pomelo.exe inputs\double_shear_layer.json
build\debug\pomelo.exe inputs\vortex_ring.json
```

- **Taylor–Green:** a three-dimensional periodic vortex field folding two dye sheets
- **Double shear layer:** two counter-flowing layers with a small sinusoidal perturbation and passive dye at the interfaces
- **Vortex ring:** a localized, regularized vortex ring carrying a toroidal dye marker

These decks disable thermal forcing and explicit tracer dissipation and have no
ongoing emitters. They use the existing advection, pressure, and projection passes.
Their `pressure_iterations: 512` increases the existing Jacobi solve budget
to reduce divergence compared with the legacy default of 64; it costs more GPU
time and is not a convergence guarantee.
The rendered scalar is passive dye in a filled, single-phase periodic domain.
There is no liquid/air interface, free surface, splashing, or new liquid solver.
They are qualitative classic-flow demonstrations, not Reynolds-number-controlled
benchmarks: the solver has no explicit viscosity and its advection introduces
numerical diffusion. Initial conditions use the actual discrete divergence stencil.
See [the showcase notes](docs/cfd_showcase.md) for formulas, limitations, and captures.

Each deck sets an initial camera; drag to orbit as usual. `camera_zoom` changes
framing only. `thermal_buoyancy: false` turns off heat injection and buoyancy;
set `density_dissipation: 0` separately to retain passive dye as far as the
advection scheme permits. Legacy decks retain their original defaults.

## Python API

From the same Visual Studio tools prompt, use 64-bit release CPython 3.10 or
newer to build and launch the same native simulator from Python:

```bat
python -m pip install ./python
python python/examples/twin_plumes.py
```

The API exports `Settings`, `default_settings()`, and blocking `run(settings)`.
Invalid settings raise exceptions before graphics startup. See the
[Python README](python/README.md) for the API contract and tests.

See [captured output and reproduction commands](docs/captures.md) for the
showcase images, source revision, and verification limits.

## Simulation

The default domain has 64³ cell-centered samples, initially at rest with no smoke.
A source near the bottom injects density and heat. Each submitted frame advances
one 1/60-second step: semi-Lagrangian advection, smoke injection and buoyancy,
pressure solving, and velocity projection. The renderer displays the resulting density.
Simulation speed depends on frame rate. Minimized windows pause stepping;
window resizing preserves the simulation fields and camera.

Initial conditions are defined in `src/graphics/initial_conditions.*`, and default emitter
and buoyancy parameters in `src/graphics/smoke.*`. Source locations supplied by
the application override the default emitter center.

Run the input-deck and grid unit tests with `nmake test`, or the D3D12 solver
test with `nmake test-gpu`. For GPU capture, use `nmake capture`. See
[the Windows validation checklist and numerical comparison procedure](docs/d3d12_validation.md).

## Source layout

- `src/application/`: application loop, Win32 window and events, settings,
  and input-deck parsing.
- `src/graphics/`: D3D12 device, presentation, simulation and volume rendering;
  also holds grid utilities and field initialization.
- `shaders/`: HLSL simulation operators and volume renderer.
- `vendor/imgui/`: Dear ImGui and its Win32 and D3D12 backends.

The R32 float divergence volume is recomputed with periodic backward differences
before the pressure solve and after projection as a diagnostic of the final velocity.
Projection uses the matching forward pressure gradient.
