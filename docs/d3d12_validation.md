# D3D12 migration validation

## Status

The pre-migration reference is commit `53fc8af123d531f04b3888cd35ad3b5dd13033e4`.
Its six headless tests passed with GCC 14, DXC 1.9.2607, and Mesa llvmpipe
(LLVM 19.1.7), with Vulkan synchronization validation enabled for the GPU tests.
All ten migrated HLSL entry points compiled to DXIL with DXC 1.9.2607 on Linux,
both with and without optimization. An x64 MinGW cross-build linked the app,
capture tool and two CPU test executables; the app's import table showed
D3D12/DXGI and not Vulkan or SDL. The Python source distribution contents were
checked; the native wheel was not built.

The shader compile and cross-build is not a Windows application build or a GPU run. MSVC/NMAKE,
Windows startup and presentation, the D3D12 debug-layer run, and the
cross-backend numerical comparison remain to be verified on Windows.
Committed screenshots were made with the former renderer.

## GitHub Actions

[Pomelo CI](../.github/workflows/ci.yml) builds Debug and Release with MSVC/NMAKE,
runs the CPU tests and the D3D12 solver test using WARP, and captures a small
offscreen Twin Plumes frame. A separate Ubuntu job builds the pinned historical
Vulkan checkout on lavapipe solely to produce reference fields; Linux is not
an application target. The parity job compares all five fields after one step
and reports the maximum and RMS errors. This short CI test does not replace
the longer trajectory or real-GPU presentation checks below. Check the capture
log to see whether the optional D3D12 debug layer was enabled on the runner.

## Windows build and behavior

On Windows 11, install the Windows **Graphics Tools** optional feature to
enable the D3D12 debug layer. Open an x64 Visual Studio Developer Command Prompt
with `dxc.exe` on PATH. From this checkout:

```bat
nmake clean
nmake
nmake test
nmake capture
nmake test-gpu
nmake release
dumpbin /dependents build\release\pomelo.exe
build\debug\pomelo.exe
build\debug\pomelo.exe inputs\twin_plumes.json
build\debug\pomelo.exe inputs\taylor_green.json
```

- Check that neither the executable nor its dependencies require the former
  graphics API. Build output should contain DXIL.
- Run the analytic GPU test with `nmake test-gpu`; it checks periodic
  transport, pressure/readback and two frames in flight. This test has not yet
  been run on D3D12.
- Open and close each deck. In Twin Plumes, check for two rising plumes and a
  visible box grid. In Taylor–Green, check that the dye deforms without smoke
  injection. Check the direction of the initial view and of left-drag orbit.
- Resize and minimize/restore after several steps. The simulation should
  resume with the same fields and camera, not restart.
- Check debug output for invalid bindings, state transitions, device removal
  and unreleased objects. Offscreen runs do not cover window presentation or
  input.
- If using the optional bindings, build and test them following the
  [Python README](../python/README.md). Verify the app returns after closing
  the window and a second call can start a new run.

The old application did not have interactive pause, reset, or parameter widgets.
Deck files remain the way to select parameters.

## Compare equivalent trajectories

Use the same hardware and similar driver versions for both backends if
possible. Record the driver, adapter, DXC version, build configuration,
deck, step count and pressure budget. WARP (`set POMELO_WARP=1`) can provide a
software D3D12 capture when hardware is unavailable; it is not a performance
comparison or a substitute for a hardware presentation check.

1. In a **separate** checkout of the old revision, apply the
   [reference-only readback patch](validation/vulkan-reference.patch). It adds
   a mode to the old GPU test executable that uses the original simulation
   passes and writes the final field contents. It does not change shaders or
   simulation parameters. The old checkout, not the migrated one, needs the
   old CMake, Vulkan SDK and SPIR-V-enabled DXC prerequisites.

   From the migrated repository in the same Windows prompt (assuming the
   Visual Studio CMake generator):

   ```bat
   git worktree add --detach ..\pomelo-vulkan 53fc8af123d531f04b3888cd35ad3b5dd13033e4
   git -C ..\pomelo-vulkan apply "%CD%\docs\validation\vulkan-reference.patch"
   cmake -S ..\pomelo-vulkan -B ..\pomelo-vulkan\build -DBUILD_TESTING=ON
   cmake --build ..\pomelo-vulkan\build --config Debug --target demo_gpu_test
   mkdir build\validation
   ..\pomelo-vulkan\build\Debug\demo_gpu_test.exe inputs\taylor_green.json 0 build\validation\vk-tg-0
   ..\pomelo-vulkan\build\Debug\demo_gpu_test.exe inputs\taylor_green.json 1 build\validation\vk-tg-1
   ..\pomelo-vulkan\build\Debug\demo_gpu_test.exe inputs\twin_plumes.json 12 build\validation\vk-smoke-12
   ```

   If using a single-config generator, use the executable path it prints
   (typically directly below `build`), and set the intended configuration at
   configure time.

2. Dump the equivalent states from the current capture executable. The
   environment variable is opt-in; normal captures write only images and log
   output.

   ```bat
   set POMELO_DUMP_FIELDS=1
   build\debug\pomelo_capture.exe inputs\taylor_green.json 0 build\validation\dx-tg-0.ppm 320 240
   build\debug\pomelo_capture.exe inputs\taylor_green.json 1 build\validation\dx-tg-1.ppm 320 240
   build\debug\pomelo_capture.exe inputs\twin_plumes.json 12 build\validation\dx-smoke-12.ppm 320 240
   set POMELO_DUMP_FIELDS=
   ```

3. Compare all cells, not just screenshots or the pressure residual. Both
   exports use little-endian float32 with X fastest and velocity packed in
   XYZW order. The comparator reports maximum and RMS error and relevant
   aggregates for density, temperature, velocity, pressure, and final
   divergence. It rejects invalid lengths, nonfinite values, and nonzero
   reserved velocity components.

   ```bat
   python docs\validation\compare_fields.py build\validation\vk-tg-0 build\validation\dx-tg-0.ppm --abs 0.0000001 --rel 0.000001
   python docs\validation\compare_fields.py build\validation\vk-tg-1 build\validation\dx-tg-1.ppm --abs 0.00001 --rel 0.0001
   python docs\validation\compare_fields.py build\validation\vk-smoke-12 build\validation\dx-smoke-12.ppm --abs 0.00001 --rel 0.0001
   ```

   A value passes when `abs(new - old) <= abs_tol + rel_tol * abs(old)`.
   These are initial investigation thresholds, not a verified D3D12 error
   envelope. In the old llvmpipe build, switching DXC from `-Od` to `-O3`
   gave identical initial Taylor–Green fields and maximum evolved differences
   of `2.54e-6` after one Taylor–Green step and `1.94e-7` after 12 Twin
   Plumes steps, both in divergence. The looser evolved thresholds allow
   additional rounding across backends without assuming bitwise equivalence.
   Investigate larger or spatially structured discrepancies before changing
   a threshold. Compare pressure RHS and residual in the capture logs too.

4. Repeat with a 60-step Taylor–Green trajectory, a no-source deck, and a
   copy of a deck with an **odd** pressure budget (for example 129) to verify
   ping-pong parity. Longer trajectories amplify small arithmetic differences;
   report maximum and RMS error, scalar means, speed RMS, and divergence RMS
   separately from a visual check. Use matching capture dimensions and
   compare an asymmetric view for orientation errors. Run one multi-checkpoint
   capture and one without checkpoints at the same final step; their final
   images on the same adapter should agree.

## Measured Vulkan reference points

The unoptimized and optimized reference builds used the same grid and fixed
step. These are fresh measurements from the optimized llvmpipe reference; they
are not D3D12 measurements or pressure-convergence claims.

| Deck | Steps | Pressure iterations per step | Pressure residual RMS | RHS RMS |
| --- | ---: | ---: | ---: | ---: |
| Twin Plumes | 12 | 64 | 0.02329014 | 0.1686317 |
| Taylor–Green | 1 | 512 | 0.1376458 | 1.503183 |
| Taylor–Green | 60 | 512 | 0.1101463 | 1.439826 |
| Vortex ring | 30 | 512 | 0.09951919 | 1.43253 |
