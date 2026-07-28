# P5R_VR Agent Context

Last comprehensive handoff update: 2026-07-28, after the
`EEEEEEEEEEEEE` top-level camera/visibility coordinator success.

This file is intentionally verbose. It is the primary handoff for a new Codex
thread. Read it before changing `main.cpp`.

## Project Goal

Build a careful, step-by-step Persona 5 Royal DirectX 11 VR camera mod.

The output artifact is:

```text
x64/Release/P5R_VR.dll
```

It is injected into the game. The project has just crossed an important
boundary: simulated headset yaw can now drive the visible camera and the
game's object visibility lifecycle together.

The next phase is no longer "find the CPU-side culling owner." That part has a
known-good baseline. The next phase is to convert the successful simulated
180-degree yaw experiment into the foundation for a real 6DOF VR camera:

1. Real headset yaw, pitch, and roll.
2. Real headset positional offsets.
3. Correct stereo view/projection output.
4. Stable object visibility for NPCs and static 3D meshes across headset
   motion.
5. Controlled comfort and scale behavior that does not fight the native game
   camera.

## Read These Files First

```text
AGENTS.md
main.cpp
DebugLog.cpp
DebugLog.h
x64/Release/KAI_VR.log
```

After each user run, always inspect:

```text
x64/Release/KAI_VR.log
```

Confirm the log's `[BUILD]` line before interpreting any visual result.

## Current Executive Status

The original simulated-yaw culling problem is solved in the current build.

User-confirmed result for `EEEEEEEEEEEEE`:

```text
Everything is stable visually.
The camera rotates 180 degrees.
There is no object culling.
NPCs and static meshes remain visible throughout the camera view.
```

The successful control point is:

```text
Persona5Royal.exe+0x17B160
```

This is the top-level camera/visibility coordinator. It is the earliest
coherent camera-specific boundary found below its broad general main-loop
caller:

```text
Persona5Royal.exe+0x1BB6BC
```

The current successful build writes a simulated row-vector yaw into each active
camera manager's source matrix before calling the original `+0x17B160`, holds
that source yaw through the entire coordinator call, then restores the exact
native matrices at coordinator return.

That timing is the key difference from earlier builds.

Earlier attempts mutated downstream camera/render packet data or lower camera
manager internals. Those paths could rotate the visible view, or could move an
apparent rejection boundary, but they were too late or too fragmented for the
native scene-list producer to repopulate NPCs and static meshes correctly.

The `EEEEEEEEEEEEE` build gives the engine's own camera update and visibility
list production the simulated yaw at the owner boundary where both systems
still agree about the same camera state.

## Golden Baseline

Current source:

```text
main.cpp
```

Current build ID:

```text
KAI_TOP_LEVEL_CAMERA_VISIBILITY_COORDINATOR_17B160_UPSTREAM_SOURCE_YAW_180_BOTH_MANAGER_SLOTS_HOLD_THROUGH_MANAGER_UPDATES_AND_VISIBILITY_LIST_PRODUCTION_EXACT_RESTORE_AT_COORDINATOR_RETURN_SINGLE_SWEEP_NO_MATRIX_A_NO_CPU_D0_HOOK_NO_BUILDER_HOOK_NO_186AF0_HOOK_NO_186EEF_PATCH_NO_LIFECYCLE_FACTORIAL_NO_SCENE_LIST_SAMPLER_NO_GATE_FORCING_NO_TRAVERSAL_LOOP_HOOK_NO_BRANCH_PATCH_NO_F3_2026-07-28_EEEEEEEEEEEEE
```

Current DLL:

```text
Path: x64/Release/P5R_VR.dll
Timestamp: 2026-07-28 12:28:16 PM
Size: 38,466,048 bytes
SHA256: 5EFEE09C62EF33C8C38D7AA586815A3FF6EDD9B0208BD8A3DDFBAA7295B01B87
```

Current success log:

```text
Path: x64/Release/KAI_VR.log
Timestamp: 2026-07-28 12:42:05 PM
Size: 79,492 bytes
SHA256: 871D2F89A21587A9CFC753089DCC615C0649D207CDCF2516169CE8003785A4AC
```

Archived success log:

```text
x64/Release/KAI_VR_EEEEEEEEEEEEE_TOP_LEVEL_COORDINATOR_SOLVED_NO_CULLING.log
SHA256: 871D2F89A21587A9CFC753089DCC615C0649D207CDCF2516169CE8003785A4AC
```

## Current Successful Mechanics

The successful hook is installed by the existing scene-list coordinator hook
path:

```text
HookSceneListCoordinator()
```

The hook target is:

```text
Persona5Royal.exe+0x17B160
```

The install validates the expected prologue bytes before installing MinHook:

```text
48 89 5C 24 08 57 48 83 EC 60
```

The hook reads the active camera manager slots from the global table:

```text
Global table:             Persona5Royal.exe+0x252E320
Manager slot base:        table+0x90
Manager slot count:       2
Slot 0 pointer:           table+0x90
Slot 1 pointer:           table+0x98
Manager source pointer:   manager+0x10
Source view matrix:       source+0x20
```

For each non-null manager source, the hook:

1. Reads the 4x4 row-vector view matrix at `source+0x20`.
2. Computes a yawed view matrix using the exact-inverse method.
3. Preserves the camera world position.
4. Writes the yawed source matrix before the original `+0x17B160` call.
5. Calls the original coordinator.
6. Restores the exact native matrix at return if the bytes still match the
   hook's yawed matrix.
7. Leaves the engine's state alone if the engine superseded the bytes.

The success log reported:

```text
[TOP-LEVEL-CAMERA-COORDINATOR-HOOK] Install OK
IncludesManagerUpdatesAndVisibilityListProduction=YES
ExactRestoreAtReturn=YES
```

The sampled yaw writes covered both manager slots:

```text
ManagerSlot=0
ManagerSlot=1
```

The sampled sweep reached:

```text
0 degrees
45 degrees
90 degrees
135 degrees
180 degrees
```

Every sampled write reported:

```text
SupersededByEngine=NO
MatrixA=DISABLED
NativeBuilderHook=DISABLED
Lower186AF0Hook=DISABLED
Boundary186EEFPatch=DISABLED
WorldCameraPositionPreserved=YES
```

The active upload source stayed stable:

```text
[UPLOAD-SOURCE] SameResource=YES SameSrcData=YES SameReturn=YES
```

## Why This Solved Culling

The project previously treated the bug as three related symptoms:

1. Visible camera yaw.
2. NPC/static-mesh rejection boundary.
3. Visibility reactivation for objects that were already culled.

The failing builds showed that the first two could be faked downstream, but
the third could not.

The important lesson:

```text
Visibility reactivation is not just a render-matrix problem.
It depends on when the native scene-list producer sees the camera state.
```

The old weighted 25/75 Matrix A builds appeared to move a rejection boundary,
but objects that had already been removed were not inserted again. That meant
the mutation reached pruning or render submission, not the upstream population
lifecycle.

The successful `+0x17B160` hook works because the modified camera source is
visible to the native code while it performs the whole coherent frame phase:

```text
+0x17B160 coordinator
  -> reads both camera managers
  -> calls/updates the manager camera path
  -> runs subsequent visibility/list production
  -> downstream render traversal consumes already-correct lists
```

In short:

```text
The solved build does not disable culling.
It feeds simulated yaw into the same upstream camera state that native culling
and list population already trust.
```

## Current Important Source Switches

The successful baseline has only one active yaw mutation family:

```cpp
constexpr bool kEnableTopLevelCameraCoordinatorYawProbe = true;
```

Important disabled switches:

```cpp
constexpr bool kEnablePackedSimulatedYawWriteProbe = false;
constexpr bool kEnablePackedSimulatedYawOwnerSourceWriteProbe = false;
constexpr bool kEnablePackedSimulatedYawCopiedDestinationRestoreProbe = false;
constexpr bool kEnableCpuD0BlockCopyHook = false;
constexpr bool kEnableActiveCameraBuilderSourceMatrixYawProbe = false;
constexpr bool kEnableUpstreamWholeCameraManagerUpdateYawProbe = false;
constexpr bool kEnableUpstreamCameraManagerPostBuilderSourceYawProbe = false;
constexpr bool kEnableUpstreamCameraManagerPostRestoreBoundaryYawProbe = false;
constexpr bool kEnableUpstreamCameraManagerLifecycleFactorialSurvey = false;
constexpr bool kEnableSceneListCoordinatorPrePostRootBufferSampler = false;
```

The current success deliberately leaves all of these disabled:

```text
Matrix A mutation
CPU D0 copying hook
native active-camera builder source hook
lower +0x186AF0 camera-manager hook
+0x186EEF exact boundary patch
lifecycle factorial snapshots
scene-list samplers
dirty forcing
direct frustum writes
traversal hooks
render gates
alternate cull writes
culling branch patches
F3
```

Do not re-enable old camera/culling probes while bringing up 6DOF unless there
is a specific reason. The clean baseline is valuable because it proves that
`+0x17B160` alone is enough for yaw, culling, and reactivation.

## Current Simulated-Yaw Timing

Current constants:

```cpp
constexpr DWORD kPackedSimYawWarmupMs = 5000;
constexpr DWORD kPackedSimYawPhaseMs = 8000;
constexpr DWORD kPackedSimYawSweepMs = 6000;
constexpr float kPackedSimYawTargetDegrees = 180.0f;
```

For the top-level coordinator build:

```text
5 seconds: native warmup
6 seconds: smooth 0 -> 180 degree simulated yaw
then:      indefinite hold at 180 degrees
```

There is only one active phase after warmup:

```text
TOP_LEVEL_COORDINATOR_SOURCE_YAW_180
```

This simulated yaw is a stand-in for future headset yaw. It is not controller
input.

## Operating Rules

- Keep F3 disabled.
- Keep hardware breakpoints disabled.
- Keep page guards disabled.
- Do not install broad VEH tracing.
- Do not hook the traversal-loop entries at `+0x1E13E0/+0x1E18C0`.
- Do not reintroduce broad or all-thread matrix-source tracing.
- Keep runtime mutation narrow, reversible, and tied to one hypothesis.
- Validate original bytes before installing any code patch.
- Restore every installed code patch or held memory state on shutdown.
- Never hard-code runtime pointers copied from a log. They change each run.
- Prefer static disassembly and passive, sampled runtime diagnostics.
- Keep `main.cpp` edits scoped. Do not refactor unrelated systems.
- Use `KAI_Log` from `DebugLog.cpp` / `DebugLog.h`.
- Build `Release|x64`.
- After each user run, inspect `x64/Release/KAI_VR.log`.
- Confirm the log's `[BUILD]` line before interpreting any result.
- Keep the current simulated 180-degree yaw unless the user asks otherwise.
- Treat simulated yaw as a headset-yaw stand-in, not controller input.
- Do not bring back FOV/projection widening unless explicitly requested.
- Do not edit this `AGENTS.md` by default. The user explicitly requested this
  update. Future threads should update it only when asked.

Approved build command:

```powershell
& 'C:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\amd64\MSBuild.exe' P5R_VR.sln /p:Configuration=Release /p:Platform=x64 /m
```

Full rebuild if genuinely needed:

```powershell
& 'C:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\amd64\MSBuild.exe' P5R_VR.sln /t:Rebuild /p:Configuration=Release /p:Platform=x64 /m
```

## Next Phase: 6DOF Bring-Up

The next thread should treat the current simulated-yaw build as the golden
baseline and progress in small, testable stages.

Recommended stage order:

1. Preserve the current `+0x17B160` source-matrix owner hook.
2. Replace the internal simulated yaw scalar with a real or stubbed HMD yaw
   value while keeping pitch, roll, and translation at zero.
3. Add HMD pitch and roll only after yaw remains visually stable and culling
   remains fixed.
4. Add HMD positional translation after rotational 3DOF is stable.
5. Add stereo eye offsets and projection handling only after monoscopic 6DOF
   camera state is coherent.
6. Revisit comfort, scale, recentering, near/far clip, and camera collision
   behavior after the core transform is correct.

The highest-value first implementation change is likely to generalize the
current yaw builder into a headset pose application function:

```text
native source view matrix
  -> apply HMD orientation around native camera world position
  -> optionally apply HMD local-space translation
  -> write result to source+0x20 for both manager slots
  -> hold through +0x17B160
  -> restore at return
```

Do not move this work back down to the packed D0 upload, Matrix A, or final
D3D upload path. Those are render/submission layers and were not sufficient
for native visibility.

## 6DOF Transform Guidance

The current working matrix method is row-vector view-matrix based. It
reconstructs the native camera world transform from the source view matrix,
applies the simulated orientation, then rebuilds the view matrix while
preserving the intended world position.

For 6DOF:

- Start by preserving the current row-vector convention.
- Keep world-position preservation for rotation-only tests.
- When adding HMD translation, apply it in camera-local space, then rebuild
  the view matrix from the adjusted world transform.
- Keep left/right/up/forward basis vectors orthonormal.
- Avoid mixing row-major math with column-vector assumptions.
- Avoid composing pitch/roll into the old Matrix A path. That path produced
  roll/upward camera errors in earlier experiments.
- Be careful with native pitch. The game may already have camera pitch from
  the right stick or scripted camera behavior; HMD pitch should layer on top
  of the native source state, not replace it blindly.
- Maintain an explicit recenter concept once real HMD data is introduced.

The current helper to study and generalize:

```text
BuildYawedActiveCameraSourceViewMatrix(...)
```

The current hook location to keep:

```text
HookSceneListCoordinator()
```

## Expected 6DOF Test Matrix

Each new capability should be tested with the user watching for both camera
behavior and visibility behavior.

Suggested first tests:

```text
Test A: current 180-degree simulated yaw baseline
  expected: no culling, correct visible yaw, stable controls

Test B: real/stub HMD yaw only
  expected: same as baseline, but yaw source is external pose

Test C: HMD yaw + pitch
  expected: vertical look changes correctly, no roll contamination, no culling

Test D: HMD yaw + pitch + roll
  expected: roll behaves only as intended, no axis swap, no culling

Test E: HMD orientation + small local translation
  expected: position parallax without camera axes swapping, no culling

Test F: larger translation stress test
  expected: identify comfort/collision/clipping issues separately from culling
```

The user has previously noticed when camera controls become axis-swapped. Any
build that causes "right stick up/down moves camera forward/back and slightly
rolls the view" is mixing matrix spaces incorrectly and should be backed out
to the last known-good coordinator-source transform.

## Current Success Criteria

For the next phases, a build is successful only if all of these remain true:

```text
visible camera follows the intended headset pose
NPCs remain visible whenever inside the camera view
static 3D meshes remain visible whenever inside the camera view
objects can disappear when truly outside the view
objects can reappear when brought back inside the view
camera controls do not swap axes
no roll appears unless roll is intentionally applied
no severe stutter or crash
```

Do not call a build successful if it only prevents objects from disappearing.
That may be a prune bypass or force-visible hack. The current good behavior is
better: native culling remains alive, but it is fed the correct upstream camera
state.

## Historical Findings To Preserve

The rest of this file documents old paths. They are not the current target,
but they explain why the successful upstream hook matters and why future work
should not drift back downstream.

## Packed Owner And GPU Upload Chain

Known packed chain:

```text
CPU owner object
  -> owner+0x00B0 copied at +0x21F1C9
  -> return +0x21F1CE
  -> size 0xD0
  -> submit kind 2
  -> upload scratch/submission area
  -> DeferredUpdateSubresource return +0x2ADCE3
  -> selected 0x1C00 GPU upload
```

Sibling blocks:

```text
owner+0x0030 size 0x80  kind1/manager branch
owner+0x00B0 size 0xD0  kind2 visible camera packet
owner+0x0180 size 0xC0  kind3
owner+0x02A0 size 0x50  kind9
```

Known owner flag word:

```text
owner+0x3B4
```

Known bits:

```text
kind1  0x002
kind2  0x004
kind3  0x008
kind4  0x010
kind5  0x020
kind6  0x040
kind9  0x200
kind10 0x400
kind11 0x800
kind12 0x1000
```

Important conclusions:

- Kind2 owner data is a stable visible-camera/render packet control point.
- Owner-source mutation is sufficient for visible yaw in some builds.
- The copied temp packet does not need a second yaw write.
- Double-mutating owner source and copied temp packet can double-transform.
- Kind3 owner `+0x0190` did not fix culling.
- Kind3/kind9 dirty forcing did not reactivate missing objects.
- Broad kind2+kind3 mutation broke transforms/materials in older tests.
- Matrix A and final GPU upload paths are downstream of the now-proven
  coordinator visibility fix.

## Matrix A Versus Builder History

The old `GGGGGGGG` reproduction established:

```text
Matrix A effect
  -> whole-scene apparent culling boundary moved
  -> static 3D meshes and NPCs moved together
  -> visible camera orientation was wrong, typically roll/upward

Builder/native source effect
  -> visible camera yaw was correct
  -> NPC/dynamic culling followed more readily
  -> static mesh culling did not fully follow by itself
```

The `YYYYYYYY` factorial test used:

```text
BUILDER_YAW_ONLY
MATRIX_A_YAW_ONLY
BUILDER_PLUS_MATRIX_A_SAME_SIGN
BUILDER_PLUS_MATRIX_A_OPPOSITE_SIGN
```

User report:

- `BUILDER_YAW_ONLY` produced correct view yaw but not the full culling effect.
- `MATRIX_A_YAW_ONLY` produced a usable view rotation but not the full effect.
- Only `BUILDER_PLUS_MATRIX_A_SAME_SIGN` moved the full culling boundary.
- The full same-sign composition still rotated the visible view incorrectly.

The `ZZZZZZZZ` weighted test used:

```text
builder 25 / Matrix A 75
builder 50 / Matrix A 50
builder 75 / Matrix A 25
builder 100 / Matrix A 100 positive control
```

User report:

- Builder 25 / Matrix A 75 appeared to align the moving culling boundary with
  correct simulated yaw.
- Builder 75 / Matrix A 25 also appeared to align them.
- The behavior was one-way.
- Objects were culled as they left the camera view.
- Objects already culled did not become visible when they came back into the
  camera view.

Final interpretation after `EEEEEEEEEEEEE`:

- The weighted composition was an informative partial success, not the final
  solution.
- Matrix A was probably moving downstream render/submission data enough to
  mimic a moving rejection boundary.
- The absence of reactivation proved that the native scene-list producer had
  not received the simulated camera at the right lifecycle point.
- The top-level `+0x17B160` hook supersedes the 25/75 approach for future work.

## Dirty-Flag Reactivation Test

The `AAAAAAAAA` build held 25/75 constant and tested owner dirty bits:

```text
Phase 1: no dirty forcing
Phase 2: kind3 bit 0x008
Phase 3: kind9 bit 0x200
Phase 4: both bits 0x208
```

Flag word:

```text
owner+0x3B4
```

Representative successful write:

```text
Before=0x00000006
DirtyBit=0x8
After=0x0000000E
```

The log recorded thousands of successful forced writes in the expected phases.

User report:

```text
all phases looked the same
culled objects stayed invisible
objects did not become visible when the camera returned to them
```

Conclusion:

- Kind3/kind9 packet submission refresh is not the visibility reactivation
  mechanism.
- Do not retest owner `+0x3B4` bits `0x008`, `0x200`, or `0x208` unless a new
  upstream reason appears.

Preserved log:

```text
x64/Release/KAI_VR_AAAAAAAAA_DIRTY_FLAGS_NO_REACTIVATION.log
```

## Real Controller Versus Simulated Findings

The real-controller baseline was valuable because actual controller yaw
correctly drove the game's native camera and visibility lifecycle.

Preserved paired logs:

```text
x64/Release/KAI_VR_RRRRRRR_FIX_REAL_CONTROLLER_BASELINE.log
x64/Release/KAI_VR_SSSSSSS_MATCHED_SIMULATED_YAW.log
```

The old wide owner/linked-object census did not reveal a stable changed linked
target:

```text
StableChangedLinkedTargets=0
```

Later focused source-object work found:

```text
real controller changes active-camera source frustum planes
  source+0x0B0..+0x10F
derived geometry continues through about +0x18F

simulated native builder yaw regenerates that same local frustum family
  but static culling still did not fully follow
```

Final interpretation after `EEEEEEEEEEEEE`:

- The missing piece was not simply "source object lacks frustum planes."
- It was not enough to regenerate local camera/frustum fields inside the lower
  camera builder.
- The source needed to be yawed before the complete coordinator consumed it for
  manager updates and visibility/list production.

Relevant logs:

```text
x64/Release/KAI_VR_LLLLLLLL_REAL_CONTROLLER_SOURCE_OBJECT_FRUSTUM_FAMILY_BASELINE.log
x64/Release/KAI_VR_MMMMMMMM_SIM_BUILDER_REGENERATES_FULL_LOCAL_FRUSTUM_STATIC_CULL_UNCHANGED.log
```

## Coordinator And Scene-Phase Findings

Important coordinator results:

```text
+0x17B160
  top-level camera/visibility coordinator
  exactly one broad caller around +0x1BB6BC
  owns two camera manager updates before visibility/list phases
  current successful simulated yaw hook point

manager 0 +0x080/+0x100
  duplicate transient frame/allocation pointers
  not coherent camera/frustum blocks

+0x15567B0
  forwards manager once
  does not meaningfully read manager fields in the tested path

+0x139BF40
  time-based camera effects path

manager+0x30 forward
  feeds local +0x1CE910 camera geometry
  not the missing global culling owner
```

Preserved logs:

```text
x64/Release/KAI_VR_NNNNNNNN_17B160_SINGLE_COORDINATOR_TWO_MANAGER_UPDATES_BEFORE_VISIBILITY_PHASES.log
x64/Release/KAI_VR_OOOOOOOO_REAL_CONTROLLER_MANAGER0_ONLY_0080_0100_DUPLICATE_TRANSIENT_POINTERS.log
x64/Release/KAI_VR_PPPPPPPP_DUPLICATE_TRANSIENT_LINK_IS_FRAME_DATA_CALLBACK_MATRIX_PATH_REMAINS.log
x64/Release/KAI_VR_QQQQQQQQ_PREUPDATE_NO_MANAGER_FIELD_ACCESS_MATRIX_HELPER_IS_CAMERA_EFFECTS_SINGLE_FORWARD_CALL_REMAINS.log
x64/Release/KAI_VR_RRRRRRRR_MANAGER_FORWARD_IS_SLOT30_LOCAL_CAMERA_GEOMETRY_BRANCH_CLOSED.log
```

Post-camera static mapping:

```text
+0x1A6550
  mapped post-camera root combining visibility-table fields with repeated
  node construction
  later callback mapping classified its callbacks as render-state/phase work

+0x1A19A0
  broad frame/device work

+0x1B7D80
  no-op in the mapped body

+0x1B8080
  stub that selects indexed queue and jumps to +0x1B8160

+0x1B80A0
  stub that selects indexed queue and jumps to +0x1B85B0
```

Preserved logs:

```text
x64/Release/KAI_VR_SSSSSSSS_FIX_POST_CAMERA_PHASE_MAP_SUCCESS.log
x64/Release/KAI_VR_TTTTTTTT_1A6550_RENDER_PHASE_BLUEPRINT_CLOSED.log
x64/Release/KAI_VR_UUUUUUUU_SCENE_LIST_STUBS_RESOLVE_1B8160_1B85B0_AND_WRAPPER_CALLBACKS.log
x64/Release/KAI_VR_BBBBBBBBB_SCENE_LIST_QUEUE_CALLBACK_STATIC_MAP.log
```

## Queue And Callback Map

The `BBBBBBBBB` static map completed:

```text
[COORDINATOR-SCENE-LIST-QUEUE-CALLBACK-MAP] Complete Targets=6 NoHooks=YES NoWrites=YES
```

Targets:

```text
+0x1B8160 SceneListQueueAccept
+0x1B85B0 SceneListQueueFinalize
+0x1F47A0 SceneListWrapperCallbackC
+0x1F48C0 SceneListWrapperCallbackA
+0x1F4910 SceneListWrapperCallbackB
+0x1F4990 SceneListWrapperCallbackFinalize
```

### `+0x1B8160` Is Generic Ring-Queue Enqueue

Important queue fields:

```text
queue+0x00   counter/index
queue+0x10   second counter/index
queue+0x20   producer position used for slot reservation
queue+0x38   synchronization object
queue+0x40   wait/semaphore-like object
queue+0x78   ring slot storage pointer
queue+0x80   capacity/mask basis
```

Important behavior:

- Computes a ring slot with capacity masking.
- Ring slot stride is `0x40`.
- Waits/retries when the slot is not available.
- Uses `+0x29EE70`, `+0x29EF20`, and `+0x29ECD0` synchronization helpers.
- Copies a complete `0x40`-byte item from `rdx` into the reserved slot.
- Publishes the slot with an `sfence` and a final slot header write.
- Contains no matrix operations.
- Contains no bounds comparisons.
- Contains no object-frustum acceptance branch.

Conclusion:

```text
+0x1B8160 is transport/synchronization, not the visibility decision
```

Do not patch its queue-full branches as a culling experiment.

### `+0x1B85B0` Is Queue Drain/Finalize Synchronization

Important behavior:

- Signals or checks the queue synchronization object.
- Compares `queue+0x10` against `queue+0x20`.
- Waits in a loop until the counters match.
- Uses the same synchronization helpers as `+0x1B8160`.
- Contains no object-list insertion and no culling math.

Conclusion:

```text
+0x1B85B0 waits for queue completion; it is not a visibility rebuild
```

### `+0x1F47A0` Is Root `+0x28` Pruning/Collapse

Important fields:

```text
root flags                [root+0x00]
root list head            [root+0x28]
node next link            [node+0x30]
node payload/classifier   [node+0x40]
payload fields            +0x08 / +0x14 / +0x18
```

Important behavior:

- Tests global bit `0x40000`.
- Reads root mode bit `0x20000000`.
- Walks the list at `root+0x28` through `node+0x30`.
- Depending on the mode bit, tests payload `+0x14` or payload `+0x08`.
- Uses payload float `+0x18` as a comparison/key while collapsing links.
- Rewrites `node+0x30` and/or `root+0x28`.
- If root flag bit 0 is set, calls `+0x1F4600`.
- Clears the high root flag bit with `and [root], 0x7FFFFFFF`.

This callback removes/collapses nodes. It does not create a new node or scan
the world for objects that are currently absent.

### `+0x1F48C0` Is Root `+0x18` Pruning

Important fields:

```text
root list head            [root+0x18]
node next link            [node+0x28]
node payload/classifier   [node+0x40]
payload counters/flags    +0x08 and +0x0C
```

Important behavior:

- Walks `root+0x18` through `node+0x28`.
- Removes a node when both payload `+0x08` and payload `+0x0C` are zero.
- Rewrites the previous link or `root+0x18`.
- Clears the high root flag bit.
- Performs no insertion.

### `+0x1F4910` Is Root `+0x28` Pruning

Important fields:

```text
root list head            [root+0x28]
node next link            [node+0x30]
node payload/classifier   [node+0x40]
payload field             +0x0C
```

Important behavior:

- Walks `root+0x28` through `node+0x30`.
- Removes nodes whose payload `+0x0C` is zero.
- Rewrites the previous link or root head.
- If root flag bit 0 is set, calls `+0x1F4600`.
- Clears the high root flag bit.
- Performs no insertion.

### `+0x1F4990` Is Broad Render/Traversal Phase Orchestration

Important calls include:

```text
+0x1A9420
+0x1A6880
+0x1E15A0
+0x1A6890
+0x1E1390
+0x1A9860
+0x1A9520
+0x1E1890
+0x1A96E0
+0x1A96F0
+0x1E1850
+0x1A6CA0
+0x1A7350
+0x1E1100
+0x1A1050
+0x1A2600
+0x1A3760
+0x21AA80
+0x2195E0
+0x21F710
+0x21AD50
```

Conclusion:

- `+0x1F4990` schedules render/traversal phases over populated lists.
- It is downstream of the successful `+0x17B160` camera state.
- Do not patch its historical `test al / je` branches just because they
  surround traversal calls.

## Draw Traversal And Command-Stream Findings

Known downstream path:

```text
scene/list population
  -> traversal loop +0x1E13E0
  -> traversal loop +0x1E18C0
  -> non-null node command stream
  -> +0x1F57E0 command submit
  -> callback pointer at command cursor
  -> deferred draw
```

Known draw stacks:

```text
+0x2B0B8E <- +0x1F71FB <- +0x1F57F8 <- +0x1E1492 <- +0x1F4B87 <- +0x1B8768
+0x2B0B8E <- +0x1F71FB <- +0x1F57F8 <- +0x1E1930 <- +0x1F4AE8 <- +0x1B8768
```

Important conclusion:

- These streams contain surviving work.
- Missing objects were absent before this stage in older failed builds.
- Patching traversal consumers is too downstream.
- Direct entry hooks at `+0x1E13E0/+0x1E18C0` previously crashed.

Do not hook those entries again.

## Descriptor/Bounds Layer Findings

The descriptor/list/bounds-builder family was extensively mapped:

```text
+0x18CB0A..+0x18D2FC
+0x190C00 DescriptorLinkCopy
+0x190E30 DescriptorCloneOrCreate
+0x1910F0 BatchOwnerDescriptorLink
+0x191280 BatchOwnerGroupPopulate
+0x191580 DescriptorLookupOrAppend
+0x191880 DescriptorUnlinkOrAdopt
+0x192100 DescriptorFind
+0x192300 BatchOwnerDescriptorCount
+0x192400 DescriptorAllocate
+0x192D10 DescriptorCreateInitial
+0x192FC0 BatchOwnerDescriptorCreate
+0x193130 DescriptorCreateRecursive
+0x19A710 DescriptorMatrixBoundsBuild
+0x200690 BatchOwnerBuild
```

The narrow runtime hook at `+0x18CB0A` installed but recorded zero calls during
active gameplay captures.

Interpretation:

- This family is likely construction-time descriptor/bounds deduplication.
- It is real, but not the hot per-frame visibility path.
- The current `+0x17B160` success means this layer does not need to be reopened
  for yaw/culling unless a later 6DOF translation problem specifically points
  back to bounds.

Preserved log:

```text
x64/Release/KAI_VR_JJJJJJJJ_DESCRIPTOR_SOURCE_INSTALLED_ZERO_CALLS_CONSTRUCTION_TIME_PATH.log
```

## Alternate Visibility Table Findings

Global table:

```text
Persona5Royal.exe+0x252E320
```

Known active slots:

```text
index 0 camera slot = table +0x0BF8
index 1 camera slot = table +0x0C00
index 0 list slot   = table +0x2420
index 1 list slot   = table +0x2428
```

Known cull-like areas:

```text
+0x1A5700 setup
+0x1A59F3 first object/bounds loop
+0x1A5D22 second object/bounds loop
+0x1AB960 helper
camera+0x0A0 direction
camera+0x0B0 center/source position
camera+0x110 range
camera+0x120 helper matrix family
```

What was proven:

- The table is camera-adjacent and mechanically writable.
- Table row writes succeeded.
- Cull-entry row writes succeeded.
- Combined row writes succeeded.
- Ten force-visible branch NOPs installed successfully.
- These did not stop primary object culling.
- The broad branch patch changed brightness/lighting.

Interpretation:

- Auxiliary visibility, lighting, shadow, reflection, or classification path.
- Not the primary scene-list repopulation source.
- Do not re-enable these writes or branch patches for normal 6DOF bring-up.

## Primary Visibility Cache Findings

Mapped branch/store sites:

```text
+0x21436E
+0x2143E5
+0x214409
+0x214585
```

Historical force-accept/cache-store patches installed and did not stop object
culling.

Active camera slot row writes at:

```text
camera+0x040/+0x050/+0x060/+0x070
```

also did not solve culling.

Keep these as evidence, not current mutation targets.

## Render Entry/Gate Findings

Historical tested families include:

```text
+0x19C6B4 render-item skip predicate
+0x19C519/+0x19C57E render-object gate branches
+0x1D47A4 force predicate true
+0x19C68E early flag skip
+0x19C8E2 deeper builder gate
+0x19CA16 first command append skip
```

Outcomes:

- No primary culling fix.
- Some tests changed materials, textures, lighting, or render classification.
- These are downstream or the wrong layer.

Do not re-enable by default.

## FOV And Projection Findings

FOV/projection widening was explicitly tested.

Results:

- Visible FOV did not reliably change in the desired way.
- Object culling did not change.
- One build moved the camera pivot/off-center.
- Final D3D upload mutation did not solve CPU culling.

Do not return to FOV/projection widening unless the user explicitly asks or
the stereo projection phase has arrived. When stereo work begins, treat
projection as a separate render-stage problem and keep the successful upstream
camera/visibility source hook intact.

## Crash And Stability History

Known dangerous families:

- F3 hardware-breakpoint tracing froze or paused the game.
- All-thread matrix-source watch was crash-prone.
- Persistent page guards crashed/exited after arming.
- Direct traversal-loop entry hooks crashed before useful samples.
- Broad active cull-entry hooks crashed in some builds.
- Broad row mutation broke transforms/materials.
- Some broad patches caused severe stutter.

The current `EEEEEEEEEEEEE` build is healthy and narrow:

- No F3.
- No hardware breakpoints.
- No page guards.
- No traversal-loop hook.
- No queue runtime hook.
- No culling branch patch.
- No packed dirty forcing.
- No final upload mutation.
- No Matrix A mutation.
- No lower camera-manager hook.
- Only the top-level coordinator source-yaw hook is active.

## Important Preserved Logs

Most important current success log:

```text
x64/Release/KAI_VR_EEEEEEEEEEEEE_TOP_LEVEL_COORDINATOR_SOLVED_NO_CULLING.log
```

Recent decisive historical logs:

```text
x64/Release/KAI_VR_GGGGGGGG_MATRIX_A_RIGHT_STATIC_CULL_WRONG_VIEW_MATRIX_B_RIGHT_VIEW_WRONG_STATIC_CULL.log
x64/Release/KAI_VR_HHHHHHHH_POST_COPY_RESTORE_4_OF_4_STATIC_CULL_LOST_CULL_CONSUMES_COPIED_D0.log
x64/Release/KAI_VR_IIIIIIII_FINAL_GPU_RESTORE_ACTIVE_STATIC_CULL_UNCHANGED_MATRIX_A_IS_RENDER_NOT_CPU_CULL.log
x64/Release/KAI_VR_XXXXXXXX_CONFIRMED_WHOLE_SCENE_CULL_DURING_MATRIX_A_PHASE.log
x64/Release/KAI_VR_YYYYYYYY_FACTORIAL_ONLY_BOTH_SAME_SIGN_MOVES_FULL_CULL.log
x64/Release/KAI_VR_ZZZZZZZZ_25_75_AND_75_25_CORRECT_YAW_MOVING_REJECT_NO_REACTIVATION.log
x64/Release/KAI_VR_AAAAAAAAA_DIRTY_FLAGS_NO_REACTIVATION.log
x64/Release/KAI_VR_BBBBBBBBB_SCENE_LIST_QUEUE_CALLBACK_STATIC_MAP.log
```

Focused real/sim and coordinator logs:

```text
x64/Release/KAI_VR_RRRRRRR_FIX_REAL_CONTROLLER_BASELINE.log
x64/Release/KAI_VR_SSSSSSS_MATCHED_SIMULATED_YAW.log
x64/Release/KAI_VR_LLLLLLLL_REAL_CONTROLLER_SOURCE_OBJECT_FRUSTUM_FAMILY_BASELINE.log
x64/Release/KAI_VR_MMMMMMMM_SIM_BUILDER_REGENERATES_FULL_LOCAL_FRUSTUM_STATIC_CULL_UNCHANGED.log
x64/Release/KAI_VR_NNNNNNNN_17B160_SINGLE_COORDINATOR_TWO_MANAGER_UPDATES_BEFORE_VISIBILITY_PHASES.log
x64/Release/KAI_VR_SSSSSSSS_FIX_POST_CAMERA_PHASE_MAP_SUCCESS.log
x64/Release/KAI_VR_TTTTTTTT_1A6550_RENDER_PHASE_BLUEPRINT_CLOSED.log
x64/Release/KAI_VR_UUUUUUUU_SCENE_LIST_STUBS_RESOLVE_1B8160_1B85B0_AND_WRAPPER_CALLBACKS.log
```

## Do Not Repeat Without New Evidence

- F3/hardware-breakpoint tracing.
- Page guards.
- All-thread matrix watch.
- Direct traversal-loop entry hooks.
- Broad kind2+kind3 row mutation.
- Kind3 owner `+0x0190` by itself.
- Kind3/kind9 dirty bits `0x008`, `0x200`, or `0x208`.
- Final copied temp-packet double yaw.
- Final GPU Matrix A restore as a culling fix.
- Matrix A 25/75 or 75/25 composition as the main path.
- FOV/projection widening before the stereo projection phase.
- Alternate visibility table row writes.
- Alternate visibility ten-branch NOP patch.
- Primary visibility cache-store/all-rejected patches.
- Render entry/gate branch patches.
- Descriptor source `+0x18CB0A` runtime hook during normal gameplay.
- Queue-full or queue-drain synchronization patches at `+0x1B8160` or
  `+0x1B85B0`.
- Prune-branch bypasses at `+0x1F47A0/+0x1F48C0/+0x1F4910` as a visibility
  solution.

## Log-Size Guidance

Keep only the active target family verbose.

For the next 6DOF bring-up, prefer a compact log:

```text
[BUILD]
[INFO] current probe summary
[INTERACTION-PHASE-BEGIN]
[TOP-LEVEL-CAMERA-COORDINATOR-HOOK]
[TOP-LEVEL-CAMERA-COORDINATOR-YAW] or future [TOP-LEVEL-CAMERA-COORDINATOR-POSE]
[UPLOAD-SOURCE] stability summary
new focused headset-pose diagnostics
```

Safe to leave disabled unless specifically reopened:

```text
[PACKED-PIVOT-CENSUS]
[FRUSTUM-ROW-CENSUS]
[DEFERRED-DRAW-SURVEY]
[DRAW-COMMAND-SUBMIT]
[DRAW-CALLBACK-POINTEE]
[TRAVERSAL-NODE-SURVEY]
[TRAVERSAL-PARENT-SURVEY]
[TRAVERSAL-ROOT-CALLBACK-DISASM]
[TRAVERSAL-ROOT-HELPER-DISASM]
[TRAVERSAL-UPSTREAM-DISASM]
[TRAVERSAL-PHASE-HELPER-DISASM]
[TRAVERSAL-LIST-BUILD-XREF]
[DESCRIPTOR-EA-XREF]
[ALT-VISIBILITY-DEEP-DISASM]
broad producer surveys
```

The current log did not include a shutdown summary because it appears to have
been copied while the game was still running. That is okay. The decisive active
evidence is the install marker plus the sampled manager-slot writes and the
user's visual confirmation.

## New Thread Decision Tree

If the user says only "the log is updated":

1. Confirm `[BUILD]`.
2. Confirm the expected hook/map marker completed.
3. Confirm no current-run install failure or crash marker.
4. Incorporate the user's visual report separately from mechanical log
   success.
5. Preserve a named copy of a decisive log.
6. Make the next narrow build if the result is conclusive.

If continuing from `EEEEEEEEEEEEE`:

1. Treat `+0x17B160` as the golden upstream camera/visibility owner boundary.
2. Keep Matrix A, packed D0, lower builder, lower manager, traversal, and
   branch-patch paths disabled.
3. Generalize the current simulated-yaw source-matrix write into a pose
   application path.
4. Test yaw-only real/stub HMD input first.
5. Add pitch/roll only after yaw remains culling-clean.
6. Add local positional translation only after rotation remains stable.
7. Move to stereo/projection only after monoscopic pose is solid.

If a future build breaks visibility:

1. Revert to the last known-good `+0x17B160` yaw-only behavior.
2. Verify both manager slots are still written.
3. Verify the hook still holds through the whole coordinator call.
4. Verify no lower Matrix A/D0/render mutation was accidentally reenabled.
5. Check whether the new transform math changed handedness, row/column
   convention, or camera world-position preservation.

If a future build has incorrect camera controls:

1. Suspect transform-space composition first.
2. Compare against `BuildYawedActiveCameraSourceViewMatrix`.
3. Check row-vector versus column-vector assumptions.
4. Check local-space translation basis.
5. Check whether pitch/roll was applied around the wrong origin.

If a future test only prevents objects from disappearing:

```text
That is not sufficient.
It may be a force-visible or prune-bypass artifact.
The success criterion is two-way native visibility:
outside view -> object can be rejected
inside view  -> object is submitted and visible again
```

If the game crashes:

1. Verify build ID.
2. Check the last successful install marker.
3. Disable the newest hook/patch first.
4. Do not react by adding hardware tracing or page guards.

## Concise Handoff Summary

```text
Current DLL: EEEEEEEEEEEEE
Current solved control point: Persona5Royal.exe+0x17B160
Hook scope: entire top-level camera/visibility coordinator call
Manager slots: Persona5Royal.exe+0x252E320 +0x90/+0x98
Source pointer: manager+0x10
Source matrix: source+0x20
Current simulated yaw: 180 degrees
Visible yaw: solved
NPC culling/reactivation: solved in user report
Static mesh culling/reactivation: solved in user report
Matrix A: disabled
Packed D0 copy hook: disabled
Native builder/lower manager hooks: disabled
Traversal/branch/force-visible patches: disabled
Best next target: generalize the +0x17B160 source-matrix yaw write into a real
6DOF HMD pose application path, starting with yaw-only
Safety: keep F3, HW breakpoints, page guards, broad hooks, and old branch
patches off
```
