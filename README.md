# Persona 5 Royal — VR & First Person Mod

A mod for the Windows PC version of **Persona 5 Royal** that adds head-tracked VR and a first-person camera. Play in first or third person, look around naturally with your headset, and keep using the game's familiar controls.

## Main features

- **6DOF stereo VR:** Look, turn, and lean in the game world through OpenXR. The mod has been tested with SteamVR and VirtualDesktopXR.
- **First- and third-person views:** Switch between viewpoints during play. Headset movement combines with the game camera controls, and first-person mode includes character head and neck tracking.
- **Menus and cutscenes in VR:** 2D menus, dialogue, and HUD elements appear on a correctly proportioned plane in VR. Menus can retain the surrounding 3D world, while animated video cutscenes appear on a virtual screen.
- **Headset-based rendering:** VR resolution and eye projections follow the OpenXR runtime's recommendations, independently of the desktop resolution. The UI stays at headset-native canvas resolution when world resolution changes.
- **DLSS and FSR 3.1 upscaling:** Choose native rendering or supported upscaling modes to balance image quality and performance.
- **Optional frame generation:** NVIDIA and AMD backends are available on supported hardware. Requested multipliers are limited to what the backend and GPU support; NVIDIA supports higher multipliers where available, while the AMD backend supports 2×.
- **Flexible controls:** Use a regular gamepad or optionally map VR controllers to gamepad inputs. Automatic input switching allows both without restarting; VR controller input is disabled by default.
- **In-game settings:** Adjust the main options through the native Graphics menu and select **OK** to apply them. Advanced settings and controller mappings are available in the central `P5R_VR.ini` file.
- **Additional options:** Recentring, mono rendering, alternate-eye rendering, background gameplay, and supported 3D crowd density and animation controls.

## How it works

The mod connects to the game's DirectX 11 rendering and camera systems, then renders separate headset views using OpenXR tracking. It also adjusts visibility calculations for the headset view and handles 2D UI separately so it remains readable and comfortable in VR.

The runtime supports standalone and Reloaded-II loading. This repository contains the production source and build configuration; end-user installers are maintained separately.

## Building

Requires **64-bit Windows**, **Visual Studio 2022 C++ build tools**, **CMake 3.24 or newer**, and internet access for pinned SDK downloads.

```powershell
cmake -S . -B build -A x64
cmake --build build --config RelWithDebInfo --target full_mod --parallel 2
```

The build includes the mod DLLs and the OpenXR loader without depending on another development checkout. Development tools, performance analyzers, and captures are excluded.

## Compatibility

An active OpenXR runtime is required for VR. Upscaling, frame generation, and controller support depend on the GPU, runtime, and available controller bindings. Game updates and other camera or rendering mods may require compatibility changes; performance varies by scene and settings.

Third-party notices are in [`third_party/licenses`](third_party/licenses). AI development assistance is credited in [`CONTRIBUTORS`](CONTRIBUTORS).
