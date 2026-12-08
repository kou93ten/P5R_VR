# Persona 5 Royal — VR & First Person Mod

A mod for the Windows PC version of **Persona 5 Royal** that adds head-tracked VR and a first-person camera. Play in first or third person, look around naturally with your headset, and keep using the game's familiar controls.

## Main features

- **Head-tracked stereo VR:** Look, turn, and lean naturally through OpenXR, with SteamVR and VirtualDesktopXR tested.
- **First- and third-person cameras:** Switch viewpoints during play. Headset movement works alongside normal camera controls, with head and neck tracking in first person.
- **Menus, dialogue, and cutscenes:** Readable UI on a plane in VR, retained 3D scenery around menus, and a virtual screen for animated cutscenes.
- **Headset-based resolution:** VR rendering is independent of desktop resolution. UI canvas resolution stays headset-native when world rendering quality changes.
- **Performance options:** Native rendering, DLSS, FSR 3.1, and optional NVIDIA or AMD frame generation on supported hardware.
- **Controller choice:** Regular gamepads and optional VR-controller gamepad mapping, with switching available without restarting.
- **Native settings menu:** Change the main options in Graphics Settings and select **OK** to apply. Advanced options live in `P5R_VR.ini`.
- **Extra controls:** Recentring, mono rendering, background gameplay, and adjustable supported 3D crowds.

## How it works

The mod connects to the game's DirectX 11 rendering and camera systems to create a separate view for each eye. OpenXR supplies headset tracking, while the mod adjusts visibility and handles 2D UI separately.

Standalone and Reloaded-II loading are supported. This is the source repository; end-user installers are maintained separately.

## Building

Requires **64-bit Windows**, **Visual Studio 2022 C++ build tools**, **CMake 3.24 or newer**, and internet access for pinned SDK downloads.

```powershell
cmake -S . -B build -A x64
cmake --build build --config RelWithDebInfo --target full_mod --parallel 2
```

The build includes the mod DLLs and OpenXR loader without relying on another development checkout.

## Compatibility

VR requires an active OpenXR runtime. Available features and performance depend on hardware and settings; game updates and other camera or rendering mods may require compatibility changes.

Third-party notices are in [`third_party/licenses`](third_party/licenses). AI development assistance is credited in [`CONTRIBUTORS`](CONTRIBUTORS).
