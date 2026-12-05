# Captured CFD showcase

## Try it interactively

```bat
nmake release
build\release\pomelo.exe inputs\taylor_green.json
build\release\pomelo.exe inputs\vortex_ring.json
build\release\pomelo.exe inputs\double_shear_layer.json
```

Run these from the repository root in a Visual Studio Developer Command Prompt.
Close each window before launching the next example. Left-drag to orbit.

**Start with Taylor–Green:** the dye sheets visibly fold through a three-dimensional
velocity field. The ring is a compact, self-propelled toroidal tracer; the shear
example takes longer to develop. This is a 64³ solver, so expect softening rather
than indefinitely sharp filaments. The examples use 512 pressure iterations;
older decks continue to use 64. Reducing the budget trades projection quality
for speed and changes the trajectory.

## What these images are

These historical images are actual 1280×960 framebuffer readbacks from Pomelo's former Vulkan volume
renderer, after the native compute solver advanced the stated number of steps.
They are **not** generated illustrations or CPU reconstructions. The PNG
conversion preserves the RGB bytes without enhancement, sharpening, or edits.

- Source revision: [`e6f32e6699e6bd2af0a07c08bad72ad44f77985a`](https://github.com/ac-reynolds/pomelo/commit/e6f32e6699e6bd2af0a07c08bad72ad44f77985a)
- Device: Mesa llvmpipe / LLVM 19.1.7, a software Vulkan implementation
- Simulation: 64³, fixed `dt = 1/60`, 512 weighted-Jacobi pressure iterations
- Exact input decks: committed alongside the implementation under `inputs/`
- Synchronization validation: enabled; selected captures report zero errors
- Color: raw UNORM offscreen output; an sRGB desktop presentation path can look brighter

The capture tool is surface-free because the execution environment could not
start its display server. It uses the same settings, initial conditions,
production simulation passes, and renderer. It does not test window creation,
mouse handling, or swapchain presentation. Windows/MSVC and a physical GPU were
not tested here.

## Taylor–Green: folding dye sheets

Initial state:

![Taylor–Green initial dye sheets](screenshots/taylor_green-initial.png)

After **60 steps / 1.0 simulated second**:

![Taylor–Green after 60 native GPU simulation steps](screenshots/taylor_green-evolved.png)

Final pressure residual RMS / RHS RMS: `0.1101463 / 1.439826 ≈ 0.07650`.
This is not pressure convergence to the solver's configured relative tolerance.

## Vortex ring: unforced toroidal transport

Initial state:

![Vortex ring initial toroidal dye](screenshots/vortex_ring-initial.png)

After **30 steps / 0.5 simulated second**:

![Vortex ring after 30 native GPU simulation steps](screenshots/vortex_ring-evolved.png)

The later image shows self-induced transport and dye deformation, not a scripted
translation. A 30-step view was selected because longer runs soften the dye more
strongly through the existing semi-Lagrangian interpolation.
Final pressure residual RMS / RHS RMS: `0.09951919 / 1.43253 ≈ 0.06947`.
The ring is regularized and tapered for a periodic box; it is not an exact
unbounded-domain vortex-ring solution.

## Double shear layer

Initial state:

![Initial double shear-layer dye](screenshots/double_shear_layer-initial.png)

After **240 steps / 4.0 simulated seconds**:

![Double shear layers after 240 native GPU simulation steps](screenshots/double_shear_layer-evolved.png)

The perturbed bands deform into lobes and thin connecting dye filaments. This
image does **not** resolve a textbook spiral roll-up. The 240-step checkpoint
was selected because the later 300-step image loses more of the thin tracer
through numerical diffusion. Final pressure residual RMS / RHS RMS:
`0.7373203 / 2.579422 ≈ 0.28585`; the pressure tolerance is not met.

Per-image capture metadata, source revision, and image hashes are kept in
[screenshots/](screenshots/).

## Capture the same decks on Windows

The optional offscreen tool uses the current D3D12 backend:

```bat
nmake CFG=release capture
build\release\pomelo_capture.exe inputs\taylor_green.json 60 taylor_green.ppm 1280 960
build\release\pomelo_capture.exe inputs\vortex_ring.json 30 vortex_ring.ppm 1280 960
build\release\pomelo_capture.exe inputs\double_shear_layer.json 240 shear.ppm 1280 960
python deployment/ppm_to_png.py taylor_green.ppm taylor_green.png
python deployment/ppm_to_png.py vortex_ring.ppm vortex_ring.png
python deployment/ppm_to_png.py shear.ppm shear.png
```

Use `0` steps for an initial-state image. An optional final argument saves
intermediate checkpoints without restarting the trajectory:

```bat
build\release\pomelo_capture.exe inputs\double_shear_layer.json 360 shear.ppm 1280 960 60
```

This writes `shear-frame000060.ppm`, `shear-frame000120.ppm`, and so on, plus
`shear.ppm` for the final requested step. See the [migration validation
procedure](d3d12_validation.md) for the Windows smoke tests and comparisons to
the pre-migration revision. The images committed here are not D3D12 results.

## Historical capture verification

The historical capture run used the old backend's Release build and CTest suite.
All six Vulkan-era tests passed, including three preset trajectories and a
nondefault odd pressure-iteration count. Selected captures reported zero Vulkan
synchronization errors, and short runs produced the same final image with or
without intermediate checkpoints.

See [the assessment and equations](cfd_showcase.md) and the
[input-deck specification](../plans/input_format.md). These are qualitative
periodic incompressible-flow demonstrations, not free-surface liquid simulation,
viscous Reynolds-number benchmarks, or turbulence-resolution validation.
