# SiN VR performance plan (2026-12-22)

This is a review of the Tomb Raider `STEREO_PERFORMANCE_GUIDE.md` against how
SiN VR renders. It adds what the logs show and gives a ranked list of savings.
Phase 0 (measurement) is built and its results are below. Single-pass
step 1 is built and tested (2026-12-22, see "Step 1 measured").

## Result of the 2026-12-22 test

Turning off per-sample shading and shrinking the scope's pixels barely moved
anything: combat was still 33-43 fps, and the scope pass went from 6.2 to
5.4 ms. **Combat is CPU-bound** (the engine running twice, or three times
with the scope). GPU-side savings (A, C) do not help. What is left:

- `scope_rate 2`, now the default.
- Culling, B: settings only, worth one test.
- Single-pass stereo, G.

## Phase 0 results: profiler and eye-difference probe (2026-12-22, 01:46 session)

Build 56A923E70355, `perf_profile 1`, `sps_probe 1`. The test covered the
dock area with water, combat, and the scope.

### Where the render thread's time goes

The profiler samples the render thread about 670 times a second, whether it
is working or waiting, so each share is a share of wall time. The figures
below are for the busiest 21 s window (34-39 fps, frames about 28 ms):

| Phase | Share | About | Notes |
|---|---|---|---|
| eye 0 engine pass | 29% | 8.1 ms | |
| eye 1 engine pass | 27% | 7.4 ms | the same work again: culling, entities, materials, D3D9 calls |
| scope pass | 13% | 3.8 ms average | about 7.5 ms on each frame it runs, every other frame |
| our overlays + eye copies | 1% | 0.3 ms | |
| everything else | 30% | 8.5 ms | game logic, physics (vphysics), waiting |

- Inside each eye pass:
  - engine.dll 17-22%, shaderapidx9 16-21%, DXVK's D3D9 front end (d3d9.dll) about 15%;
  - materialsystem 9-11%, client 8-19%, studiorender 6-8%;
  - **sinvr.dll 4.5-6.5%**.
- DXVK's worker thread (dxvk-cs) is only **14-19% busy**. The submit and queue
  threads are about 1%. The Vulkan side is not the limit.
- The most expensive spot in sinvr is `MaterialName()`, called from
  `Detour_Bind` on every material bind. It calls `GetName()` and checks the
  string every time. A cache keyed on the material pointer would remove it.
- The registry and file system calls in the eye passes (ZwOpenKeyEx,
  ZwCreateFile, ZwFlushBuffersFile) come from the probe itself. It writes its
  report inside eye pass 1, and every log line opens, flushes and closes
  `sinvr.log`. This is not a real per-frame cost.
- vgui calls SetCursorPos/GetCursorPos once per View_Render. That is about
  1-1.5% of the pass, and small.
- Quiet areas reach 61-90 fps. Some of them are **GPU-limited**: render takes
  4-6 ms, but submit and wait take 3-6 ms. Single-pass does not help there;
  resolution and MSAA are the levers.

### What differs between the eyes

- 71-99% of eye 1's draws match eye 0's draw for draw (same buffers,
  shaders, textures and order).
- In every matched draw, the only registers that differ are the camera ones:
  - **VS c2** (eye position), **c4-c7** (model-view-projection), **c8-c11**
    (view-projection) and **c12-c14** (model-view rows);
  - **PS c25** in nearly every draw, and PS c10 in some (eye position for
    fog or specular).
  - This is Source's standard layout. Bone registers differ in 1-9% of draws;
    those are mostly mismatched pairs.
- No draw is identical in both eyes ("same 0/N" in every segment).
- **No screen copies at all** (no StretchRect) in this level.
- About half of all draws near the water go to 1024x1024 targets:
  - the water reflection (about 640 draws; starts with the skybox);
  - the refraction (about 100-250 draws).
  - These are rendered again for each eye and again for the scope.
- The shadow-atlas draws (`engine/shadowbuild`) appear only in eye 0's pass.

### What single-pass is worth

- Removing eye 1's engine pass saves about **7 ms of a 28 ms combat frame**:
  roughly 36 fps to 48 fps. It will not reach 90 in combat on its own; the
  game logic, eye 0 and the scope remain.
- It is still the largest CPU saving available. Everything else found is
  under 1 ms each, except water in the scope pass.

## Single-pass design: record once, replay for eye 1 (inside DXVK)

### Rejected: multiview

- Multiview (render both eyes in one Vulkan pass) needs:
  - layered render targets;
  - multiview render passes;
  - pipeline keys that include the view mask (Vulkan's per-pass
    bit mask of which eyes to render);
  - a shader variant for every shader, with graphics pipeline library
    interaction;
  - array samplers for any per-eye texture.
- That is too invasive for this DXVK fork.

### Chosen: replay

The engine renders the scene once. Our DXVK fork keeps that pass's command
stream and plays it a second time for eye 1, on its own worker thread, which
has room to spare.

1. **Engine pass (eye 0):**
   - Render with eye 0's camera.
   - Widen the culling FOV so that everything eye 1 can see is drawn.
2. **Record:** sinvr tells DXVK when the pass starts and ends. DXVK:
   - flushes its current command chunk;
   - marks all D3D9 state dirty, so the recorded stream is self-contained;
   - keeps every chunk of the pass instead of discarding it after it runs.
3. **Eye 0 overlays and capture**, as now.
4. **Replay:** DXVK runs the kept chunks again into the same backbuffer.
   - This happens after eye 0 has been copied out.
   - Render targets do not need remapping. Water and monitor textures are
     simply re-rendered before they are sampled, as they are now.
5. **Eye 1 overlays and capture**, as now. Then mark all state dirty again.

#### The per-eye difference

The per-eye difference is a **clip-space correction on the vertex position**.
Constants are not rewritten.

- Every vertex shader, fixed-function shader included, gets one extra step at
  the end: `pos = Δ × pos`.
  - Δ comes from a small constant buffer, like DXVK's legacy clip-plane buffer.
  - Clip distances are computed before Δ, so the water clip plane stays
    correct.
- Δ is identity in the original pass. In the replay it is eye 1's value.
- sinvr sets Δ each time the engine loads a projection during the pass,
  using our existing projection hooks:
  - main view, refraction, viewmodel: `P1 × T(-e) × P0⁻¹`, where e is the eye
    offset in that view's camera space;
  - water reflection: the same e (Source's mirrored camera keeps its right
    vector);
  - 3D skybox: e/16 (sky scale), which is close to zero;
  - shadow atlas, monitors, identity or full-screen projections: identity,
    since they are the same for both eyes;
  - HUD ortho: eye 1's ortho × eye 0's ortho⁻¹. We already build both.
- These are not corrected, and are expected to be invisible at IPD scale:
  - specular and fog that read the eye position (VS c2, PS c25) keep eye 0's
    values;
  - CPU-built sprites and particles keep facing eye 0.

#### Replay safety work in DXVK

- Make command lambdas that move from their captures replay-safe. There are
  about 20 `mutable` lambdas in d3d9_device.cpp and d3d9_constant_buffer.cpp.
- Skip query begin/end in the replay. Source uses occlusion queries for glows.
- Restore each dynamic buffer's storage after the replay. The replay
  re-applies the pass's buffer renames, and later commands expect the
  current ones.
- Fall back to the normal second engine pass for that frame if anything
  unsupported appears in a recorded pass:
  - a GPU readback;
  - a device reset;
  - recording failed.
- A config key `single_pass` (off by default until tested) switches it off.

### Build phases (each one testable)

1. **Replay machinery, main view only.**
   - Record and replay, Δ for the main projection only.
   - Eye 1 shows the right image except sky, reflections and HUD.
   - Checks buffer restore, dirty state and fallback.
2. **Per-view Δ:** sky, water reflection and refraction, viewmodel, HUD
   ortho, identity views.
3. **Widened culling.** Measure the gain. Tidy the edge cases: monitors,
   the fade, menus (two-pass while a menu is up).

### Step 1 measured (2026-12-22, 04:02 session, ABI 2)

Same profiler as phase 0, ms per frame from each 21 s window's share times its
average frame time. Not the identical route, but both runs cover combat with
the scope.

| | Before (01:46, busiest window) | After (04:04, busiest window) |
|---|---|---|
| Frame | 28 ms, 36 fps | 19.6 ms, 51 fps |
| Eye 0 pass | 8.1 ms | 7.6 ms |
| Eye 1 pass | 7.4 ms | 0.02 ms (the replay runs on dxvk-cs) |
| Scope pass | 3.8 ms | 3.4 ms |
| Everything else | 8.5 ms | 8.3 ms |
| dxvk-cs busy | 14-19% | 18-29% |

- Combat: about **36 to 51 fps**. The plan predicted 48.
- Lighter play: 60-89 fps. Some intervals now spend 3-6 ms waiting on the
  GPU, so quiet areas are GPU-limited again.
- 12,567 frames single-pass, 0 replays skipped, 0 refused.
- What remains in combat: eye 0 about 7.5 ms, scope about 3.4 ms, and about
  8.3 ms of game logic, physics and waiting outside the passes. Single-pass
  cannot halve any of those.

### Step 1 as built (2026-12-22)

Phases 1 and 2 went in together. What changed from the plan:

- **HUD orthos are done now, not in phase 2.** For each Ortho call in eye 0's
  pass, sinvr runs its Ortho logic dry with the eye set to 1. Every side
  effect is skipped and the window eye 1 would get is captured. The real call
  then reads the projection before and after. It derives eye 1's ortho from
  the window change, and sends (eye 0's matrix, correction) to DXVK, up to 16
  pairs. DXVK checks these before analysing a view. Routed panels (captions,
  hints, full-screen effects) go through the same path.
- **Eye-to-eye transform from the engine's own view matrix.** The main view's
  VIEW load is caught during eye 0's pass, and eye 1's rotation is derived
  from it. The assumed axes are only a fallback. The heartbeat logs how far
  apart the two are.
- **Water reflection and refraction stay as eye 0 drew them** (other render
  targets are replayed unchanged). Fixed-function draws are not corrected.
- **Culling:** the engine's cull FOV is already symmetric and covers the
  wider of the two eyes plus cant and margin. So eye 0's pass already holds
  what eye 1 can see, apart from the 6 cm eye offset.
- **Safety:** used only when `d3d9.dll` exports `SinVRStereoVersion`. A
  skipped replay is logged; three of them turn it off for the run. If
  sinvr's side fails, eye 1 is rendered normally that frame.

Still to do: measure; then phase 3 (culling, and skipping non-backbuffer
draws in the replay, which saves GPU time).

### Quick wins to put in the same build

**Done:** the material cache. **Skipped:** cheap water. sinvr can only set
cvars through `ClientCmd`, which is queued. It takes effect next frame, in
every pass. Doing it per pass needs direct ConVar access.


- Cache the material classification by IMaterial pointer in `Detour_Bind`
  (sinvr's own hot spot).
- Cheap water in the scope pass: set `r_cheapwaterstart`/`r_cheapwaterend`
  to 0 just for that pass. This removes the reflection and refraction renders
  from the scope view, which near water are about half its draws.

## What the logs show

The source is the `frame time` heartbeat lines from the 2026-12-21 sessions:
`sinvr.log` and `sinvr.log.prev`.

| phase | quiet play | combat |
|---|---|---|
| render (both eye passes) | 7-11 ms | 14-25 ms |
| engine-other (game logic) | ~2 ms | 3-5 ms |
| submit + wait (SteamVR) | ~1 ms | up to ~8 ms |
| mirror (desktop window) | 0.0 ms | 0.0 ms |
| scope pass, when aiming through it | 6.2 ms avg | |

- The 90 Hz budget is 11.1 ms. Combat runs at 32-50 fps.
- Almost all of the cost is the eye passes. The desktop mirror costs nothing
  measurable.
- From DXVK's own log (`SinEpisodes_laa_d3d9.log`):
  - The machine has a **GTX 1080 Ti**.
  - Each eye is 2524x2468 with 4x MSAA.
  - `d3d9.forceSampleRateShading = True` runs the pixel shader once per
    *sample*: about 4x the pixel-shading work. Each eye is about 6.2 M
    pixels, so roughly 25 M shaded samples per eye.
  - That is a lot of fill rate for a 1080 Ti. Combat adds particles, smoke
    and muzzle flashes, which are alpha-blended overdraw, so the cost grows
    exactly where the slowdown is.
- **Likely GPU-bound.** With DXVK a GPU-bound frame shows up as the game
  thread waiting inside "render", once DXVK's frame queue is full. The
  heartbeat cannot tell CPU from GPU, so step 0 below settles it.
- DXVK's shader cache is working: 3008 shaders cached, graphics pipeline
  library on. So combat hitches are not shader compiles.

## The Tomb Raider guide, point by point

**1. Both eyes in one draw call (`stereo_dxvk`).** It does not port as it is.

- Tomb Raider draws the scene once and the proxy replays each draw for the
  second eye. SiN instead runs the whole Source render twice, once per eye
  (`RenderBothEyes` calls `View_Render` per eye). Culling, entity setup,
  sorting and draw submission are all paid twice.
- The SiN equivalent would be **single-pass stereo**:
  - Render once, with a culling frustum that covers both eyes.
  - Have the DXVK fork replay every scene draw into the second eye with that
    eye's vertex-shader matrices.
- This would remove nearly all of the second eye's CPU cost, more than
  Tomb Raider gained. It does not reduce GPU pixel work.
- Source-specific risks:
  - Which VS constant registers hold the view-projection and the eye
    position in SiN's shaders (to be confirmed).
  - Draws that need more than a matrix per eye: render-target passes
    (water, monitors, shadows), the 3D skybox, the viewmodel's own
    projection, and CPU-built sprites.
- **Verdict:** the biggest CPU lever, but a multi-session project. Do it only
  if step 0 shows the CPU is the limit.

**2. Frame end on its own thread (`xr_async_end`).** Little to gain here.

- It is OpenXR-only, and SiN uses OpenVR.
- The thing it removed, draining DXVK at submit, measures 0.2 ms here.

**3. DXVK's 60 fps cap.** Not present.

- SiN's DXVK profile only sets `memoryTrackTest`, and the launcher sets that
  itself.

## Step 0: measure (settings only, no code)

Play the same combat spot and compare the `frame time` lines after each
change, one at a time:

1. `dxvk_sample_rate_shading = 0`. Expected to be the biggest single GPU
   win. Costs some shimmer on grates and fences.
2. `vr_resolution_scale = 0.8`. If this helps a lot, the GPU is the limit.
3. `engine_portals_open_all = 0`.
   - The cfg's own note says forcing every portal open "draws the entire map,
     twice per frame", and that the default is meant to be 0.
   - The deployed cfg has it at 1.
4. `perf_level = 1`, then 2, then 3.
   - Level 2 drops the culling overrides; one measured frame drew 45% of
     objects that the engine had already culled.
   - Level 3 lets doorways cull again.

If 1 and 2 help and 3 and 4 do not, the GPU is the limit. If the reverse, the
CPU is.

## Code changes, ranked

### A. Scope pass at scope size (high value, small job)

- Today the scope pass renders the **whole** 2524x2468 MSAA frame (a third
  full render) and then keeps a 768x768 square out of the middle.
- Fixes:
  - Give the pass a 768x768 viewport (`CViewSetup` x/y/width/height) and crop
    that. This is about 10x fewer pixels: most of its GPU cost goes.
  - Optionally render it every other frame. A 4x scope picture updating at
    45 Hz is hard to notice, and it halves the ~6 ms average CPU cost.
  - Skip the viewmodel and the body in the scope pass (they are behind the
    lens anyway).
- Add `scope_resolution` (default 768) and `scope_rate` (1 = every frame,
  2 = every other frame) keys.

### B. Culling defaults (medium value, small job)

- Depending on step 0, ship `perf_level` 1 or 2 and `engine_portals_open_all
  0` as defaults.
- The heartbeat's `stereo frustum:` line already checks that nothing in view
  is culled.

### C. Cheaper anti-aliasing (medium value, small job)

- If sample-rate shading is the cost, offer a middle ground: 2x MSAA with
  sample shading, or 4x MSAA without it plus alpha-to-coverage for
  alpha-tested surfaces (if the DXVK fork can force it).
- Make it a menu choice ("Edge quality") with the trade-off spelled out.

### D. The mod's own per-frame cost (small value, needs measuring)

- Add a timer around our hooks and overlays:
  - draw probe / `Detour_Bind` (runs on every material bind);
  - `Detour_PaintTraverse`;
  - the three ImGui HUD textures, which are redrawn every frame while
    visible;
  - the body, hands and grenades.
- Redraw the HUD textures only when their numbers change.
- Expected under 1 ms in total, but it is ours to cut.

### E. More CPU threads (low value)

- Source 2004 renders on one thread; this engine has no `mat_queue_mode`.
- DXVK already moves the D3D9 to Vulkan work onto its own worker thread.
- The SteamVR submit and the mirror are already near zero.
- There is nothing big left to move onto another thread without
  single-pass stereo.

### F. Desktop mirror (no value)

- It already presents one eye, scaled into a small window, and costs 0.0 ms.
- A lower mirror refresh rate would save one small GPU blit per frame. Not
  worth the risk.

### G. Single-pass stereo (highest CPU value, large project)

- See guide point 1. Only if the CPU is the limit after A to C.
- Start with a probe:
  - Log the VS constant uploads around one eye pass, to find the
    view-projection and eye-position registers.
  - Count how many draws are render-target passes versus backbuffer scene
    draws.

## Suggested order

1. Step 0 tests: one session, no build.
2. A (scope).
3. B and C, using what step 0 showed.
4. D.
5. G, only if still CPU-bound.
