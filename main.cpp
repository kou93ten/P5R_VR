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
        "KAI_TOP_LEVEL_CAMERA_VISIBILITY_COORDINATOR_17B160_POSE_PROVIDER_STUB_ROTATION_RESET_THEN_LOCAL_TRANSLATION_6_AXIS_120_WITH_ZERO_BETWEEN_AXES_QUATERNION_SOURCE_MATRIX_EXACT_RESTORE_NO_LEGACY_PROBES_2026-07-28_MMMMMMMMMMMMM";

    constexpr uintptr_t kSceneListCoordinatorOffset = 0x17B160;
    constexpr uintptr_t kSceneListTopLevelFrameStateOffset = 0x252E320;
    constexpr uintptr_t kUpstreamCameraManagerSlotsOffset = 0x90;
    constexpr uintptr_t kUpstreamWholeCameraManagerSourcePointerOffset = 0x10;
    constexpr uintptr_t kActiveCameraBuilderSourceMatrixOffset = 0x20;
    constexpr int kUpstreamCameraManagerCount = 2;

    constexpr DWORD kSimYawWarmupMs = 5000;
    constexpr DWORD kSimYawSweepMs = 6000;
    constexpr DWORD kSimPitchDelayAfterYawMs = 2000;
    constexpr DWORD kSimPitchSweepMs = 4000;
    constexpr DWORD kSimPitchHoldMs = 1000;
    constexpr DWORD kSimPitchReturnSweepMs = 4000;
    constexpr DWORD kSimRollDelayAfterPitchMs = 1000;
    constexpr DWORD kSimRollSweepMs = 4000;
    constexpr DWORD kSimRotationResetDelayAfterRollMs = 1000;
    constexpr DWORD kSimRotationResetSweepMs = 6000;
    constexpr DWORD kSimTranslationDelayAfterResetMs = 1000;
    constexpr DWORD kSimTranslationSweepMs = 4000;
    constexpr DWORD kSimTranslationHoldMs = 1000;
    constexpr DWORD kSimTranslationResetSweepMs = 3000;
    constexpr DWORD kSimTranslationZeroHoldMs = 500;
    constexpr float kSimYawTargetDegrees = 180.0f;
    constexpr float kSimPitchTargetDegrees = 20.0f;
    constexpr float kSimRollTargetDegrees = 10.0f;
    constexpr float kSimLocalTranslationMagnitudeUnits = 120.0f;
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
        DWORD pitchActiveMs = 0;
        DWORD pitchReturnActiveMs = 0;
        DWORD rollActiveMs = 0;
        DWORD rotationResetActiveMs = 0;
        DWORD translationActiveMs = 0;
        float yawRadians = 0.0f;
        float yawDegrees = 0.0f;
        float pitchRadians = 0.0f;
        float pitchDegrees = 0.0f;
        float rollRadians = 0.0f;
        float rollDegrees = 0.0f;
        float localTranslation[3]{};
    };

    struct HeadsetPose
    {
        float yawRadians = 0.0f;
        float pitchRadians = 0.0f;
        float rollRadians = 0.0f;
        float localTranslation[3]{};
        bool valid = true;
    };

    struct Quaternion
    {
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
        float w = 1.0f;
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
        switch (phase)
        {
        case 0:
            return "WARMUP_BASELINE";
        case 1:
            return "TOP_LEVEL_COORDINATOR_SOURCE_YAW_180";
        case 2:
            return "TOP_LEVEL_COORDINATOR_SOURCE_YAW_180_PITCH_20";
        case 3:
            return "TOP_LEVEL_COORDINATOR_SOURCE_YAW_180_PITCH_RETURN_ZERO";
        case 4:
            return "TOP_LEVEL_COORDINATOR_SOURCE_YAW_180_ROLL_10";
        case 5:
            return "TOP_LEVEL_COORDINATOR_SOURCE_YAW_ROLL_RETURN_ZERO";
        case 6:
            return "TOP_LEVEL_COORDINATOR_SOURCE_LOCAL_RIGHT_120";
        case 7:
            return "TOP_LEVEL_COORDINATOR_SOURCE_LOCAL_RIGHT_RETURN_ZERO";
        case 8:
            return "TOP_LEVEL_COORDINATOR_SOURCE_LOCAL_LEFT_120";
        case 9:
            return "TOP_LEVEL_COORDINATOR_SOURCE_LOCAL_LEFT_RETURN_ZERO";
        case 10:
            return "TOP_LEVEL_COORDINATOR_SOURCE_LOCAL_UP_120";
        case 11:
            return "TOP_LEVEL_COORDINATOR_SOURCE_LOCAL_UP_RETURN_ZERO";
        case 12:
            return "TOP_LEVEL_COORDINATOR_SOURCE_LOCAL_DOWN_120";
        case 13:
            return "TOP_LEVEL_COORDINATOR_SOURCE_LOCAL_DOWN_RETURN_ZERO";
        case 14:
            return "TOP_LEVEL_COORDINATOR_SOURCE_LOCAL_FORWARD_120";
        case 15:
            return "TOP_LEVEL_COORDINATOR_SOURCE_LOCAL_FORWARD_RETURN_ZERO";
        case 16:
            return "TOP_LEVEL_COORDINATOR_SOURCE_LOCAL_BACK_120";
        default:
            return "UNKNOWN";
        }
    }

    float SmoothStep01(float value)
    {
        value = (std::max)(0.0f, (std::min)(value, 1.0f));
        return value * value * (3.0f - 2.0f * value);
    }

    void SetLocalTranslation(float out[3], float x, float y, float z, float scale)
    {
        out[0] = x * scale;
        out[1] = y * scale;
        out[2] = z * scale;
    }

    bool GetTranslationTargetForPhase(LONG phase, float out[3])
    {
        if (!out)
            return false;

        switch (phase)
        {
        case 6:
        case 7:
            SetLocalTranslation(out, kSimLocalTranslationMagnitudeUnits, 0.0f, 0.0f, 1.0f);
            return true;
        case 8:
        case 9:
            SetLocalTranslation(out, -kSimLocalTranslationMagnitudeUnits, 0.0f, 0.0f, 1.0f);
            return true;
        case 10:
        case 11:
            SetLocalTranslation(out, 0.0f, kSimLocalTranslationMagnitudeUnits, 0.0f, 1.0f);
            return true;
        case 12:
        case 13:
            SetLocalTranslation(out, 0.0f, -kSimLocalTranslationMagnitudeUnits, 0.0f, 1.0f);
            return true;
        case 14:
        case 15:
            SetLocalTranslation(out, 0.0f, 0.0f, kSimLocalTranslationMagnitudeUnits, 1.0f);
            return true;
        case 16:
            SetLocalTranslation(out, 0.0f, 0.0f, -kSimLocalTranslationMagnitudeUnits, 1.0f);
            return true;
        default:
            SetLocalTranslation(out, 0.0f, 0.0f, 0.0f, 1.0f);
            return false;
        }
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

        timing.activeMs = elapsed - kSimYawWarmupMs;

        const DWORD yawSweepMs = kSimYawSweepMs ? kSimYawSweepMs : 1;
        float t =
            static_cast<float>((std::min)(timing.activeMs, yawSweepMs)) /
            static_cast<float>(yawSweepMs);
        t = t * t * (3.0f - 2.0f * t);
        timing.yawRadians = t * kSimYawTargetDegrees * (kPi / 180.0f);
        timing.yawDegrees = timing.yawRadians * (180.0f / kPi);

        const DWORD pitchUpStartMs = kSimYawSweepMs + kSimPitchDelayAfterYawMs;
        if (timing.activeMs < pitchUpStartMs)
        {
            timing.phase = 1;
            return timing;
        }

        timing.pitchActiveMs = timing.activeMs - pitchUpStartMs;
        const DWORD pitchSweepMs = kSimPitchSweepMs ? kSimPitchSweepMs : 1;
        if (timing.pitchActiveMs < kSimPitchSweepMs + kSimPitchHoldMs)
        {
            timing.phase = 2;
            float pitchT =
                static_cast<float>((std::min)(timing.pitchActiveMs, pitchSweepMs)) /
                static_cast<float>(pitchSweepMs);
            pitchT = pitchT * pitchT * (3.0f - 2.0f * pitchT);
            timing.pitchDegrees = pitchT * kSimPitchTargetDegrees;
            timing.pitchRadians = timing.pitchDegrees * (kPi / 180.0f);
            return timing;
        }

        const DWORD pitchReturnStartMs =
            pitchUpStartMs + kSimPitchSweepMs + kSimPitchHoldMs;
        timing.pitchReturnActiveMs = timing.activeMs - pitchReturnStartMs;
        const DWORD pitchReturnSweepMs =
            kSimPitchReturnSweepMs ? kSimPitchReturnSweepMs : 1;
        if (timing.pitchReturnActiveMs <
            kSimPitchReturnSweepMs + kSimRollDelayAfterPitchMs)
        {
            timing.phase = 3;
            float returnT =
                static_cast<float>(
                    (std::min)(timing.pitchReturnActiveMs, pitchReturnSweepMs)) /
                static_cast<float>(pitchReturnSweepMs);
            returnT = returnT * returnT * (3.0f - 2.0f * returnT);
            timing.pitchDegrees = (1.0f - returnT) * kSimPitchTargetDegrees;
            timing.pitchRadians = timing.pitchDegrees * (kPi / 180.0f);
            return timing;
        }

        const DWORD rollStartMs =
            pitchReturnStartMs +
            kSimPitchReturnSweepMs +
            kSimRollDelayAfterPitchMs;
        timing.phase = 4;
        timing.rollActiveMs = timing.activeMs - rollStartMs;
        const DWORD rollSweepMs = kSimRollSweepMs ? kSimRollSweepMs : 1;
        float rollT =
            static_cast<float>((std::min)(timing.rollActiveMs, rollSweepMs)) /
            static_cast<float>(rollSweepMs);
        rollT = rollT * rollT * (3.0f - 2.0f * rollT);
        timing.rollDegrees = rollT * kSimRollTargetDegrees;
        timing.rollRadians = timing.rollDegrees * (kPi / 180.0f);
        const DWORD rotationResetStartMs =
            rollStartMs +
            kSimRollSweepMs +
            kSimRotationResetDelayAfterRollMs;
        if (timing.activeMs < rotationResetStartMs)
            return timing;

        timing.phase = 5;
        timing.rotationResetActiveMs = timing.activeMs - rotationResetStartMs;
        const DWORD rotationResetSweepMs =
            kSimRotationResetSweepMs ? kSimRotationResetSweepMs : 1;
        float resetT =
            static_cast<float>(
                (std::min)(
                    timing.rotationResetActiveMs,
                    rotationResetSweepMs)) /
            static_cast<float>(rotationResetSweepMs);
        resetT = resetT * resetT * (3.0f - 2.0f * resetT);
        timing.yawDegrees = (1.0f - resetT) * kSimYawTargetDegrees;
        timing.yawRadians = timing.yawDegrees * (kPi / 180.0f);
        timing.rollDegrees = (1.0f - resetT) * kSimRollTargetDegrees;
        timing.rollRadians = timing.rollDegrees * (kPi / 180.0f);

        const DWORD translationStartMs =
            rotationResetStartMs +
            kSimRotationResetSweepMs +
            kSimTranslationDelayAfterResetMs;
        if (timing.activeMs < translationStartMs)
            return timing;

        timing.phase = 6;
        timing.yawDegrees = 0.0f;
        timing.yawRadians = 0.0f;
        timing.rollDegrees = 0.0f;
        timing.rollRadians = 0.0f;

        struct TranslationStep
        {
            LONG movePhase;
            LONG resetPhase;
            float target[3];
        };

        constexpr TranslationStep steps[] = {
            { 6, 7, { kSimLocalTranslationMagnitudeUnits, 0.0f, 0.0f } },
            { 8, 9, { -kSimLocalTranslationMagnitudeUnits, 0.0f, 0.0f } },
            { 10, 11, { 0.0f, kSimLocalTranslationMagnitudeUnits, 0.0f } },
            { 12, 13, { 0.0f, -kSimLocalTranslationMagnitudeUnits, 0.0f } },
            { 14, 15, { 0.0f, 0.0f, kSimLocalTranslationMagnitudeUnits } },
            { 16, 16, { 0.0f, 0.0f, -kSimLocalTranslationMagnitudeUnits } },
        };

        const DWORD translationSweepMs =
            kSimTranslationSweepMs ? kSimTranslationSweepMs : 1;
        const DWORD translationResetSweepMs =
            kSimTranslationResetSweepMs ? kSimTranslationResetSweepMs : 1;
        DWORD cursorMs = translationStartMs;
        for (const TranslationStep& step : steps)
        {
            if (timing.activeMs < cursorMs + kSimTranslationSweepMs)
            {
                timing.phase = step.movePhase;
                timing.translationActiveMs = timing.activeMs - cursorMs;
                const float translationT =
                    SmoothStep01(
                        static_cast<float>(timing.translationActiveMs) /
                        static_cast<float>(translationSweepMs));
                SetLocalTranslation(
                    timing.localTranslation,
                    step.target[0],
                    step.target[1],
                    step.target[2],
                    translationT);
                return timing;
            }
            cursorMs += kSimTranslationSweepMs;

            if (step.movePhase == 16)
            {
                timing.phase = step.movePhase;
                SetLocalTranslation(
                    timing.localTranslation,
                    step.target[0],
                    step.target[1],
                    step.target[2],
                    1.0f);
                return timing;
            }

            if (timing.activeMs < cursorMs + kSimTranslationHoldMs)
            {
                timing.phase = step.movePhase;
                SetLocalTranslation(
                    timing.localTranslation,
                    step.target[0],
                    step.target[1],
                    step.target[2],
                    1.0f);
                return timing;
            }
            cursorMs += kSimTranslationHoldMs;

            if (timing.activeMs < cursorMs + kSimTranslationResetSweepMs)
            {
                timing.phase = step.resetPhase;
                timing.translationActiveMs = timing.activeMs - cursorMs;
                const float resetT =
                    SmoothStep01(
                        static_cast<float>(timing.translationActiveMs) /
                        static_cast<float>(translationResetSweepMs));
                SetLocalTranslation(
                    timing.localTranslation,
                    step.target[0],
                    step.target[1],
                    step.target[2],
                    1.0f - resetT);
                return timing;
            }
            cursorMs += kSimTranslationResetSweepMs;

            if (timing.activeMs < cursorMs + kSimTranslationZeroHoldMs)
            {
                timing.phase = step.resetPhase;
                SetLocalTranslation(timing.localTranslation, 0.0f, 0.0f, 0.0f, 1.0f);
                return timing;
            }
            cursorMs += kSimTranslationZeroHoldMs;
        }

        timing.phase = 16;
        SetLocalTranslation(
            timing.localTranslation,
            0.0f,
            0.0f,
            -kSimLocalTranslationMagnitudeUnits,
            1.0f);
        return timing;
    }

    HeadsetPose GetStubbedHeadsetPose(const SimYawTiming& timing)
    {
        HeadsetPose pose{};
        pose.yawRadians = timing.yawRadians;
        pose.pitchRadians = timing.pitchRadians;
        pose.rollRadians = timing.rollRadians;
        pose.localTranslation[0] = timing.localTranslation[0];
        pose.localTranslation[1] = timing.localTranslation[1];
        pose.localTranslation[2] = timing.localTranslation[2];
        return pose;
    }

    void LogInteractionPhaseTransition(const SimYawTiming& timing)
    {
        const LONG previous = InterlockedExchange(&gLastPhase, timing.phase);
        if (previous == timing.phase)
            return;

        float translationTarget[3]{};
        GetTranslationTargetForPhase(timing.phase, translationTarget);

        KAI_Log("[INTERACTION-PHASE-BEGIN] >>> PHASE %ld/16: %s | PoseProvider=STUB_SIMULATED_YAW_PITCH_RETURN_ROLL_RESET_TRANSLATION_6_AXIS_QUATERNION AppliedYaw=%.3f AppliedPitch=%.3f AppliedRoll=%.3f RotationResetTarget=(0.000 0.000) SourceYawScope=entire-0x17B160-coordinator-call PitchTarget=%.1f RollTarget=%.1f LocalTranslation=(%.3f %.3f %.3f) TranslationTarget=(%.3f %.3f %.3f) TranslationResetBetweenAxes=YES MatrixAYaw=  0%% TargetedLifecycleSnapshot=NO ForcedDirtyMask=0x000 | YawSweep=%lu ms PitchUp=%lu ms PitchReturn=%lu ms RollSweep=%lu ms RotationReset=%lu ms TranslationSweep=%lu ms TranslationHold=%lu ms TranslationReset=%lu ms ZeroHold=%lu ms Hold=%s GimbalLockMitigation=normalized-quaternion-composition <<<",
            static_cast<long>(timing.phase),
            SimYawPhaseName(timing.phase),
            timing.yawDegrees,
            timing.pitchDegrees,
            timing.rollDegrees,
            (timing.phase == 2 || timing.phase == 3)
                ? kSimPitchTargetDegrees
                : 0.0f,
            timing.phase == 4 ? kSimRollTargetDegrees : 0.0f,
            timing.localTranslation[0],
            timing.localTranslation[1],
            timing.localTranslation[2],
            translationTarget[0],
            translationTarget[1],
            translationTarget[2],
            static_cast<unsigned long>(kSimYawSweepMs),
            static_cast<unsigned long>(kSimPitchSweepMs),
            static_cast<unsigned long>(kSimPitchReturnSweepMs),
            static_cast<unsigned long>(kSimRollSweepMs),
            static_cast<unsigned long>(kSimRotationResetSweepMs),
            static_cast<unsigned long>(kSimTranslationSweepMs),
            static_cast<unsigned long>(kSimTranslationHoldMs),
            static_cast<unsigned long>(kSimTranslationResetSweepMs),
            static_cast<unsigned long>(kSimTranslationZeroHoldMs),
            timing.phase == 16
                ? "indefinite"
                : (timing.phase >= 7
                    ? "until next translation axis begins"
                    : (timing.phase == 6
                        ? "until local-right reset begins"
                        : (timing.phase == 5
                            ? "until translation begins"
                            : (timing.phase == 4
                                ? "until yaw/roll reset begins"
                                : (timing.phase == 3
                                    ? "until roll begins"
                                    : (timing.phase == 2
                                        ? "until pitch returns"
                                        : (timing.phase == 1
                                            ? "until pitch begins"
                                            : "until warmup ends"))))))));
    }

    Quaternion MakeAxisAngleQuaternion(float x, float y, float z, float radians)
    {
        const float half = radians * 0.5f;
        const float s = sinf(half);
        Quaternion q{};
        q.x = x * s;
        q.y = y * s;
        q.z = z * s;
        q.w = cosf(half);
        return q;
    }

    Quaternion MultiplyQuaternions(const Quaternion& a, const Quaternion& b)
    {
        Quaternion q{};
        q.x = a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y;
        q.y = a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x;
        q.z = a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w;
        q.w = a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z;
        return q;
    }

    bool NormalizeQuaternion(Quaternion& q)
    {
        const float lengthSquared =
            q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
        if (!IsFiniteFloat(lengthSquared) || lengthSquared < 0.000001f)
            return false;

        const float inverseLength = 1.0f / sqrtf(lengthSquared);
        q.x *= inverseLength;
        q.y *= inverseLength;
        q.z *= inverseLength;
        q.w *= inverseLength;
        return
            IsFiniteFloat(q.x) &&
            IsFiniteFloat(q.y) &&
            IsFiniteFloat(q.z) &&
            IsFiniteFloat(q.w);
    }

    bool BuildPoseRotationMatrix(const HeadsetPose& pose, float matrix[9])
    {
        if (!matrix)
            return false;

        Quaternion yaw =
            MakeAxisAngleQuaternion(0.0f, -1.0f, 0.0f, pose.yawRadians);
        Quaternion pitch =
            MakeAxisAngleQuaternion(1.0f, 0.0f, 0.0f, pose.pitchRadians);
        Quaternion roll =
            MakeAxisAngleQuaternion(0.0f, 0.0f, 1.0f, pose.rollRadians);
        Quaternion combined = MultiplyQuaternions(
            MultiplyQuaternions(yaw, pitch),
            roll);
        if (!NormalizeQuaternion(combined))
            return false;

        const float xx = combined.x * combined.x;
        const float yy = combined.y * combined.y;
        const float zz = combined.z * combined.z;
        const float xy = combined.x * combined.y;
        const float xz = combined.x * combined.z;
        const float yz = combined.y * combined.z;
        const float xw = combined.x * combined.w;
        const float yw = combined.y * combined.w;
        const float zw = combined.z * combined.w;

        matrix[0] = 1.0f - 2.0f * (yy + zz);
        matrix[1] = 2.0f * (xy - zw);
        matrix[2] = 2.0f * (xz + yw);
        matrix[3] = 2.0f * (xy + zw);
        matrix[4] = 1.0f - 2.0f * (xx + zz);
        matrix[5] = 2.0f * (yz - xw);
        matrix[6] = 2.0f * (xz - yw);
        matrix[7] = 2.0f * (yz + xw);
        matrix[8] = 1.0f - 2.0f * (xx + yy);

        for (int index = 0; index < 9; ++index)
        {
            if (!IsFiniteFloat(matrix[index]))
                return false;
        }

        return true;
    }

    bool BuildPoseAdjustedSourceViewMatrix(
        const float before[16],
        const HeadsetPose& pose,
        float after[16],
        float cameraWorldPosition[3])
    {
        if (!before || !after || !cameraWorldPosition || !pose.valid)
            return false;

        if (!IsFiniteFloat(pose.yawRadians) ||
            !IsFiniteFloat(pose.pitchRadians) ||
            !IsFiniteFloat(pose.rollRadians) ||
            !IsFiniteFloat(pose.localTranslation[0]) ||
            !IsFiniteFloat(pose.localTranslation[1]) ||
            !IsFiniteFloat(pose.localTranslation[2]))
        {
            return false;
        }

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

        float poseRotation[9]{};
        if (!BuildPoseRotationMatrix(pose, poseRotation))
            return false;

        float rotated[16]{};
        memcpy(rotated, after, sizeof(rotated));
        for (int row = 0; row < 3; ++row)
        {
            const float x = before[row * 4 + 0];
            const float y = before[row * 4 + 1];
            const float z = before[row * 4 + 2];
            rotated[row * 4 + 0] =
                x * poseRotation[0] +
                y * poseRotation[3] +
                z * poseRotation[6];
            rotated[row * 4 + 1] =
                x * poseRotation[1] +
                y * poseRotation[4] +
                z * poseRotation[7];
            rotated[row * 4 + 2] =
                x * poseRotation[2] +
                y * poseRotation[5] +
                z * poseRotation[8];
        }
        memcpy(after, rotated, sizeof(rotated));

        const float adjustedA = after[0];
        const float adjustedB = after[1];
        const float adjustedC = after[2];
        const float adjustedD = after[4];
        const float adjustedE = after[5];
        const float adjustedF = after[6];
        const float adjustedG = after[8];
        const float adjustedH = after[9];
        const float adjustedI = after[10];
        const float adjustedDeterminant =
            adjustedA * (adjustedE * adjustedI - adjustedF * adjustedH) -
            adjustedB * (adjustedD * adjustedI - adjustedF * adjustedG) +
            adjustedC * (adjustedD * adjustedH - adjustedE * adjustedG);
        if (!IsFiniteFloat(adjustedDeterminant) ||
            fabsf(adjustedDeterminant) < 0.000001f)
        {
            return false;
        }

        const float adjustedInverseDeterminant = 1.0f / adjustedDeterminant;
        const float adjustedInverse[9] = {
            (adjustedE * adjustedI - adjustedF * adjustedH) *
                adjustedInverseDeterminant,
            (adjustedC * adjustedH - adjustedB * adjustedI) *
                adjustedInverseDeterminant,
            (adjustedB * adjustedF - adjustedC * adjustedE) *
                adjustedInverseDeterminant,
            (adjustedF * adjustedG - adjustedD * adjustedI) *
                adjustedInverseDeterminant,
            (adjustedA * adjustedI - adjustedC * adjustedG) *
                adjustedInverseDeterminant,
            (adjustedC * adjustedD - adjustedA * adjustedF) *
                adjustedInverseDeterminant,
            (adjustedD * adjustedH - adjustedE * adjustedG) *
                adjustedInverseDeterminant,
            (adjustedB * adjustedG - adjustedA * adjustedH) *
                adjustedInverseDeterminant,
            (adjustedA * adjustedE - adjustedB * adjustedD) *
                adjustedInverseDeterminant,
        };

        cameraWorldPosition[0] +=
            pose.localTranslation[0] * adjustedInverse[0] +
            pose.localTranslation[1] * adjustedInverse[3] +
            pose.localTranslation[2] * adjustedInverse[6];
        cameraWorldPosition[1] +=
            pose.localTranslation[0] * adjustedInverse[1] +
            pose.localTranslation[1] * adjustedInverse[4] +
            pose.localTranslation[2] * adjustedInverse[7];
        cameraWorldPosition[2] +=
            pose.localTranslation[0] * adjustedInverse[2] +
            pose.localTranslation[1] * adjustedInverse[5] +
            pose.localTranslation[2] * adjustedInverse[8];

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
        const HeadsetPose pose = GetStubbedHeadsetPose(timing);
        LogInteractionPhaseTransition(timing);

        CoordinatorYawMutation mutations[kUpstreamCameraManagerCount]{};
        const bool poseRequested =
            timing.phase >= 1 &&
            (fabsf(pose.yawRadians) >= 0.000001f ||
                fabsf(pose.pitchRadians) >= 0.000001f ||
                fabsf(pose.rollRadians) >= 0.000001f ||
                fabsf(pose.localTranslation[0]) >= 0.000001f ||
                fabsf(pose.localTranslation[1]) >= 0.000001f ||
                fabsf(pose.localTranslation[2]) >= 0.000001f);
        const bool ownsYawMutation =
            poseRequested &&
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
                    BuildPoseAdjustedSourceViewMatrix(
                        mutation.native,
                        pose,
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
            const LONG pitchBucket =
                std::min<LONG>(
                    4,
                    static_cast<LONG>(timing.pitchDegrees / 5.0f));
            const LONG rollBucket =
                std::min<LONG>(
                    4,
                    static_cast<LONG>(timing.rollDegrees / 2.5f));
            const LONG translationBucket =
                std::min<LONG>(
                    4,
                    static_cast<LONG>(
                        (std::max)(
                            fabsf(timing.localTranslation[0]),
                            (std::max)(
                                fabsf(timing.localTranslation[1]),
                                fabsf(timing.localTranslation[2]))) /
                        ((std::max)(
                            fabsf(kSimLocalTranslationMagnitudeUnits) / 4.0f,
                            1.0f))));
            const LONG poseBucket =
                timing.phase * 1000 +
                yawBucket * 100 +
                pitchBucket * 10 +
                rollBucket * 5 +
                translationBucket;
            const LONG previousBucket =
                InterlockedExchange(&gCoordinatorYawLastBucket, poseBucket);
            if (previousBucket != poseBucket)
            {
                for (int slot = 0; slot < kUpstreamCameraManagerCount; ++slot)
                {
                    const CoordinatorYawMutation& mutation = mutations[slot];
                    if (!mutation.written)
                        continue;

                    const LONG logIndex =
                        InterlockedIncrement(&gCoordinatorYawLogs);
                    KAI_Log("[TOP-LEVEL-CAMERA-COORDINATOR-POSE] #%ld CoordinatorCall=%ld Thread=%lu Phase=%s(%ld) ManagerSlot=%d PoseProvider=STUB_SIMULATED_YAW_PITCH_RETURN_ROLL_RESET_TRANSLATION_6_AXIS_QUATERNION NominalYaw=%.3f AppliedYaw=%.3f AppliedPitch=%.3f AppliedRoll=%.3f LocalTranslation=(%.6f %.6f %.6f) Coordinator=Persona5Royal.exe+0x%llX UniqueCaller=Persona5Royal.exe+0x1BB6BC ManagerSlots=Persona5Royal.exe+0x%llX+0x%llX Manager=%p Source=%p Matrix=%p WriteBeforeCoordinator=YES Scope=entire-0x17B160-call IncludesBothManagerUpdates=YES IncludesVisibilityAndListProduction=YES RestoreAtCoordinatorReturn=%s SupersededByEngine=%s MatrixA=DISABLED NativeBuilderHook=DISABLED Lower186AF0Hook=DISABLED Boundary186EEFPatch=DISABLED GimbalLockMitigation=normalized-quaternion-composition RotationResetBeforeTranslation=YES TranslationResetBetweenAxes=YES LocalTranslationSpace=adjusted-camera-local WorldCameraPositionAdjusted=YES CameraWorld=(%.6f %.6f %.6f) BeforeR0=(%.6f %.6f %.6f %.6f) BeforeR1=(%.6f %.6f %.6f %.6f) BeforeR2=(%.6f %.6f %.6f %.6f) BeforeR3=(%.6f %.6f %.6f %.6f) AfterR0=(%.6f %.6f %.6f %.6f) AfterR1=(%.6f %.6f %.6f %.6f) AfterR2=(%.6f %.6f %.6f %.6f) AfterR3=(%.6f %.6f %.6f %.6f)",
                        static_cast<long>(logIndex),
                        static_cast<long>(callIndex),
                        static_cast<unsigned long>(GetCurrentThreadId()),
                        SimYawPhaseName(timing.phase),
                        static_cast<long>(timing.phase),
                        mutation.managerSlot,
                        timing.yawDegrees,
                        timing.yawDegrees,
                        timing.pitchDegrees,
                        timing.rollDegrees,
                        timing.localTranslation[0],
                        timing.localTranslation[1],
                        timing.localTranslation[2],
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
        KAI_Log("[TOP-LEVEL-CAMERA-COORDINATOR-HOOK] Install %s Target=Persona5Royal.exe+0x%llX Address=%p UniqueTopLevelCaller=+0x1BB6BC PoseProvider=STUB_SIMULATED_YAW_PITCH_RETURN_ROLL_RESET_TRANSLATION_6_AXIS_QUATERNION UpstreamPose=YES YawTarget=%.2f PitchTarget=%.2f RollTarget=%.2f RotationResetTarget=(0.00 0.00) LocalTranslationMagnitude=%.2f TranslationAxes=+X,-X,+Y,-Y,+Z,-Z TranslationResetBetweenAxes=YES LocalTranslationSpace=adjusted-camera-local ManagerSlots=Persona5Royal.exe+0x%llX+0x%llX ManagerCount=%d SourcePointer=manager+0x%llX SourceMatrix=source+0x%llX Scope=entire-coordinator-call IncludesManagerUpdatesAndVisibilityListProduction=YES ExactRestoreAtReturn=YES MatrixA=DISABLED LowerYawHooks=DISABLED GimbalLockMitigation=normalized-quaternion-composition CallsOriginal=YES Status=%d",
            ok ? "OK" : "FAILED",
            static_cast<unsigned long long>(kSceneListCoordinatorOffset),
            target,
            kSimYawTargetDegrees,
            kSimPitchTargetDegrees,
            kSimRollTargetDegrees,
            kSimLocalTranslationMagnitudeUnits,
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

        KAI_Log("[TOP-LEVEL-CAMERA-COORDINATOR-POSE-SUMMARY] Calls=%ld Writes=%ld Restores=%ld SupersededByEngine=%ld Failures=%ld Logs=%ld ReleasedOrSuperseded=%s Enabled=YES Target=Persona5Royal.exe+0x%llX UniqueCaller=Persona5Royal.exe+0x1BB6BC PoseProvider=STUB_SIMULATED_YAW_PITCH_RETURN_ROLL_RESET_TRANSLATION_6_AXIS_QUATERNION ManagerSlots=Persona5Royal.exe+0x%llX+0x%llX ManagerCount=%d SourcePointer=manager+0x%llX SourceMatrix=source+0x%llX TargetYaw=%.2f TargetPitch=%.2f TargetRoll=%.2f RotationResetTarget=(0.00 0.00) LocalTranslationMagnitude=%.2f TranslationAxes=+X,-X,+Y,-Y,+Z,-Z TranslationResetBetweenAxes=YES LocalTranslationSpace=adjusted-camera-local Scope=entire-coordinator-call IncludesManagerUpdatesAndVisibilityListProduction=YES ExactRestoreAtReturn=YES MatrixA=DISABLED LowerYawHooks=DISABLED GimbalLockMitigation=normalized-quaternion-composition",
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
            kSimYawTargetDegrees,
            kSimPitchTargetDegrees,
            kSimRollTargetDegrees,
            kSimLocalTranslationMagnitudeUnits);
    }

    DWORD WINAPI ControlThreadProc(void*)
    {
        KAI_Log("[BUILD] %s", kBuildId);
        KAI_Log("[INFO] Coordinator-source pose build. Runtime mutation keeps confirmed yaw, pitches up, returns pitch to zero, adds controlled roll, resets yaw and roll back to zero, then tests local translation in +X, -X, +Y, -Y, +Z, and -Z. Each non-final translation returns to zero before the next direction starts. Pose composition uses normalized quaternions before producing the row-vector source matrix; local translation is applied in adjusted camera-local space after rotation reset. Matrix A, CPU D0, D3D upload hooks, Capstone surveys, OpenXR packages, traversal hooks, branch patches, page guards, hardware breakpoints, F3 capture, and other legacy probes remain removed from the active code path.");
        KAI_Log("[INFO] PoseProvider=STUB_SIMULATED_YAW_PITCH_RETURN_ROLL_RESET_TRANSLATION_6_AXIS_QUATERNION WarmupMs=%lu YawSweepMs=%lu PitchDelayAfterYawMs=%lu PitchUpSweepMs=%lu PitchHoldMs=%lu PitchReturnSweepMs=%lu RollDelayAfterPitchMs=%lu RollSweepMs=%lu RotationResetDelayAfterRollMs=%lu RotationResetSweepMs=%lu TranslationDelayAfterResetMs=%lu TranslationSweepMs=%lu TranslationHoldMs=%lu TranslationResetSweepMs=%lu TranslationZeroHoldMs=%lu Hold=indefinite TargetYaw=%.2f TargetPitch=%.2f TargetRoll=%.2f RotationResetTarget=(0.00 0.00) LocalTranslationMagnitude=%.2f TranslationAxes=+X,-X,+Y,-Y,+Z,-Z TranslationResetBetweenAxes=YES ManagerSlots=Persona5Royal.exe+0x%llX+0x%llX SourcePointer=manager+0x%llX SourceMatrix=source+0x%llX F10=shutdown.",
            static_cast<unsigned long>(kSimYawWarmupMs),
            static_cast<unsigned long>(kSimYawSweepMs),
            static_cast<unsigned long>(kSimPitchDelayAfterYawMs),
            static_cast<unsigned long>(kSimPitchSweepMs),
            static_cast<unsigned long>(kSimPitchHoldMs),
            static_cast<unsigned long>(kSimPitchReturnSweepMs),
            static_cast<unsigned long>(kSimRollDelayAfterPitchMs),
            static_cast<unsigned long>(kSimRollSweepMs),
            static_cast<unsigned long>(kSimRotationResetDelayAfterRollMs),
            static_cast<unsigned long>(kSimRotationResetSweepMs),
            static_cast<unsigned long>(kSimTranslationDelayAfterResetMs),
            static_cast<unsigned long>(kSimTranslationSweepMs),
            static_cast<unsigned long>(kSimTranslationHoldMs),
            static_cast<unsigned long>(kSimTranslationResetSweepMs),
            static_cast<unsigned long>(kSimTranslationZeroHoldMs),
            kSimYawTargetDegrees,
            kSimPitchTargetDegrees,
            kSimRollTargetDegrees,
            kSimLocalTranslationMagnitudeUnits,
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
