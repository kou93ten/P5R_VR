#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "DebugLog.h"
#include "MinHook.h"

namespace
{
    constexpr const char* kBuildId =
        "KAI_TOP_LEVEL_CAMERA_VISIBILITY_COORDINATOR_17B160_CLEAN_SINGLE_PURPOSE_SOURCE_YAW_180_EXACT_RESTORE_NO_LEGACY_PROBES_NO_D3D_NO_CAPSTONE_NO_OPENXR_2026-07-28_FFFFFFFFFFFFF";

    constexpr uintptr_t kSceneListCoordinatorOffset = 0x17B160;
    constexpr uintptr_t kSceneListTopLevelFrameStateOffset = 0x252E320;
    constexpr uintptr_t kUpstreamCameraManagerSlotsOffset = 0x90;
    constexpr uintptr_t kUpstreamWholeCameraManagerSourcePointerOffset = 0x10;
    constexpr uintptr_t kActiveCameraBuilderSourceMatrixOffset = 0x20;
    constexpr int kUpstreamCameraManagerCount = 2;

    constexpr DWORD kSimYawWarmupMs = 5000;
    constexpr DWORD kSimYawSweepMs = 6000;
    constexpr float kSimYawTargetDegrees = 180.0f;
    constexpr float kPi = 3.14159265358979323846f;

    using SceneListCoordinatorFn = void(__fastcall*)();

    HMODULE gDllModule = nullptr;
    volatile LONG gRunning = 1;
    volatile LONG gCoordinatorCalls = 0;
    volatile LONG gCoordinatorYawWrites = 0;
    volatile LONG gCoordinatorYawRestores = 0;
    volatile LONG gCoordinatorYawSuperseded = 0;
    volatile LONG gCoordinatorYawFailures = 0;
    volatile LONG gCoordinatorYawLogs = 0;
    volatile LONG gCoordinatorYawLastBucket = -1;
    volatile LONG gCoordinatorYawBusy = 0;
    volatile LONG gLastPhase = -1;
    ULONGLONG gSimYawStartMs = 0;

    SceneListCoordinatorFn gOriginalSceneListCoordinator = nullptr;

    struct SimYawTiming
    {
        LONG phase = 0;
        DWORD elapsedMs = 0;
        DWORD activeMs = 0;
        float yawRadians = 0.0f;
        float yawDegrees = 0.0f;
    };

    struct CoordinatorYawMutation
    {
        int managerSlot = -1;
        void* manager = nullptr;
        void* source = nullptr;
        void* matrixAddress = nullptr;
        float native[16]{};
        float yawed[16]{};
        float cameraWorldPosition[3]{};
        bool written = false;
        bool restored = false;
        bool superseded = false;
    };

    bool IsFiniteFloat(float value)
    {
        return std::isfinite(value);
    }

    bool SafeReadBytes(const void* address, void* out, size_t size)
    {
        if (!address || !out || !size)
            return false;

        __try
        {
            memcpy(out, address, size);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            memset(out, 0, size);
            return false;
        }
    }

    bool TryCopyWritableBytes(void* dst, const void* src, size_t size)
    {
        if (!dst || !src || !size)
            return false;

        __try
        {
            memcpy(dst, src, size);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    uintptr_t ModuleImageSize(HMODULE module)
    {
        if (!module)
            return 0;

        const auto* dos =
            reinterpret_cast<const IMAGE_DOS_HEADER*>(module);
        IMAGE_DOS_HEADER dosHeader{};
        if (!SafeReadBytes(dos, &dosHeader, sizeof(dosHeader)) ||
            dosHeader.e_magic != IMAGE_DOS_SIGNATURE)
        {
            return 0;
        }

        const auto* nt =
            reinterpret_cast<const IMAGE_NT_HEADERS*>(
                reinterpret_cast<uintptr_t>(module) + dosHeader.e_lfanew);
        IMAGE_NT_HEADERS ntHeaders{};
        if (!SafeReadBytes(nt, &ntHeaders, sizeof(ntHeaders)) ||
            ntHeaders.Signature != IMAGE_NT_SIGNATURE)
        {
            return 0;
        }

        return ntHeaders.OptionalHeader.SizeOfImage;
    }

    const char* SimYawPhaseName(LONG phase)
    {
        return phase == 0
            ? "WARMUP_BASELINE"
            : "TOP_LEVEL_COORDINATOR_SOURCE_YAW_180";
    }

    SimYawTiming GetSimYawTiming()
    {
        if (!gSimYawStartMs)
            gSimYawStartMs = GetTickCount64();

        const ULONGLONG now = GetTickCount64();
        const ULONGLONG elapsed64 =
            now >= gSimYawStartMs ? now - gSimYawStartMs : 0;
        const DWORD elapsed = elapsed64 > 0xFFFFFFFFULL
            ? 0xFFFFFFFFUL
            : static_cast<DWORD>(elapsed64);

        SimYawTiming timing{};
        timing.elapsedMs = elapsed;
        if (elapsed < kSimYawWarmupMs)
            return timing;

        timing.phase = 1;
        timing.activeMs = elapsed - kSimYawWarmupMs;

        const DWORD sweepMs = kSimYawSweepMs ? kSimYawSweepMs : 1;
        float t =
            static_cast<float>((std::min)(timing.activeMs, sweepMs)) /
            static_cast<float>(sweepMs);
        t = t * t * (3.0f - 2.0f * t);
        timing.yawRadians = t * kSimYawTargetDegrees * (kPi / 180.0f);
        timing.yawDegrees = timing.yawRadians * (180.0f / kPi);
        return timing;
    }

    void LogInteractionPhaseTransition(const SimYawTiming& timing)
    {
        const LONG previous = InterlockedExchange(&gLastPhase, timing.phase);
        if (previous == timing.phase)
            return;

        KAI_Log("[INTERACTION-PHASE-BEGIN] >>> PHASE %ld/1: %s | SourceYaw=%3.0f%% SourceYawScope=entire-0x17B160-coordinator-call MatrixAYaw=  0%% TargetedLifecycleSnapshot=NO ForcedDirtyMask=0x000 | Sweep=%lu ms Hold=%s <<<",
            static_cast<long>(timing.phase),
            SimYawPhaseName(timing.phase),
            timing.phase == 1 ? 100.0f : 0.0f,
            static_cast<unsigned long>(kSimYawSweepMs),
            timing.phase == 1 ? "indefinite" : "until warmup ends");
    }

    bool BuildYawedActiveCameraSourceViewMatrix(
        const float before[16],
        float yawRadians,
        float after[16],
        float cameraWorldPosition[3])
    {
        if (!before || !after || !cameraWorldPosition)
            return false;

        for (int index = 0; index < 16; ++index)
        {
            if (!IsFiniteFloat(before[index]))
                return false;
        }

        memcpy(after, before, sizeof(float) * 16);

        const float a = before[0];
        const float b = before[1];
        const float c0 = before[2];
        const float d = before[4];
        const float e = before[5];
        const float f = before[6];
        const float g = before[8];
        const float h = before[9];
        const float i = before[10];
        const float determinant =
            a * (e * i - f * h) -
            b * (d * i - f * g) +
            c0 * (d * h - e * g);
        if (!IsFiniteFloat(determinant) || fabsf(determinant) < 0.000001f)
            return false;

        const float inverseDeterminant = 1.0f / determinant;
        const float inverse[9] = {
            (e * i - f * h) * inverseDeterminant,
            (c0 * h - b * i) * inverseDeterminant,
            (b * f - c0 * e) * inverseDeterminant,
            (f * g - d * i) * inverseDeterminant,
            (a * i - c0 * g) * inverseDeterminant,
            (c0 * d - a * f) * inverseDeterminant,
            (d * h - e * g) * inverseDeterminant,
            (b * g - a * h) * inverseDeterminant,
            (a * e - b * d) * inverseDeterminant,
        };

        const float tx = before[12];
        const float ty = before[13];
        const float tz = before[14];
        cameraWorldPosition[0] =
            -(tx * inverse[0] + ty * inverse[3] + tz * inverse[6]);
        cameraWorldPosition[1] =
            -(tx * inverse[1] + ty * inverse[4] + tz * inverse[7]);
        cameraWorldPosition[2] =
            -(tx * inverse[2] + ty * inverse[5] + tz * inverse[8]);

        const float yawCos = cosf(yawRadians);
        const float yawSin = sinf(yawRadians);
        for (int row = 0; row < 3; ++row)
        {
            const int xIndex = row * 4;
            const int zIndex = xIndex + 2;
            const float x = before[xIndex];
            const float z = before[zIndex];
            after[xIndex] = yawCos * x + yawSin * z;
            after[zIndex] = -yawSin * x + yawCos * z;
        }

        for (int column = 0; column < 3; ++column)
        {
            after[12 + column] =
                -(cameraWorldPosition[0] * after[column] +
                  cameraWorldPosition[1] * after[4 + column] +
                  cameraWorldPosition[2] * after[8 + column]);
        }

        for (int index = 0; index < 16; ++index)
        {
            if (!IsFiniteFloat(after[index]))
                return false;
        }

        return true;
    }

    void __fastcall HookSceneListCoordinator()
    {
        const LONG callIndex = InterlockedIncrement(&gCoordinatorCalls);
        const SimYawTiming timing = GetSimYawTiming();
        LogInteractionPhaseTransition(timing);

        CoordinatorYawMutation mutations[kUpstreamCameraManagerCount]{};
        const bool yawRequested =
            timing.phase == 1 && fabsf(timing.yawRadians) >= 0.000001f;
        const bool ownsYawMutation =
            yawRequested &&
            InterlockedCompareExchange(&gCoordinatorYawBusy, 1, 0) == 0;

        if (ownsYawMutation)
        {
            const uintptr_t exeBase =
                reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
            const uintptr_t managerSlots =
                exeBase +
                kSceneListTopLevelFrameStateOffset +
                kUpstreamCameraManagerSlotsOffset;

            for (int slot = 0; slot < kUpstreamCameraManagerCount; ++slot)
            {
                CoordinatorYawMutation& mutation = mutations[slot];
                mutation.managerSlot = slot;

                uintptr_t managerValue = 0;
                uintptr_t sourceValue = 0;
                const bool managerRead =
                    exeBase &&
                    SafeReadBytes(
                        reinterpret_cast<void*>(
                            managerSlots +
                            static_cast<uintptr_t>(slot) * sizeof(uintptr_t)),
                        &managerValue,
                        sizeof(managerValue));
                mutation.manager = reinterpret_cast<void*>(managerValue);

                const bool sourceRead =
                    managerRead &&
                    managerValue &&
                    SafeReadBytes(
                        reinterpret_cast<void*>(
                            managerValue +
                            kUpstreamWholeCameraManagerSourcePointerOffset),
                        &sourceValue,
                        sizeof(sourceValue));
                mutation.source = reinterpret_cast<void*>(sourceValue);
                mutation.matrixAddress =
                    sourceRead && sourceValue
                        ? reinterpret_cast<void*>(
                            sourceValue +
                            kActiveCameraBuilderSourceMatrixOffset)
                        : nullptr;
                if (!mutation.matrixAddress)
                    continue;

                bool duplicateMatrix = false;
                for (int prior = 0; prior < slot; ++prior)
                {
                    if (mutations[prior].written &&
                        mutations[prior].matrixAddress == mutation.matrixAddress)
                    {
                        duplicateMatrix = true;
                        break;
                    }
                }
                if (duplicateMatrix)
                    continue;

                const bool nativeRead =
                    SafeReadBytes(
                        mutation.matrixAddress,
                        mutation.native,
                        sizeof(mutation.native));
                const bool yawBuilt =
                    nativeRead &&
                    BuildYawedActiveCameraSourceViewMatrix(
                        mutation.native,
                        timing.yawRadians,
                        mutation.yawed,
                        mutation.cameraWorldPosition);
                mutation.written =
                    yawBuilt &&
                    TryCopyWritableBytes(
                        mutation.matrixAddress,
                        mutation.yawed,
                        sizeof(mutation.yawed));

                if (mutation.written)
                    InterlockedIncrement(&gCoordinatorYawWrites);
                else
                    InterlockedIncrement(&gCoordinatorYawFailures);
            }
        }

        if (gOriginalSceneListCoordinator)
            gOriginalSceneListCoordinator();

        if (ownsYawMutation)
        {
            for (int slot = 0; slot < kUpstreamCameraManagerCount; ++slot)
            {
                CoordinatorYawMutation& mutation = mutations[slot];
                if (!mutation.written)
                    continue;

                float current[16]{};
                const bool currentRead =
                    SafeReadBytes(
                        mutation.matrixAddress,
                        current,
                        sizeof(current));
                if (currentRead &&
                    memcmp(current, mutation.yawed, sizeof(current)) == 0)
                {
                    mutation.restored =
                        TryCopyWritableBytes(
                            mutation.matrixAddress,
                            mutation.native,
                            sizeof(mutation.native));
                    if (mutation.restored)
                        InterlockedIncrement(&gCoordinatorYawRestores);
                    else
                        InterlockedIncrement(&gCoordinatorYawFailures);
                }
                else if (currentRead)
                {
                    mutation.superseded = true;
                    InterlockedIncrement(&gCoordinatorYawSuperseded);
                }
                else
                {
                    InterlockedIncrement(&gCoordinatorYawFailures);
                }
            }

            const LONG yawBucket =
                std::min<LONG>(
                    4,
                    static_cast<LONG>(timing.yawDegrees / 45.0f));
            const LONG previousBucket =
                InterlockedExchange(&gCoordinatorYawLastBucket, yawBucket);
            if (previousBucket != yawBucket)
            {
                for (int slot = 0; slot < kUpstreamCameraManagerCount; ++slot)
                {
                    const CoordinatorYawMutation& mutation = mutations[slot];
                    if (!mutation.written)
                        continue;

                    const LONG logIndex =
                        InterlockedIncrement(&gCoordinatorYawLogs);
                    KAI_Log("[TOP-LEVEL-CAMERA-COORDINATOR-YAW] #%ld CoordinatorCall=%ld Thread=%lu Phase=%s(%ld) ManagerSlot=%d NominalYaw=%.3f AppliedYaw=%.3f Coordinator=Persona5Royal.exe+0x%llX UniqueCaller=Persona5Royal.exe+0x1BB6BC ManagerSlots=Persona5Royal.exe+0x%llX+0x%llX Manager=%p Source=%p Matrix=%p WriteBeforeCoordinator=YES Scope=entire-0x17B160-call IncludesBothManagerUpdates=YES IncludesVisibilityAndListProduction=YES RestoreAtCoordinatorReturn=%s SupersededByEngine=%s MatrixA=DISABLED NativeBuilderHook=DISABLED Lower186AF0Hook=DISABLED Boundary186EEFPatch=DISABLED WorldCameraPositionPreserved=YES CameraWorld=(%.6f %.6f %.6f) BeforeR0=(%.6f %.6f %.6f %.6f) BeforeR1=(%.6f %.6f %.6f %.6f) BeforeR2=(%.6f %.6f %.6f %.6f) BeforeR3=(%.6f %.6f %.6f %.6f) AfterR0=(%.6f %.6f %.6f %.6f) AfterR1=(%.6f %.6f %.6f %.6f) AfterR2=(%.6f %.6f %.6f %.6f) AfterR3=(%.6f %.6f %.6f %.6f)",
                        static_cast<long>(logIndex),
                        static_cast<long>(callIndex),
                        static_cast<unsigned long>(GetCurrentThreadId()),
                        SimYawPhaseName(timing.phase),
                        static_cast<long>(timing.phase),
                        mutation.managerSlot,
                        timing.yawDegrees,
                        timing.yawDegrees,
                        static_cast<unsigned long long>(kSceneListCoordinatorOffset),
                        static_cast<unsigned long long>(kSceneListTopLevelFrameStateOffset),
                        static_cast<unsigned long long>(kUpstreamCameraManagerSlotsOffset),
                        mutation.manager,
                        mutation.source,
                        mutation.matrixAddress,
                        mutation.restored ? "YES" : "NO",
                        mutation.superseded ? "YES" : "NO",
                        mutation.cameraWorldPosition[0],
                        mutation.cameraWorldPosition[1],
                        mutation.cameraWorldPosition[2],
                        mutation.native[0], mutation.native[1],
                        mutation.native[2], mutation.native[3],
                        mutation.native[4], mutation.native[5],
                        mutation.native[6], mutation.native[7],
                        mutation.native[8], mutation.native[9],
                        mutation.native[10], mutation.native[11],
                        mutation.native[12], mutation.native[13],
                        mutation.native[14], mutation.native[15],
                        mutation.yawed[0], mutation.yawed[1],
                        mutation.yawed[2], mutation.yawed[3],
                        mutation.yawed[4], mutation.yawed[5],
                        mutation.yawed[6], mutation.yawed[7],
                        mutation.yawed[8], mutation.yawed[9],
                        mutation.yawed[10], mutation.yawed[11],
                        mutation.yawed[12], mutation.yawed[13],
                        mutation.yawed[14], mutation.yawed[15]);
                }
            }

            InterlockedExchange(&gCoordinatorYawBusy, 0);
        }
    }

    bool InstallSceneListCoordinatorHook()
    {
        HMODULE exe = GetModuleHandleW(nullptr);
        const uintptr_t exeBase = reinterpret_cast<uintptr_t>(exe);
        const uintptr_t exeSize = ModuleImageSize(exe);
        constexpr uint8_t expected[10] = {
            0x48, 0x89, 0x5C, 0x24, 0x08,
            0x57, 0x48, 0x83, 0xEC, 0x60
        };

        if (!exeBase ||
            !exeSize ||
            kSceneListCoordinatorOffset + sizeof(expected) > exeSize)
        {
            KAI_Log("[TOP-LEVEL-CAMERA-COORDINATOR-HOOK] Install FAILED Reason=BadExeRange ExeBase=%p ExeSize=0x%llX",
                reinterpret_cast<void*>(exeBase),
                static_cast<unsigned long long>(exeSize));
            return false;
        }

        const uintptr_t address = exeBase + kSceneListCoordinatorOffset;
        uint8_t actual[sizeof(expected)]{};
        if (!SafeReadBytes(reinterpret_cast<void*>(address), actual, sizeof(actual)) ||
            memcmp(actual, expected, sizeof(expected)) != 0)
        {
            KAI_Log("[TOP-LEVEL-CAMERA-COORDINATOR-HOOK] Validate FAILED Target=+0x%llX Address=%p Expected=%02X %02X %02X %02X %02X %02X %02X %02X %02X %02X Actual=%02X %02X %02X %02X %02X %02X %02X %02X %02X %02X NoHook=YES",
                static_cast<unsigned long long>(kSceneListCoordinatorOffset),
                reinterpret_cast<void*>(address),
                expected[0], expected[1], expected[2], expected[3], expected[4],
                expected[5], expected[6], expected[7], expected[8], expected[9],
                actual[0], actual[1], actual[2], actual[3], actual[4],
                actual[5], actual[6], actual[7], actual[8], actual[9]);
            return false;
        }

        void* target = reinterpret_cast<void*>(address);
        MH_STATUS status =
            MH_CreateHook(
                target,
                reinterpret_cast<void*>(&HookSceneListCoordinator),
                reinterpret_cast<void**>(&gOriginalSceneListCoordinator));
        if (status == MH_ERROR_ALREADY_CREATED)
            status = MH_OK;

        const bool ok = status == MH_OK && MH_EnableHook(target) == MH_OK;
        KAI_Log("[TOP-LEVEL-CAMERA-COORDINATOR-HOOK] Install %s Target=Persona5Royal.exe+0x%llX Address=%p UniqueTopLevelCaller=+0x1BB6BC UpstreamYaw=YES YawTarget=%.2f ManagerSlots=Persona5Royal.exe+0x%llX+0x%llX ManagerCount=%d SourcePointer=manager+0x%llX SourceMatrix=source+0x%llX Scope=entire-coordinator-call IncludesManagerUpdatesAndVisibilityListProduction=YES ExactRestoreAtReturn=YES MatrixA=DISABLED LowerYawHooks=DISABLED CallsOriginal=YES Status=%d",
            ok ? "OK" : "FAILED",
            static_cast<unsigned long long>(kSceneListCoordinatorOffset),
            target,
            kSimYawTargetDegrees,
            static_cast<unsigned long long>(kSceneListTopLevelFrameStateOffset),
            static_cast<unsigned long long>(kUpstreamCameraManagerSlotsOffset),
            kUpstreamCameraManagerCount,
            static_cast<unsigned long long>(kUpstreamWholeCameraManagerSourcePointerOffset),
            static_cast<unsigned long long>(kActiveCameraBuilderSourceMatrixOffset),
            static_cast<int>(status));
        return ok;
    }

    void LogShutdownSummary()
    {
        const LONG writes = InterlockedCompareExchange(&gCoordinatorYawWrites, 0, 0);
        const LONG restores = InterlockedCompareExchange(&gCoordinatorYawRestores, 0, 0);
        const LONG superseded =
            InterlockedCompareExchange(&gCoordinatorYawSuperseded, 0, 0);

        KAI_Log("[TOP-LEVEL-CAMERA-COORDINATOR-YAW-SUMMARY] Calls=%ld Writes=%ld Restores=%ld SupersededByEngine=%ld Failures=%ld Logs=%ld ReleasedOrSuperseded=%s Enabled=YES Target=Persona5Royal.exe+0x%llX UniqueCaller=Persona5Royal.exe+0x1BB6BC ManagerSlots=Persona5Royal.exe+0x%llX+0x%llX ManagerCount=%d SourcePointer=manager+0x%llX SourceMatrix=source+0x%llX TargetYaw=%.2f Scope=entire-coordinator-call IncludesManagerUpdatesAndVisibilityListProduction=YES ExactRestoreAtReturn=YES MatrixA=DISABLED LowerYawHooks=DISABLED",
            static_cast<long>(InterlockedCompareExchange(&gCoordinatorCalls, 0, 0)),
            static_cast<long>(writes),
            static_cast<long>(restores),
            static_cast<long>(superseded),
            static_cast<long>(InterlockedCompareExchange(&gCoordinatorYawFailures, 0, 0)),
            static_cast<long>(InterlockedCompareExchange(&gCoordinatorYawLogs, 0, 0)),
            writes == restores + superseded ? "YES" : "NO",
            static_cast<unsigned long long>(kSceneListCoordinatorOffset),
            static_cast<unsigned long long>(kSceneListTopLevelFrameStateOffset),
            static_cast<unsigned long long>(kUpstreamCameraManagerSlotsOffset),
            kUpstreamCameraManagerCount,
            static_cast<unsigned long long>(kUpstreamWholeCameraManagerSourcePointerOffset),
            static_cast<unsigned long long>(kActiveCameraBuilderSourceMatrixOffset),
            kSimYawTargetDegrees);
    }

    DWORD WINAPI ControlThreadProc(void*)
    {
        KAI_Log("[BUILD] %s", kBuildId);
        KAI_Log("[INFO] Clean coordinator-source yaw build. The only runtime mutation is a smooth 0-to-180-degree row-vector view yaw written to each active camera-manager source matrix before Persona5Royal.exe+0x17B160 and restored immediately after that coordinator returns. Matrix A, CPU D0, D3D upload hooks, Capstone surveys, OpenXR packages, traversal hooks, branch patches, page guards, hardware breakpoints, F3 capture, and other legacy probes are removed from the active code path.");
        KAI_Log("[INFO] Timing WarmupMs=%lu SweepMs=%lu Hold=indefinite TargetYaw=%.2f ManagerSlots=Persona5Royal.exe+0x%llX+0x%llX SourcePointer=manager+0x%llX SourceMatrix=source+0x%llX F10=shutdown.",
            static_cast<unsigned long>(kSimYawWarmupMs),
            static_cast<unsigned long>(kSimYawSweepMs),
            kSimYawTargetDegrees,
            static_cast<unsigned long long>(kSceneListTopLevelFrameStateOffset),
            static_cast<unsigned long long>(kUpstreamCameraManagerSlotsOffset),
            static_cast<unsigned long long>(kUpstreamWholeCameraManagerSourcePointerOffset),
            static_cast<unsigned long long>(kActiveCameraBuilderSourceMatrixOffset));

        bool minHookInitialized = false;
        if (MH_Initialize() != MH_OK)
        {
            KAI_Log("[ERROR] MH_Initialize failed");
            InterlockedExchange(&gRunning, 0);
        }
        else
        {
            minHookInitialized = true;
        }

        if (minHookInitialized && !InstallSceneListCoordinatorHook())
        {
            KAI_Log("[ERROR] Coordinator hook unavailable; no camera mutation will run.");
        }

        while (InterlockedCompareExchange(&gRunning, 1, 1) == 1)
        {
            if ((GetAsyncKeyState(VK_F10) & 1) != 0)
            {
                KAI_Log("[F10] Shutdown requested.");
                InterlockedExchange(&gRunning, 0);
                break;
            }

            Sleep(50);
        }

        if (minHookInitialized)
        {
            MH_DisableHook(MH_ALL_HOOKS);
            MH_Uninitialize();
        }
        LogShutdownSummary();
        KAI_Log("[SHUTDOWN] %s stopped.", kBuildId);
        FreeLibraryAndExitThread(gDllModule, 0);
        return 0;
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        gDllModule = module;
        DisableThreadLibraryCalls(module);
        HANDLE thread = CreateThread(nullptr, 0, ControlThreadProc, nullptr, 0, nullptr);
        if (thread)
            CloseHandle(thread);
    }
    else if (reason == DLL_PROCESS_DETACH)
    {
        InterlockedExchange(&gRunning, 0);
    }

    return TRUE;
}
