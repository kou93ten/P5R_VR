#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include <d3d11.h>
#include <intrin.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <algorithm>
#include "DebugLog.h"
#include "MinHook.h"
#include <capstone/capstone.h>

#pragma comment(lib, "d3d11.lib")

namespace
{
    constexpr const char* kBuildId = "KAI_SIM_YAW_180_DRAW_COMMAND_CALLBACK_DISASM_NO_F3_2026-07-17_CA";
    constexpr UINT kCameraUploadSize = 0x1C00;
    constexpr int kMaxCaptures = 4;
    constexpr int kTopChangedRegions = 8;
    constexpr int kTopPlaneRegions = 12;
    constexpr int kTopFrustumArrayRegions = 12;
    constexpr int kMaxCandidateUploads = 64;
    constexpr int kTopCandidateLogs = 8;
    constexpr int kTopCpuD0OwnerChangedRegions = 16;
    constexpr int kTopPackedBlockChangedRegions = 6;
    constexpr int kTopPackedBlockCorrelations = 6;
    constexpr int kTopProbeReadinessRows = 4;
    constexpr float kPackedCorrelationLargeMotionMinMagnitude = 100.0f;
    constexpr int kPreferredCandidateMinSamples = 500;
    constexpr UINT kPreferredCandidateMinChangedFloat4s = 6;
    constexpr LONG kMaxSourceGuardIgnoredReads = 16;
    constexpr LONG kMaxProducerIgnoredHits = 64;
    constexpr uintptr_t kHwWatchOffsets[] = { 0x00, 0x30, 0x40, 0x80 };
    constexpr DWORD kAutoStartDelayMs = 5000;
    constexpr DWORD kAutoCaptureIntervalMs = 2500;
    constexpr DWORD kAutoArmTimeoutMs = 3000;
    constexpr DWORD kAutoRetryDelayMs = 1000;
    constexpr bool kEnableFrustumUploadWriteProbe = false;
    constexpr bool kEnablePackedSimulatedYawWriteProbe = true;
    constexpr bool kEnablePackedSimulatedYawOwnerSourceWriteProbe = true;
    constexpr bool kEnableAllThreadMatrixSourceWatch = false;
    constexpr bool kEnablePostCaptureHardwareTrace = false;
    constexpr bool kEnableVerbosePostCaptureFrustumDump = false;
    constexpr bool kEnableKnownLeadDisassembly = true;
    constexpr bool kEnableCpuCameraProducerHook = false;
    constexpr bool kEnableCpuCameraSourceMemoryScan = false;
    constexpr bool kEnablePackedPivotSourceCensus = true;
    constexpr bool kEnablePackedPivotSourceProjectionWriteProbe = false;
    constexpr bool kEnableCpuCameraCallsiteOneShot = false;
    constexpr bool kEnableCpuDstConsumerWatch = false;
    constexpr bool kEnableCpuD0BlockCopyHook = true;
    constexpr bool kEnableDeferredDrawCallsiteSurvey = true;
    constexpr bool kEnableDrawCommandSubmitSurvey = true;
    constexpr uintptr_t kCpuCameraProducerOffset = 0x1F8540;
    constexpr uintptr_t kCpuCameraCallsiteOffset = 0x1F73AC;
    constexpr uintptr_t kCpuCameraCallsiteReturnOffset = 0x1F73B1;
    constexpr uintptr_t kCpuD0BlockCopyOffset = 0x17BD20;
    constexpr uintptr_t kDrawCommandSubmitOffset = 0x1F57E0;
    constexpr uintptr_t kCpuD0BlockCopyReturnOffset = 0x21F1CE;
    constexpr uintptr_t kCpuPackedCopyReturnMinOffset = 0x21F18A;
    constexpr uintptr_t kCpuPackedCopyReturnMaxOffset = 0x21F460;
    constexpr size_t kCpuD0BlockCopySize = 0xD0;
    constexpr size_t kCpuPackedCopyMaxReadSize = 0x400;
    constexpr size_t kCpuD0SourceOwnerBackOffset = 0xB0;
    constexpr size_t kCpuD0SourceOwnerReadSize = 0x400;
    constexpr size_t kCpuD0OwnerVerboseFloatLimit = 0x200;
    constexpr int kMaxCpuD0OwnerPointerLogs = 24;
    constexpr LONG kMaxCpuCameraCallsiteSamples = 8;
    constexpr LONG kMaxCpuD0BlockCopyLogs = 2;
    constexpr LONG kMaxCpuPackedCopyLogs = 32;
    constexpr LONG kMaxCpuPackedBranchMapLogs = 24;
    constexpr int kMaxCpuCameraReturnSamples = 8;
    constexpr int kTopCpuCameraUploadMatches = 6;
    constexpr int kTopCpuD0UploadMatches = 8;
    constexpr DWORD kCpuCameraCallsiteSampleIntervalMs = 1500;
    constexpr LONG kMaxCpuCameraHookLogs = 48;
    constexpr int kMaxCpuCameraSourceScanMatches = 16;
    constexpr uintptr_t kCpuCameraSourceScanMinAddress = 0x170000000ULL;
    constexpr uintptr_t kCpuCameraSourceScanMaxAddress = 0x1A0000000ULL;
    constexpr size_t kCpuCameraSourceScanChunkSize = 0x10000;
    constexpr size_t kCpuCameraSourceScanMaxBytes = 512ULL * 1024ULL * 1024ULL;
    constexpr size_t kPackedPivotSourceCensusMaxBytes = 1024ULL * 1024ULL * 1024ULL;
    constexpr int kMaxPackedPivotSourceCensusMatches = 32;
    constexpr int kMaxPackedPivotSourceProjectionProbeCandidates = 2;
    constexpr float kPackedPivotSourceCensusTolerance = 0.05f;
    constexpr float kFrustumProbeDistanceScale = 1.25f;
    constexpr DWORD kPackedSimYawWarmupMs = 5000;
    constexpr DWORD kPackedSimYawPhaseMs = 8000;
    constexpr DWORD kPackedSimYawSweepMs = 6000;
    constexpr float kPackedSimYawTargetDegrees = 180.0f;
    constexpr UINT kPackedKind2PivotRowOffset = 0x080;
    constexpr size_t kPackedOwnerFlagWordOffset = 0x3B4;
    constexpr uint32_t kPackedKind3DirtyFlagBit = 0x8;
    constexpr uint32_t kPackedKind9DirtyFlagBit = 0x200;
    constexpr uintptr_t kPackedKind1ManagerReturnOffset = 0x21F18A;
    constexpr uintptr_t kPackedKind2ReturnOffset = 0x21F1CE;
    constexpr uintptr_t kPackedKind3ReturnOffset = 0x21F213;
    constexpr uintptr_t kPackedKind9ReturnOffset = 0x21F326;
    constexpr size_t kPackedKind1ManagerSize = 0x80;
    constexpr size_t kPackedKind2Size = 0xD0;
    constexpr size_t kPackedKind3Size = 0xC0;
    constexpr size_t kPackedKind9Size = 0x50;
    constexpr long long kPackedKind1ManagerOwnerOffset = 0x0030;
    constexpr long long kPackedKind2OwnerOffset = 0x00B0;
    constexpr long long kPackedKind3OwnerOffset = 0x0180;
    constexpr long long kPackedKind9OwnerOffset = 0x02A0;
    constexpr int kMaxPackedSimYawOwnerMutations = 48;
    constexpr int kMaxDeferredDrawCallsites = 32;
    constexpr LONG kDeferredDrawSurveySampleStride = 256;
    constexpr DWORD kDeferredDrawSurveySummaryMs = 5000;
    constexpr int kMaxDeferredDrawStackSignatures = 32;
    constexpr int kDeferredDrawStackFramesToCapture = 16;
    constexpr int kDeferredDrawGameFramesToKeep = 6;
    constexpr int kMaxDrawCommandSubmitEntries = 32;
    constexpr LONG kDrawCommandSubmitSampleStride = 512;
    constexpr DWORD kDrawCommandSubmitSummaryMs = 5000;

    using UpdateSubresourceFn = void(STDMETHODCALLTYPE*)(
        ID3D11DeviceContext*,
        ID3D11Resource*,
        UINT,
        const D3D11_BOX*,
        const void*,
        UINT,
        UINT);

    using MapFn = HRESULT(STDMETHODCALLTYPE*)(
        ID3D11DeviceContext*,
        ID3D11Resource*,
        UINT,
        D3D11_MAP,
        UINT,
        D3D11_MAPPED_SUBRESOURCE*);

    using UnmapFn = void(STDMETHODCALLTYPE*)(
        ID3D11DeviceContext*,
        ID3D11Resource*,
        UINT);

    using CreateDeferredContextFn = HRESULT(STDMETHODCALLTYPE*)(
        ID3D11Device*,
        UINT,
        ID3D11DeviceContext**);

    using CpuCameraProducerFn = void(__fastcall*)(void*, const void*);
    using CpuBlockCopyFn = void* (__fastcall*)(void*, const void*, size_t);
    using DrawCommandSubmitFn = void(__fastcall*)(void*);
    using DrawIndexedFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, INT);
    using DrawFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT);
    using DrawIndexedInstancedFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, INT, UINT);
    using DrawInstancedFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, UINT);

    struct Capture
    {
        uint8_t bytes[kCameraUploadSize]{};
        ID3D11Resource* resource = nullptr;
        const void* srcData = nullptr;
        UINT srcRowPitch = 0;
        UINT srcDepthPitch = 0;
        int sourceSamples = 0;
        float candidateScore = 0.0f;
        UINT changedFloat4s = 0;
        void* returnAddress = nullptr;
        DWORD threadId = 0;
        char source[32]{};
        LARGE_INTEGER qpc{};
        uint8_t cpuD0Bytes[kCpuD0BlockCopySize]{};
        void* cpuD0Dst = nullptr;
        const void* cpuD0Src = nullptr;
        LONG cpuD0CallIndex = 0;
        DWORD cpuD0ThreadId = 0;
        LARGE_INTEGER cpuD0Qpc{};
        bool cpuD0Valid = false;
        uint8_t cpuD0OwnerBytes[kCpuD0SourceOwnerReadSize]{};
        const void* cpuD0OwnerBase = nullptr;
        bool cpuD0OwnerValid = false;
    };

    struct PlaneScore
    {
        UINT offset = 0;
        float score = 0.0f;
        float avgNormalLen = 0.0f;
        float maxAbsD = 0.0f;
    };

    struct ChangeScore
    {
        UINT offset = 0;
        float score = 0.0f;
    };

    struct PlaneArrayYawScore
    {
        UINT offset = 0;
        float score = 0.0f;
        float normalDelta = 0.0f;
        float distanceDelta = 0.0f;
        float avgNormalLen = 0.0f;
        float maxAbsD = 0.0f;
    };

    struct MappedCameraBuffer
    {
        ID3D11Resource* resource = nullptr;
        void* data = nullptr;
    };

    struct CandidateUpload
    {
        ID3D11Resource* resource = nullptr;
        void* returnAddress = nullptr;
        const void* lastSrcData = nullptr;
        UINT lastSrcRowPitch = 0;
        UINT lastSrcDepthPitch = 0;
        DWORD threadId = 0;
        char source[32]{};
        uint8_t first[kCameraUploadSize]{};
        uint8_t last[kCameraUploadSize]{};
        uint8_t lastCpuD0Bytes[kCpuD0BlockCopySize]{};
        void* lastCpuD0Dst = nullptr;
        const void* lastCpuD0Src = nullptr;
        LONG lastCpuD0CallIndex = 0;
        DWORD lastCpuD0ThreadId = 0;
        LARGE_INTEGER lastCpuD0Qpc{};
        bool lastCpuD0Valid = false;
        uint8_t lastCpuD0OwnerBytes[kCpuD0SourceOwnerReadSize]{};
        const void* lastCpuD0OwnerBase = nullptr;
        bool lastCpuD0OwnerValid = false;
        int samples = 0;
    };

    struct CandidateScore
    {
        int index = -1;
        float score = 0.0f;
        UINT changedFloat4s = 0;
    };

    struct CpuCameraReturnSample
    {
        LONG sampleIndex = 0;
        DWORD threadId = 0;
        DWORD tick = 0;
        uintptr_t src = 0;
        uintptr_t dst = 0;
        uintptr_t r8 = 0;
        uintptr_t r10 = 0;
        bool srcLooks = false;
        bool dstLooks = false;
        float srcRows[4][4]{};
        float dstRows[4][4]{};
    };

    struct CpuD0BlockSnapshot
    {
        uint8_t bytes[kCpuD0BlockCopySize]{};
        void* dst = nullptr;
        const void* src = nullptr;
        LONG callIndex = 0;
        DWORD threadId = 0;
        LARGE_INTEGER qpc{};
        bool valid = false;
        uint8_t ownerBytes[kCpuD0SourceOwnerReadSize]{};
        const void* ownerBase = nullptr;
        bool ownerValid = false;
    };

    struct CpuPackedBranchMapEntry
    {
        uintptr_t retOffset = 0;
        long long srcOwnerOffset = -1;
        size_t size = 0;
        LONG firstCallIndex = 0;
        int finiteRows = 0;
    };

    struct PackedBlockInfo
    {
        const char* label = "";
        UINT ownerOffset = 0;
        UINT size = 0;
        int submitKind = -1;
        uintptr_t retOffset = 0;
    };

    struct PackedBlockCorrelation
    {
        UINT baseOffset = 0;
        UINT otherOffset = 0;
        float absCosine = 0.0f;
        float cosine = 0.0f;
        float baseMagnitude = 0.0f;
        float otherMagnitude = 0.0f;
    };

    struct PackedSimYawOwnerMutation
    {
        uintptr_t address = 0;
        float before[4]{};
        float after[4]{};
        bool valid = false;
    };

    struct PackedPivotSourceProjectionCandidate
    {
        uintptr_t base = 0;
        uintptr_t regionBase = 0;
        size_t regionSize = 0;
        float error = 0.0f;
        int censusRank = 0;
        bool valid = false;
    };

    struct DeferredDrawCallsiteEntry
    {
        uintptr_t returnOffset = 0;
        char kind[24]{};
        uint64_t sampledCalls = 0;
        uint64_t primaryTotal = 0;
        uint64_t secondaryTotal = 0;
        UINT maxPrimary = 0;
        DWORD firstThread = 0;
    };

    struct DeferredDrawStackEntry
    {
        uintptr_t frames[kDeferredDrawGameFramesToKeep]{};
        int frameCount = 0;
        uint64_t sampledCalls = 0;
        uint64_t primaryTotal = 0;
        UINT maxPrimary = 0;
        DWORD firstThread = 0;
    };

    struct DrawCommandSubmitEntry
    {
        uintptr_t firstCallbackOffset = 0;
        uintptr_t firstCallbackRaw = 0;
        uintptr_t firstCursor = 0;
        uintptr_t firstWords[4]{};
        uint64_t sampledCalls = 0;
        uint64_t phaseCalls[5]{};
        DWORD firstThread = 0;
    };

    UpdateSubresourceFn gOriginalUpdateSubresource = nullptr;
    UpdateSubresourceFn gOriginalDeferredUpdateSubresource = nullptr;
    MapFn gOriginalMap = nullptr;
    UnmapFn gOriginalUnmap = nullptr;
    CreateDeferredContextFn gOriginalCreateDeferredContext = nullptr;
    DrawIndexedFn gOriginalDeferredDrawIndexed = nullptr;
    DrawFn gOriginalDeferredDraw = nullptr;
    DrawIndexedInstancedFn gOriginalDeferredDrawIndexedInstanced = nullptr;
    DrawInstancedFn gOriginalDeferredDrawInstanced = nullptr;
    CpuCameraProducerFn gOriginalCpuCameraProducer = nullptr;
    CpuBlockCopyFn gOriginalCpuD0BlockCopy = nullptr;
    DrawCommandSubmitFn gOriginalDrawCommandSubmit = nullptr;
    void* gDeferredUpdateSubresourceTarget = nullptr;
    void* gDeferredDrawIndexedTarget = nullptr;
    void* gDeferredDrawTarget = nullptr;
    void* gDeferredDrawIndexedInstancedTarget = nullptr;
    void* gDeferredDrawInstancedTarget = nullptr;

    HMODULE gDllModule = nullptr;
    HANDLE gControlThread = nullptr;
    volatile LONG gRunning = 1;
    PVOID gSourceGuardVeh = nullptr;
    volatile LONG gSourceGuardArmed = 0;
    volatile LONG gSourceGuardDone = 0;
    volatile LONG gSourceGuardNeedsRearm = 0;
    volatile LONG gSourceGuardIgnoredReads = 0;
    uintptr_t gSourceGuardPage = 0;
    uintptr_t gSourceGuardTargetStart = 0;
    uintptr_t gSourceGuardTargetEnd = 0;
    size_t gSourceGuardTargetSize = 0;
    DWORD gSourceGuardOldProtect = 0;
    DWORD gPageSize = 0x1000;
    volatile LONG gHwWatchInstallRequested = 0;
    volatile LONG gHwWatchInstalled = 0;
    volatile LONG gHwWatchDone = 0;
    volatile LONG gHwWatchStage = 0;
    volatile LONG gHwWatchAllThreadsInstallRequested = 0;
    volatile LONG gHwWatchAllThreadsArmed = 0;
    DWORD gHwWatchThreadId = 0;
    uintptr_t gHwWatchBase = 0;
    uintptr_t gHwWatchUpstreamBase = 0;
    uintptr_t gHwWatchProducerBase = 0;
    uintptr_t gHwWatchMatrixSourceBase = 0;
    uintptr_t gHwWatchAllThreadsBase = 0;
    volatile LONG gHwProducerIgnoredHits = 0;
    volatile LONG gFrustumProbeWrites = 0;
    volatile LONG gFrustumProbeLastMode = 0;
    volatile LONG gPackedSimYawProbeWrites = 0;
    volatile LONG gPackedSimYawOwnerSourceWrites = 0;
    volatile LONG gPackedSimYawOwnerSourceRestores = 0;
    volatile LONG gPackedSimYawProbeLastPhase = -1;
    volatile LONG gPackedSimYawDirtyForces = 0;
    volatile LONG gPackedPivotSourceProjectionCandidateCount = 0;
    volatile LONG gPackedPivotSourceProbeWrites = 0;
    volatile LONG gPackedPivotSourceProbeSkips = 0;
    volatile LONG gPackedPivotSourcePostCensusTimingArmed = 0;
    ULONGLONG gPackedSimYawProbeStartMs = 0;
    volatile LONG gPackedSimYawPivotValid = 0;
    float gPackedSimYawPivot[3]{};
    PackedSimYawOwnerMutation gPackedSimYawOwnerMutations[kMaxPackedSimYawOwnerMutations]{};
    PackedPivotSourceProjectionCandidate gPackedPivotSourceProjectionCandidates[kMaxPackedPivotSourceProjectionProbeCandidates]{};
    volatile LONG gCpuCameraProducerCalls = 0;
    volatile LONG gCpuCameraProducerLogs = 0;
    volatile LONG gCpuD0BlockCopyCalls = 0;
    volatile LONG gCpuD0BlockCopyLogs = 0;
    volatile LONG gCpuPackedCopyLogs = 0;
    volatile LONG gCpuPackedBranchMapLogs = 0;
    volatile LONG gCpuCameraCallsiteBpArmed = 0;
    volatile LONG gCpuCameraCallsiteBpDone = 0;
    volatile LONG gCpuCameraCallsiteBpHits = 0;
    volatile LONG gCpuCameraReturnBpArmed = 0;
    volatile DWORD gCpuCameraCallsiteNextArmAt = 0;
    uintptr_t gCpuCameraCallsiteAddress = 0;
    uint8_t gCpuCameraCallsiteOriginalByte = 0;
    uintptr_t gCpuCameraReturnAddress = 0;
    uint8_t gCpuCameraReturnOriginalByte = 0;
    LONG gCpuCameraPendingSample = 0;
    uintptr_t gCpuCameraPendingSrc = 0;
    uintptr_t gCpuCameraPendingDst = 0;
    uintptr_t gCpuCameraPendingR8 = 0;
    uintptr_t gCpuCameraPendingR10 = 0;
    volatile LONG gCpuCameraReturnSampleWrite = 0;
    volatile LONG gCpuCameraReturnSampleCount = 0;
    CpuCameraReturnSample gCpuCameraReturnSamples[kMaxCpuCameraReturnSamples]{};
    volatile LONG gDeferredDrawSurveySamples = 0;
    DWORD gDeferredDrawSurveyLastSummaryAt = 0;
    DeferredDrawCallsiteEntry gDeferredDrawCallsites[kMaxDeferredDrawCallsites]{};
    int gDeferredDrawCallsiteCount = 0;
    DeferredDrawStackEntry gDeferredDrawStacks[kMaxDeferredDrawStackSignatures]{};
    int gDeferredDrawStackCount = 0;
    volatile LONG gDrawCommandSubmitSamples = 0;
    DWORD gDrawCommandSubmitLastSummaryAt = 0;
    DrawCommandSubmitEntry gDrawCommandSubmitEntries[kMaxDrawCommandSubmitEntries]{};
    int gDrawCommandSubmitEntryCount = 0;

    // 0 = idle, 1 = collecting candidate uploads, 2 = one capture is ready.
    // The control thread arms captures automatically; render hooks only copy when armed.
    volatile LONG gCaptureState = 0;
    Capture gPendingCapture{};
    Capture gCaptures[kMaxCaptures]{};
    int gCaptureCount = 0;
    CpuD0BlockSnapshot gLatestCpuD0Block{};
    CpuPackedBranchMapEntry gCpuPackedBranchMap[16]{};
    int gCpuPackedBranchMapCount = 0;

    CRITICAL_SECTION gMapLock;
    CRITICAL_SECTION gCandidateLock;
    CRITICAL_SECTION gCpuD0Lock;
    CRITICAL_SECTION gDrawSurveyLock;
    MappedCameraBuffer gMappedCameraBuffers[32]{};
    CandidateUpload gCandidateUploads[kMaxCandidateUploads]{};

    bool IsFiniteFloat(float v)
    {
        return std::isfinite(v) != 0;
    }

    void ArmStableSourceGuardForAddress(const void* srcData, const char* reason);
    void ArmSourceGuardForAddress(const void* srcData, size_t targetSize, const char* reason);
    bool SafeReadBytes(const void* address, void* out, size_t size);
    void RequestHwWriteWatchFromCaptures();
    void ScheduleHwWriteWatchInstall(DWORD threadId);
    void ArmCpuDstConsumerWatchInContext(CONTEXT* ctx, uintptr_t dstBase, LONG sampleIndex);
    uintptr_t ModuleImageSize(HMODULE module);

    bool IsCameraSizedBuffer(ID3D11Resource* resource)
    {
        if (!resource)
            return false;

        ID3D11Buffer* buffer = nullptr;
        if (FAILED(resource->QueryInterface(__uuidof(ID3D11Buffer), reinterpret_cast<void**>(&buffer))) || !buffer)
            return false;

        D3D11_BUFFER_DESC desc{};
        buffer->GetDesc(&desc);
        buffer->Release();

        return desc.ByteWidth == kCameraUploadSize;
    }

    bool ReadFiniteFloat4FromBytes(const uint8_t* bytes, UINT offset, float out[4])
    {
        if (!bytes || offset + sizeof(float) * 4 > kCameraUploadSize)
            return false;

        memcpy(out, bytes + offset, sizeof(float) * 4);
        return IsFiniteFloat(out[0]) && IsFiniteFloat(out[1]) &&
            IsFiniteFloat(out[2]) && IsFiniteFloat(out[3]);
    }

    CandidateScore ScoreCandidateUpload(const CandidateUpload& candidate, int index)
    {
        CandidateScore result{};
        result.index = index;

        if (candidate.samples < 2)
            return result;

        for (UINT offset = 0; offset + 16 <= kCameraUploadSize; offset += 16)
        {
            float a[4]{};
            float b[4]{};
            if (!ReadFiniteFloat4FromBytes(candidate.first, offset, a) ||
                !ReadFiniteFloat4FromBytes(candidate.last, offset, b))
            {
                continue;
            }

            float maxAbs = 0.0f;
            float delta = 0.0f;
            for (int lane = 0; lane < 4; ++lane)
            {
                maxAbs = std::max(maxAbs, fabsf(a[lane]));
                maxAbs = std::max(maxAbs, fabsf(b[lane]));
                delta += fabsf(b[lane] - a[lane]);
            }

            if (maxAbs > 1000000.0f || delta <= 0.00001f)
                continue;

            result.score += delta;
            ++result.changedFloat4s;
        }

        return result;
    }

    void ResetCandidateUploads()
    {
        EnterCriticalSection(&gCandidateLock);
        memset(gCandidateUploads, 0, sizeof(gCandidateUploads));
        LeaveCriticalSection(&gCandidateLock);
    }

    void CollectCandidateUpload(
        ID3D11Resource* resource,
        const void* data,
        void* returnAddress,
        const char* source,
        UINT srcRowPitch,
        UINT srcDepthPitch)
    {
        if (!resource || !data || !source)
            return;

        if (InterlockedCompareExchange(&gCaptureState, 1, 1) != 1)
            return;

        EnterCriticalSection(&gCandidateLock);

        CandidateUpload* target = nullptr;
        for (auto& candidate : gCandidateUploads)
        {
            if (candidate.resource == resource &&
                candidate.returnAddress == returnAddress &&
                strcmp(candidate.source, source) == 0)
            {
                target = &candidate;
                break;
            }
        }

        if (!target)
        {
            for (auto& candidate : gCandidateUploads)
            {
                if (!candidate.resource)
                {
                    target = &candidate;
                    target->resource = resource;
                    target->returnAddress = returnAddress;
            target->threadId = GetCurrentThreadId();
            target->lastSrcData = data;
            target->lastSrcRowPitch = srcRowPitch;
            target->lastSrcDepthPitch = srcDepthPitch;
            snprintf(target->source, sizeof(target->source), "%s", source);
            memcpy(target->first, data, kCameraUploadSize);
            break;
                }
            }
        }

        if (target)
        {
            memcpy(target->last, data, kCameraUploadSize);
            target->lastSrcData = data;
            target->lastSrcRowPitch = srcRowPitch;
            target->lastSrcDepthPitch = srcDepthPitch;
            target->threadId = GetCurrentThreadId();
            EnterCriticalSection(&gCpuD0Lock);
            if (gLatestCpuD0Block.valid)
            {
                memcpy(target->lastCpuD0Bytes, gLatestCpuD0Block.bytes, sizeof(target->lastCpuD0Bytes));
                target->lastCpuD0Dst = gLatestCpuD0Block.dst;
                target->lastCpuD0Src = gLatestCpuD0Block.src;
                target->lastCpuD0CallIndex = gLatestCpuD0Block.callIndex;
                target->lastCpuD0ThreadId = gLatestCpuD0Block.threadId;
                target->lastCpuD0Qpc = gLatestCpuD0Block.qpc;
                target->lastCpuD0Valid = true;
                memcpy(target->lastCpuD0OwnerBytes, gLatestCpuD0Block.ownerBytes, sizeof(target->lastCpuD0OwnerBytes));
                target->lastCpuD0OwnerBase = gLatestCpuD0Block.ownerBase;
                target->lastCpuD0OwnerValid = gLatestCpuD0Block.ownerValid;
            }
            LeaveCriticalSection(&gCpuD0Lock);
            ++target->samples;
        }

        LeaveCriticalSection(&gCandidateLock);
    }

    bool FinalizeCandidateWindowOnControlThread()
    {
        CandidateUpload local[kMaxCandidateUploads]{};

        EnterCriticalSection(&gCandidateLock);
        memcpy(local, gCandidateUploads, sizeof(local));
        memset(gCandidateUploads, 0, sizeof(gCandidateUploads));
        LeaveCriticalSection(&gCandidateLock);

        CandidateScore best[kTopCandidateLogs]{};
        CandidateScore preferred{};
        int bestCount = 0;
        int totalCandidates = 0;
        bool hasPreferred = false;

        for (int i = 0; i < kMaxCandidateUploads; ++i)
        {
            if (!local[i].resource)
                continue;

            ++totalCandidates;
            CandidateScore score = ScoreCandidateUpload(local[i], i);
            const CandidateUpload& candidate = local[i];

            const bool isPreferred =
                score.score > 0.0001f &&
                score.changedFloat4s >= kPreferredCandidateMinChangedFloat4s &&
                candidate.samples >= kPreferredCandidateMinSamples &&
                strcmp(candidate.source, "DeferredUpdateSubresource") == 0;

            if (isPreferred && (!hasPreferred || score.score > preferred.score))
            {
                preferred = score;
                hasPreferred = true;
            }

            int insertAt = bestCount;
            for (int j = 0; j < bestCount; ++j)
            {
                if (score.score > best[j].score)
                {
                    insertAt = j;
                    break;
                }
            }

            if (insertAt >= kTopCandidateLogs)
                continue;

            if (bestCount < kTopCandidateLogs)
                ++bestCount;

            for (int j = bestCount - 1; j > insertAt; --j)
                best[j] = best[j - 1];

            best[insertAt] = score;
        }

        KAI_Log("[CANDIDATE-WINDOW] Observed %d unique 0x1C00 uploads. Top yaw-changing candidates:", totalCandidates);
        for (int rank = 0; rank < bestCount; ++rank)
        {
            const CandidateScore& score = best[rank];
            const CandidateUpload& candidate = local[score.index];
            float first0[4]{};
            float last0[4]{};
            ReadFiniteFloat4FromBytes(candidate.first, 0, first0);
            ReadFiniteFloat4FromBytes(candidate.last, 0, last0);

            KAI_Log("[CANDIDATE-WINDOW] rank=%02d score=%.6f changedFloat4s=%u samples=%d resource=%p source=%s return=%p first0=(%.5f %.5f %.5f %.5f) last0=(%.5f %.5f %.5f %.5f)",
                rank + 1,
                score.score,
                score.changedFloat4s,
                candidate.samples,
                candidate.resource,
                candidate.source,
                candidate.returnAddress,
                first0[0],
                first0[1],
                first0[2],
                first0[3],
                last0[0],
                last0[1],
                last0[2],
                last0[3]);
        }

        if (bestCount <= 0 || best[0].score <= 0.0001f)
        {
            InterlockedExchange(&gCaptureState, 0);
            KAI_Log("[CANDIDATE-WINDOW] No changing 0x1C00 upload found in this window; skipped static color/screen buffers.");
            return false;
        }

        const CandidateScore& selectedScore = hasPreferred ? preferred : best[0];
        const CandidateUpload& winner = local[selectedScore.index];

        memcpy(gPendingCapture.bytes, winner.last, kCameraUploadSize);
        gPendingCapture.resource = winner.resource;
        gPendingCapture.srcData = winner.lastSrcData;
        gPendingCapture.srcRowPitch = winner.lastSrcRowPitch;
        gPendingCapture.srcDepthPitch = winner.lastSrcDepthPitch;
        gPendingCapture.sourceSamples = winner.samples;
        gPendingCapture.candidateScore = selectedScore.score;
        gPendingCapture.changedFloat4s = selectedScore.changedFloat4s;
        gPendingCapture.returnAddress = winner.returnAddress;
        gPendingCapture.threadId = winner.threadId;
        snprintf(gPendingCapture.source, sizeof(gPendingCapture.source), "%s", winner.source);
        memcpy(gPendingCapture.cpuD0Bytes, winner.lastCpuD0Bytes, sizeof(gPendingCapture.cpuD0Bytes));
        gPendingCapture.cpuD0Dst = winner.lastCpuD0Dst;
        gPendingCapture.cpuD0Src = winner.lastCpuD0Src;
        gPendingCapture.cpuD0CallIndex = winner.lastCpuD0CallIndex;
        gPendingCapture.cpuD0ThreadId = winner.lastCpuD0ThreadId;
        gPendingCapture.cpuD0Qpc = winner.lastCpuD0Qpc;
        gPendingCapture.cpuD0Valid = winner.lastCpuD0Valid;
        memcpy(gPendingCapture.cpuD0OwnerBytes, winner.lastCpuD0OwnerBytes, sizeof(gPendingCapture.cpuD0OwnerBytes));
        gPendingCapture.cpuD0OwnerBase = winner.lastCpuD0OwnerBase;
        gPendingCapture.cpuD0OwnerValid = winner.lastCpuD0OwnerValid;
        QueryPerformanceCounter(&gPendingCapture.qpc);

        MemoryBarrier();
        InterlockedExchange(&gCaptureState, 2);
        KAI_Log("[CANDIDATE-WINDOW] Selected %s candidate for capture %d/%d: score=%.6f changedFloat4s=%u samples=%d resource=%p source=%s return=%p.",
            hasPreferred ? "preferred high-sample" : "top-score",
            gCaptureCount + 1,
            kMaxCaptures,
            selectedScore.score,
            selectedScore.changedFloat4s,
            winner.samples,
            winner.resource,
            winner.source,
            winner.returnAddress);
        return true;
    }

    void AddMappedCameraBuffer(ID3D11Resource* resource, void* data)
    {
        if (!resource || !data)
            return;

        EnterCriticalSection(&gMapLock);

        for (auto& item : gMappedCameraBuffers)
        {
            if (item.resource == resource)
            {
                item.data = data;
                LeaveCriticalSection(&gMapLock);
                return;
            }
        }

        for (auto& item : gMappedCameraBuffers)
        {
            if (!item.resource)
            {
                item.resource = resource;
                item.data = data;
                LeaveCriticalSection(&gMapLock);
                return;
            }
        }

        LeaveCriticalSection(&gMapLock);
    }

    void* TakeMappedCameraBuffer(ID3D11Resource* resource)
    {
        void* data = nullptr;

        EnterCriticalSection(&gMapLock);
        for (auto& item : gMappedCameraBuffers)
        {
            if (item.resource == resource)
            {
                data = item.data;
                item.resource = nullptr;
                item.data = nullptr;
                break;
            }
        }
        LeaveCriticalSection(&gMapLock);

        return data;
    }

    bool BuildFrustumUploadWriteProbe(
        ID3D11Resource* dstResource,
        const void* srcData,
        void* returnAddress,
        uint8_t outBytes[kCameraUploadSize])
    {
        if (!kEnableFrustumUploadWriteProbe ||
            !srcData ||
            !outBytes ||
            gCaptureCount < kMaxCaptures)
        {
            return false;
        }

        const Capture& selected = gCaptures[0];
        if (selected.resource != dstResource ||
            selected.srcData != srcData ||
            selected.returnAddress != returnAddress ||
            strcmp(selected.source, "DeferredUpdateSubresource") != 0)
        {
            return false;
        }

        if (!SafeReadBytes(srcData, outBytes, kCameraUploadSize))
            return false;

        constexpr UINT kProbeOffsets[] = { 0x0030, 0x0060 };
        constexpr int kProbeOffsetCount = static_cast<int>(sizeof(kProbeOffsets) / sizeof(kProbeOffsets[0]));
        constexpr float kMinUnitPlaneNormalLength = 0.98f;
        constexpr float kMaxUnitPlaneNormalLength = 1.02f;

        struct ModifiedPlane
        {
            UINT offset = 0;
            float normalLength = 0.0f;
            float beforeD = 0.0f;
            float afterD = 0.0f;
        };

        ModifiedPlane modified[kProbeOffsetCount]{};
        int modifiedRows = 0;
        for (UINT offset : kProbeOffsets)
        {
            float row[4]{};
            memcpy(row, outBytes + offset, sizeof(row));
            if (!IsFiniteFloat(row[0]) || !IsFiniteFloat(row[1]) ||
                !IsFiniteFloat(row[2]) || !IsFiniteFloat(row[3]))
            {
                continue;
            }

            const float normalLength = sqrtf(row[0] * row[0] + row[1] * row[1] + row[2] * row[2]);
            if (!IsFiniteFloat(normalLength) ||
                normalLength < kMinUnitPlaneNormalLength ||
                normalLength > kMaxUnitPlaneNormalLength)
            {
                continue;
            }

            ModifiedPlane& entry = modified[modifiedRows];
            entry.offset = offset;
            entry.normalLength = normalLength;
            entry.beforeD = row[3];

            row[3] *= kFrustumProbeDistanceScale;
            entry.afterD = row[3];

            memcpy(outBytes + offset, row, sizeof(row));
            ++modifiedRows;
        }

        const LONG writeCount = InterlockedIncrement(&gFrustumProbeWrites);
        if (writeCount <= 32 || (writeCount % 480) == 1)
        {
            KAI_Log("[FRUSTUM-OPPOSED-PAIR-NUDGE] #%ld ModifiedRows=%d Scale=%.2f Resource=%p SrcData=%p Return=%p UnitLenRange=%.2f..%.2f M0=0x%04X len=%.6f d=%.3f->%.3f M1=0x%04X len=%.6f d=%.3f->%.3f",
                static_cast<long>(writeCount),
                modifiedRows,
                kFrustumProbeDistanceScale,
                dstResource,
                srcData,
                returnAddress,
                kMinUnitPlaneNormalLength,
                kMaxUnitPlaneNormalLength,
                modified[0].offset, modified[0].normalLength, modified[0].beforeD, modified[0].afterD,
                modified[1].offset, modified[1].normalLength, modified[1].beforeD, modified[1].afterD);
        }

        return true;
    }

    void STDMETHODCALLTYPE HookUpdateSubresource(
        ID3D11DeviceContext* context,
        ID3D11Resource* dstResource,
        UINT dstSubresource,
        const D3D11_BOX* dstBox,
        const void* srcData,
        UINT srcRowPitch,
        UINT srcDepthPitch)
    {
        void* returnAddress = _ReturnAddress();
        if (!dstBox && gCaptureState == 1 && IsCameraSizedBuffer(dstResource))
            CollectCandidateUpload(
                dstResource,
                srcData,
                returnAddress,
                "UpdateSubresource",
                srcRowPitch,
                srcDepthPitch);

        uint8_t modifiedUpload[kCameraUploadSize]{};
        const void* uploadSrcData = srcData;
        if (!dstBox &&
            BuildFrustumUploadWriteProbe(dstResource, srcData, returnAddress, modifiedUpload))
        {
            uploadSrcData = modifiedUpload;
        }

        gOriginalUpdateSubresource(
            context,
            dstResource,
            dstSubresource,
            dstBox,
            uploadSrcData,
            srcRowPitch,
            srcDepthPitch);
    }

    void STDMETHODCALLTYPE HookDeferredUpdateSubresource(
        ID3D11DeviceContext* context,
        ID3D11Resource* dstResource,
        UINT dstSubresource,
        const D3D11_BOX* dstBox,
        const void* srcData,
        UINT srcRowPitch,
        UINT srcDepthPitch)
    {
        void* returnAddress = _ReturnAddress();
        if (!dstBox && gCaptureState == 1 && IsCameraSizedBuffer(dstResource))
            CollectCandidateUpload(
                dstResource,
                srcData,
                returnAddress,
                "DeferredUpdateSubresource",
                srcRowPitch,
                srcDepthPitch);

        uint8_t modifiedUpload[kCameraUploadSize]{};
        const void* uploadSrcData = srcData;
        if (!dstBox &&
            BuildFrustumUploadWriteProbe(dstResource, srcData, returnAddress, modifiedUpload))
        {
            uploadSrcData = modifiedUpload;
        }

        gOriginalDeferredUpdateSubresource(
            context,
            dstResource,
            dstSubresource,
            dstBox,
            uploadSrcData,
            srcRowPitch,
            srcDepthPitch);

        if (!dstBox &&
            InterlockedCompareExchange(&gHwWatchInstallRequested, 1, 1) == 1 &&
            InterlockedCompareExchange(&gHwWatchInstalled, 0, 0) == 0 &&
            InterlockedCompareExchange(&gHwWatchDone, 0, 0) == 0 &&
            reinterpret_cast<uintptr_t>(srcData) == gHwWatchBase)
        {
            if (InterlockedCompareExchange(&gHwWatchInstallRequested, 0, 1) == 1)
            {
                const DWORD threadId = GetCurrentThreadId();
                KAI_Log("[HW-WRITE-INSTALL-SCHEDULE] Base=%p Thread=%lu Return=%p",
                    reinterpret_cast<void*>(gHwWatchBase),
                    static_cast<unsigned long>(threadId),
                    returnAddress);
                ScheduleHwWriteWatchInstall(threadId);
            }
        }
    }

    uintptr_t GameReturnOffset(void* returnAddress)
    {
        HMODULE exe = GetModuleHandleW(nullptr);
        const uintptr_t exeBase = reinterpret_cast<uintptr_t>(exe);
        const uintptr_t ret = reinterpret_cast<uintptr_t>(returnAddress);
        return exeBase && ret >= exeBase ? ret - exeBase : 0;
    }

    int CaptureGameStackOffsets(uintptr_t frames[kDeferredDrawGameFramesToKeep])
    {
        if (!frames)
            return 0;

        void* stack[kDeferredDrawStackFramesToCapture]{};
        const USHORT captured = RtlCaptureStackBackTrace(0, kDeferredDrawStackFramesToCapture, stack, nullptr);
        HMODULE exe = GetModuleHandleW(nullptr);
        const uintptr_t exeBase = reinterpret_cast<uintptr_t>(exe);
        const uintptr_t exeSize = ModuleImageSize(exe);
        if (!exeBase || !exeSize)
            return 0;

        int kept = 0;
        for (USHORT i = 0; i < captured && kept < kDeferredDrawGameFramesToKeep; ++i)
        {
            const uintptr_t address = reinterpret_cast<uintptr_t>(stack[i]);
            if (address < exeBase || address >= exeBase + exeSize)
                continue;

            const uintptr_t offset = address - exeBase;
            if (kept > 0 && frames[kept - 1] == offset)
                continue;

            frames[kept++] = offset;
        }

        return kept;
    }

    bool SameDrawStackSignature(const DeferredDrawStackEntry& entry, const uintptr_t frames[kDeferredDrawGameFramesToKeep], int frameCount)
    {
        if (entry.frameCount != frameCount)
            return false;
        for (int i = 0; i < frameCount; ++i)
        {
            if (entry.frames[i] != frames[i])
                return false;
        }
        return true;
    }

    void FormatDrawStackSignature(const DeferredDrawStackEntry& entry, char* out, size_t outSize)
    {
        if (!out || outSize <= 0)
            return;

        out[0] = '\0';
        size_t used = 0;
        for (int i = 0; i < entry.frameCount; ++i)
        {
            const int written = snprintf(
                out + used,
                outSize > used ? outSize - used : 0,
                "%s+0x%llX",
                i == 0 ? "" : " <- ",
                static_cast<unsigned long long>(entry.frames[i]));
            if (written <= 0)
                break;

            used += static_cast<size_t>(written);
            if (used >= outSize)
            {
                out[outSize - 1] = '\0';
                break;
            }
        }
    }

    LONG CurrentPackedSimYawPhaseForSurvey()
    {
        const ULONGLONG start = gPackedSimYawProbeStartMs;
        if (!start)
            return 0;

        const ULONGLONG now = GetTickCount64();
        const ULONGLONG elapsed64 = now >= start ? now - start : 0;
        if (elapsed64 < kPackedSimYawWarmupMs)
            return 0;

        const ULONGLONG active = elapsed64 - kPackedSimYawWarmupMs;
        return static_cast<LONG>((active / kPackedSimYawPhaseMs) % 4) + 1;
    }

    uintptr_t GameOffsetIfInExe(uintptr_t address)
    {
        HMODULE exe = GetModuleHandleW(nullptr);
        const uintptr_t exeBase = reinterpret_cast<uintptr_t>(exe);
        const uintptr_t exeSize = ModuleImageSize(exe);
        if (!exeBase || !exeSize || address < exeBase || address >= exeBase + exeSize)
            return 0;

        return address - exeBase;
    }

    void LogDrawCommandSubmitSummaryLocked(const char* reason)
    {
        DrawCommandSubmitEntry local[kMaxDrawCommandSubmitEntries]{};
        const int count = std::min(gDrawCommandSubmitEntryCount, kMaxDrawCommandSubmitEntries);
        for (int i = 0; i < count; ++i)
            local[i] = gDrawCommandSubmitEntries[i];

        std::sort(local, local + count, [](const DrawCommandSubmitEntry& a, const DrawCommandSubmitEntry& b)
        {
            return a.sampledCalls > b.sampledCalls;
        });

        KAI_Log("[DRAW-COMMAND-SUBMIT] Summary Reason=%s UniqueCallbacks=%d TotalSampled=%ld SampleStride=%ld",
            reason ? reason : "periodic",
            count,
            static_cast<long>(InterlockedCompareExchange(&gDrawCommandSubmitSamples, 0, 0)),
            static_cast<long>(kDrawCommandSubmitSampleStride));

        const int logCount = std::min(count, 12);
        for (int i = 0; i < logCount; ++i)
        {
            const DrawCommandSubmitEntry& entry = local[i];
            KAI_Log("[DRAW-COMMAND-SUBMIT] rank=%02d Callback=%s0x%llX Raw=%p SampledCalls=%llu PhaseCalls=(%llu,%llu,%llu,%llu,%llu) FirstCursor=%p Words=(%p,%p,%p,%p) FirstThread=%lu",
                i + 1,
                entry.firstCallbackOffset ? "Persona5Royal.exe+" : "raw=",
                static_cast<unsigned long long>(entry.firstCallbackOffset ? entry.firstCallbackOffset : entry.firstCallbackRaw),
                reinterpret_cast<void*>(entry.firstCallbackRaw),
                static_cast<unsigned long long>(entry.sampledCalls),
                static_cast<unsigned long long>(entry.phaseCalls[0]),
                static_cast<unsigned long long>(entry.phaseCalls[1]),
                static_cast<unsigned long long>(entry.phaseCalls[2]),
                static_cast<unsigned long long>(entry.phaseCalls[3]),
                static_cast<unsigned long long>(entry.phaseCalls[4]),
                reinterpret_cast<void*>(entry.firstCursor),
                reinterpret_cast<void*>(entry.firstWords[0]),
                reinterpret_cast<void*>(entry.firstWords[1]),
                reinterpret_cast<void*>(entry.firstWords[2]),
                reinterpret_cast<void*>(entry.firstWords[3]),
                static_cast<unsigned long>(entry.firstThread));
        }
    }

    void RecordDrawCommandSubmit(void* commandCursor)
    {
        if (!kEnableDrawCommandSubmitSurvey || !commandCursor)
            return;

        const LONG sampleIndex = InterlockedIncrement(&gDrawCommandSubmitSamples);
        if (kDrawCommandSubmitSampleStride > 1 &&
            ((sampleIndex - 1) % kDrawCommandSubmitSampleStride) != 0)
        {
            return;
        }

        uintptr_t words[4]{};
        if (!SafeReadBytes(commandCursor, words, sizeof(words)))
            return;

        const uintptr_t callbackRaw = words[0];
        const uintptr_t callbackOffset = GameOffsetIfInExe(callbackRaw);
        const LONG phase = CurrentPackedSimYawPhaseForSurvey();
        const int phaseIndex = phase >= 0 && phase <= 4 ? static_cast<int>(phase) : 0;
        const DWORD now = GetTickCount();

        EnterCriticalSection(&gDrawSurveyLock);

        DrawCommandSubmitEntry* entry = nullptr;
        for (int i = 0; i < gDrawCommandSubmitEntryCount; ++i)
        {
            if (gDrawCommandSubmitEntries[i].firstCallbackRaw == callbackRaw)
            {
                entry = &gDrawCommandSubmitEntries[i];
                break;
            }
        }

        if (!entry && gDrawCommandSubmitEntryCount < kMaxDrawCommandSubmitEntries)
        {
            entry = &gDrawCommandSubmitEntries[gDrawCommandSubmitEntryCount++];
            entry->firstCallbackOffset = callbackOffset;
            entry->firstCallbackRaw = callbackRaw;
            entry->firstCursor = reinterpret_cast<uintptr_t>(commandCursor);
            memcpy(entry->firstWords, words, sizeof(words));
            entry->firstThread = GetCurrentThreadId();
            KAI_Log("[DRAW-COMMAND-SUBMIT-NEW] Index=%d Callback=%s0x%llX Raw=%p Cursor=%p Words=(%p,%p,%p,%p) Phase=%ld Thread=%lu",
                gDrawCommandSubmitEntryCount,
                callbackOffset ? "Persona5Royal.exe+" : "raw=",
                static_cast<unsigned long long>(callbackOffset ? callbackOffset : callbackRaw),
                reinterpret_cast<void*>(callbackRaw),
                commandCursor,
                reinterpret_cast<void*>(words[0]),
                reinterpret_cast<void*>(words[1]),
                reinterpret_cast<void*>(words[2]),
                reinterpret_cast<void*>(words[3]),
                static_cast<long>(phase),
                static_cast<unsigned long>(entry->firstThread));
        }

        if (entry)
        {
            ++entry->sampledCalls;
            ++entry->phaseCalls[phaseIndex];
        }

        if (!gDrawCommandSubmitLastSummaryAt ||
            now - gDrawCommandSubmitLastSummaryAt >= kDrawCommandSubmitSummaryMs)
        {
            gDrawCommandSubmitLastSummaryAt = now;
            LogDrawCommandSubmitSummaryLocked("periodic");
        }

        LeaveCriticalSection(&gDrawSurveyLock);
    }

    void __fastcall HookDrawCommandSubmit(void* commandCursor)
    {
        RecordDrawCommandSubmit(commandCursor);
        gOriginalDrawCommandSubmit(commandCursor);
    }

    void LogDeferredDrawSurveySummaryLocked(const char* reason)
    {
        DeferredDrawCallsiteEntry local[kMaxDeferredDrawCallsites]{};
        const int count = std::min(gDeferredDrawCallsiteCount, kMaxDeferredDrawCallsites);
        for (int i = 0; i < count; ++i)
            local[i] = gDeferredDrawCallsites[i];

        std::sort(local, local + count, [](const DeferredDrawCallsiteEntry& a, const DeferredDrawCallsiteEntry& b)
        {
            return a.sampledCalls > b.sampledCalls;
        });

        KAI_Log("[DEFERRED-DRAW-SURVEY] Summary Reason=%s UniqueCallsites=%d TotalSampled=%ld SampleStride=%ld",
            reason ? reason : "periodic",
            count,
            static_cast<long>(InterlockedCompareExchange(&gDeferredDrawSurveySamples, 0, 0)),
            static_cast<long>(kDeferredDrawSurveySampleStride));

        const int logCount = std::min(count, 12);
        for (int i = 0; i < logCount; ++i)
        {
            const DeferredDrawCallsiteEntry& entry = local[i];
            KAI_Log("[DEFERRED-DRAW-SURVEY] rank=%02d Return=Persona5Royal.exe+0x%llX Kind=%s SampledCalls=%llu PrimaryTotal=%llu SecondaryTotal=%llu MaxPrimary=%u FirstThread=%lu",
                i + 1,
                static_cast<unsigned long long>(entry.returnOffset),
                entry.kind,
                static_cast<unsigned long long>(entry.sampledCalls),
                static_cast<unsigned long long>(entry.primaryTotal),
                static_cast<unsigned long long>(entry.secondaryTotal),
                entry.maxPrimary,
                static_cast<unsigned long>(entry.firstThread));
        }

        DeferredDrawStackEntry stackLocal[kMaxDeferredDrawStackSignatures]{};
        const int stackCount = std::min(gDeferredDrawStackCount, kMaxDeferredDrawStackSignatures);
        for (int i = 0; i < stackCount; ++i)
            stackLocal[i] = gDeferredDrawStacks[i];

        std::sort(stackLocal, stackLocal + stackCount, [](const DeferredDrawStackEntry& a, const DeferredDrawStackEntry& b)
        {
            return a.sampledCalls > b.sampledCalls;
        });

        const int stackLogCount = std::min(stackCount, 12);
        for (int i = 0; i < stackLogCount; ++i)
        {
            char signature[256]{};
            FormatDrawStackSignature(stackLocal[i], signature, sizeof(signature));
            KAI_Log("[DEFERRED-DRAW-STACK] rank=%02d SampledCalls=%llu PrimaryTotal=%llu MaxPrimary=%u FirstThread=%lu Frames=%s",
                i + 1,
                static_cast<unsigned long long>(stackLocal[i].sampledCalls),
                static_cast<unsigned long long>(stackLocal[i].primaryTotal),
                stackLocal[i].maxPrimary,
                static_cast<unsigned long>(stackLocal[i].firstThread),
                signature);
        }
    }

    void RecordDeferredDrawCallsite(const char* kind, void* returnAddress, UINT primary, UINT secondary)
    {
        if (!kEnableDeferredDrawCallsiteSurvey || !kind || !returnAddress)
            return;

        const LONG sampleIndex = InterlockedIncrement(&gDeferredDrawSurveySamples);
        if (kDeferredDrawSurveySampleStride > 1 &&
            ((sampleIndex - 1) % kDeferredDrawSurveySampleStride) != 0)
        {
            return;
        }

        const uintptr_t retOffset = GameReturnOffset(returnAddress);
        if (!retOffset)
            return;

        EnterCriticalSection(&gDrawSurveyLock);

        DeferredDrawCallsiteEntry* entry = nullptr;
        for (int i = 0; i < gDeferredDrawCallsiteCount; ++i)
        {
            if (gDeferredDrawCallsites[i].returnOffset == retOffset &&
                strcmp(gDeferredDrawCallsites[i].kind, kind) == 0)
            {
                entry = &gDeferredDrawCallsites[i];
                break;
            }
        }

        if (!entry && gDeferredDrawCallsiteCount < kMaxDeferredDrawCallsites)
        {
            entry = &gDeferredDrawCallsites[gDeferredDrawCallsiteCount++];
            entry->returnOffset = retOffset;
            entry->firstThread = GetCurrentThreadId();
            snprintf(entry->kind, sizeof(entry->kind), "%s", kind);
            KAI_Log("[DEFERRED-DRAW-CALLSITE] New Return=Persona5Royal.exe+0x%llX Kind=%s FirstPrimary=%u FirstSecondary=%u Thread=%lu",
                static_cast<unsigned long long>(retOffset),
                kind,
                primary,
                secondary,
                static_cast<unsigned long>(entry->firstThread));
        }

        if (entry)
        {
            ++entry->sampledCalls;
            entry->primaryTotal += primary;
            entry->secondaryTotal += secondary;
            entry->maxPrimary = std::max(entry->maxPrimary, primary);
        }

        uintptr_t frames[kDeferredDrawGameFramesToKeep]{};
        const int frameCount = CaptureGameStackOffsets(frames);
        if (frameCount > 0)
        {
            DeferredDrawStackEntry* stackEntry = nullptr;
            for (int i = 0; i < gDeferredDrawStackCount; ++i)
            {
                if (SameDrawStackSignature(gDeferredDrawStacks[i], frames, frameCount))
                {
                    stackEntry = &gDeferredDrawStacks[i];
                    break;
                }
            }

            if (!stackEntry && gDeferredDrawStackCount < kMaxDeferredDrawStackSignatures)
            {
                stackEntry = &gDeferredDrawStacks[gDeferredDrawStackCount++];
                stackEntry->frameCount = frameCount;
                stackEntry->firstThread = GetCurrentThreadId();
                memcpy(stackEntry->frames, frames, sizeof(stackEntry->frames));

                char signature[256]{};
                FormatDrawStackSignature(*stackEntry, signature, sizeof(signature));
                KAI_Log("[DEFERRED-DRAW-STACK-NEW] Index=%d Kind=%s FirstPrimary=%u Frames=%s",
                    gDeferredDrawStackCount,
                    kind,
                    primary,
                    signature);
            }

            if (stackEntry)
            {
                ++stackEntry->sampledCalls;
                stackEntry->primaryTotal += primary;
                stackEntry->maxPrimary = std::max(stackEntry->maxPrimary, primary);
            }
        }

        const DWORD now = GetTickCount();
        if (!gDeferredDrawSurveyLastSummaryAt ||
            now - gDeferredDrawSurveyLastSummaryAt >= kDeferredDrawSurveySummaryMs)
        {
            gDeferredDrawSurveyLastSummaryAt = now;
            LogDeferredDrawSurveySummaryLocked("periodic");
        }

        LeaveCriticalSection(&gDrawSurveyLock);
    }

    void STDMETHODCALLTYPE HookDeferredDrawIndexed(
        ID3D11DeviceContext* context,
        UINT indexCount,
        UINT startIndexLocation,
        INT baseVertexLocation)
    {
        RecordDeferredDrawCallsite("DrawIndexed", _ReturnAddress(), indexCount, startIndexLocation);
        gOriginalDeferredDrawIndexed(context, indexCount, startIndexLocation, baseVertexLocation);
    }

    void STDMETHODCALLTYPE HookDeferredDraw(
        ID3D11DeviceContext* context,
        UINT vertexCount,
        UINT startVertexLocation)
    {
        RecordDeferredDrawCallsite("Draw", _ReturnAddress(), vertexCount, startVertexLocation);
        gOriginalDeferredDraw(context, vertexCount, startVertexLocation);
    }

    void STDMETHODCALLTYPE HookDeferredDrawIndexedInstanced(
        ID3D11DeviceContext* context,
        UINT indexCountPerInstance,
        UINT instanceCount,
        UINT startIndexLocation,
        INT baseVertexLocation,
        UINT startInstanceLocation)
    {
        RecordDeferredDrawCallsite("DrawIndexedInstanced", _ReturnAddress(), indexCountPerInstance, instanceCount);
        gOriginalDeferredDrawIndexedInstanced(
            context,
            indexCountPerInstance,
            instanceCount,
            startIndexLocation,
            baseVertexLocation,
            startInstanceLocation);
    }

    void STDMETHODCALLTYPE HookDeferredDrawInstanced(
        ID3D11DeviceContext* context,
        UINT vertexCountPerInstance,
        UINT instanceCount,
        UINT startVertexLocation,
        UINT startInstanceLocation)
    {
        RecordDeferredDrawCallsite("DrawInstanced", _ReturnAddress(), vertexCountPerInstance, instanceCount);
        gOriginalDeferredDrawInstanced(context, vertexCountPerInstance, instanceCount, startVertexLocation, startInstanceLocation);
    }

    bool InstallDeferredContextHooks(ID3D11DeviceContext* context)
    {
        if (!context)
            return false;

        void** vtable = *reinterpret_cast<void***>(context);
        void* updateTarget = vtable[48];
        if (!updateTarget)
            return false;

        bool ok = true;
        if (gDeferredUpdateSubresourceTarget != updateTarget)
        {
            MH_STATUS status = MH_CreateHook(
                updateTarget,
                HookDeferredUpdateSubresource,
                reinterpret_cast<void**>(&gOriginalDeferredUpdateSubresource));

            if (status == MH_ERROR_ALREADY_CREATED)
                status = MH_OK;

            const bool updateOk = status == MH_OK && MH_EnableHook(updateTarget) == MH_OK;
            if (updateOk)
                gDeferredUpdateSubresourceTarget = updateTarget;
            ok = ok && updateOk;

            KAI_Log("[HOOKS] Deferred context UpdateSubresource hook %s Context=%p Target=%p",
                updateOk ? "installed" : "failed",
                context,
                updateTarget);
        }

        if (kEnableDeferredDrawCallsiteSurvey)
        {
            struct DrawHookSpec
            {
                const char* name;
                int vtableIndex;
                void* hook;
                void** original;
                void** installedTarget;
            };

            DrawHookSpec specs[] = {
                { "DrawIndexed", 12, reinterpret_cast<void*>(HookDeferredDrawIndexed), reinterpret_cast<void**>(&gOriginalDeferredDrawIndexed), &gDeferredDrawIndexedTarget },
                { "Draw", 13, reinterpret_cast<void*>(HookDeferredDraw), reinterpret_cast<void**>(&gOriginalDeferredDraw), &gDeferredDrawTarget },
                { "DrawIndexedInstanced", 20, reinterpret_cast<void*>(HookDeferredDrawIndexedInstanced), reinterpret_cast<void**>(&gOriginalDeferredDrawIndexedInstanced), &gDeferredDrawIndexedInstancedTarget },
                { "DrawInstanced", 21, reinterpret_cast<void*>(HookDeferredDrawInstanced), reinterpret_cast<void**>(&gOriginalDeferredDrawInstanced), &gDeferredDrawInstancedTarget },
            };

            for (const DrawHookSpec& spec : specs)
            {
                void* target = vtable[spec.vtableIndex];
                if (!target)
                    continue;

                if (*spec.installedTarget && *spec.installedTarget != target)
                {
                    KAI_Log("[HOOKS] Deferred context %s hook skipped Context=%p Target=%p ExistingTarget=%p Reason=DifferentTargetAlreadyInstalled",
                        spec.name,
                        context,
                        target,
                        *spec.installedTarget);
                    continue;
                }

                if (*spec.installedTarget == target)
                    continue;

                MH_STATUS status = MH_CreateHook(target, spec.hook, spec.original);
                if (status == MH_ERROR_ALREADY_CREATED)
                    status = MH_OK;

                const bool drawOk = status == MH_OK && MH_EnableHook(target) == MH_OK;
                if (drawOk)
                    *spec.installedTarget = target;
                ok = ok && drawOk;

                KAI_Log("[HOOKS] Deferred context %s hook %s Context=%p Target=%p",
                    spec.name,
                    drawOk ? "installed" : "failed",
                    context,
                    target);
            }
        }
        return ok;
    }

    HRESULT STDMETHODCALLTYPE HookCreateDeferredContext(
        ID3D11Device* device,
        UINT contextFlags,
        ID3D11DeviceContext** deferredContext)
    {
        HRESULT hr = gOriginalCreateDeferredContext(device, contextFlags, deferredContext);
        if (SUCCEEDED(hr) && deferredContext && *deferredContext)
        {
            KAI_Log("[HOOKS] CreateDeferredContext Context=%p Flags=0x%X",
                *deferredContext,
                contextFlags);
            InstallDeferredContextHooks(*deferredContext);
        }
        return hr;
    }

    HRESULT STDMETHODCALLTYPE HookMap(
        ID3D11DeviceContext* context,
        ID3D11Resource* resource,
        UINT subresource,
        D3D11_MAP mapType,
        UINT mapFlags,
        D3D11_MAPPED_SUBRESOURCE* mappedResource)
    {
        HRESULT hr = gOriginalMap(context, resource, subresource, mapType, mapFlags, mappedResource);

        if (SUCCEEDED(hr) && gCaptureState == 1 && mappedResource && IsCameraSizedBuffer(resource))
            AddMappedCameraBuffer(resource, mappedResource->pData);

        return hr;
    }

    void STDMETHODCALLTYPE HookUnmap(
        ID3D11DeviceContext* context,
        ID3D11Resource* resource,
        UINT subresource)
    {
        if (gCaptureState == 1)
        {
            void* mappedData = TakeMappedCameraBuffer(resource);
            if (mappedData)
                CollectCandidateUpload(resource, mappedData, _ReturnAddress(), "MapUnmap", 0, 0);
        }

        gOriginalUnmap(context, resource, subresource);
    }

    uintptr_t ModuleImageSize(HMODULE module)
    {
        if (!module)
            return 0;

        auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(module);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE)
            return 0;

        auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(
            reinterpret_cast<uint8_t*>(module) + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE)
            return 0;

        return nt->OptionalHeader.SizeOfImage;
    }

    void LogCallsite(void* returnAddress)
    {
        uintptr_t addr = reinterpret_cast<uintptr_t>(returnAddress);
        HMODULE exe = GetModuleHandleW(nullptr);
        uintptr_t exeBase = reinterpret_cast<uintptr_t>(exe);
        uintptr_t exeSize = ModuleImageSize(exe);

        if (addr >= exeBase && addr < exeBase + exeSize)
        {
            KAI_Log("[CALLSITE] Persona5Royal.exe+0x%llX",
                static_cast<unsigned long long>(addr - exeBase));
            return;
        }

        HMODULE module = nullptr;
        char modulePath[MAX_PATH]{};
        if (GetModuleHandleExA(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCSTR>(returnAddress),
            &module) && module)
        {
            GetModuleFileNameA(module, modulePath, MAX_PATH);
            KAI_Log("[CALLSITE] %p in %s+0x%llX",
                returnAddress,
                modulePath,
                static_cast<unsigned long long>(addr - reinterpret_cast<uintptr_t>(module)));
            return;
        }

        KAI_Log("[CALLSITE] %p module=unknown", returnAddress);
    }

    bool ReadFloat4(const Capture& capture, UINT offset, float out[4])
    {
        if (offset + sizeof(float) * 4 > kCameraUploadSize)
            return false;

        memcpy(out, capture.bytes + offset, sizeof(float) * 4);
        return IsFiniteFloat(out[0]) && IsFiniteFloat(out[1]) &&
            IsFiniteFloat(out[2]) && IsFiniteFloat(out[3]);
    }

    bool SafeReadBytes(const void* address, void* out, size_t size);

    float NormalLength(const float p[4])
    {
        return sqrtf(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
    }

    bool LooksLikeReadableMatrix4x4(uintptr_t address, float rows[4][4])
    {
        if (!address || !rows)
            return false;

        if (!SafeReadBytes(reinterpret_cast<void*>(address), rows, sizeof(float) * 16))
            return false;

        for (int r = 0; r < 4; ++r)
        {
            for (int c = 0; c < 4; ++c)
            {
                if (!IsFiniteFloat(rows[r][c]))
                    return false;
            }
        }

        const float len0 = NormalLength(rows[0]);
        const float len1 = NormalLength(rows[1]);
        const float len2 = NormalLength(rows[2]);
        if (!IsFiniteFloat(len0) || !IsFiniteFloat(len1) || !IsFiniteFloat(len2))
            return false;

        if (len0 < 0.25f || len0 > 2.50f ||
            len1 < 0.25f || len1 > 2.50f ||
            len2 < 0.25f || len2 > 2.50f)
        {
            return false;
        }

        return fabsf(rows[3][3] - 1.0f) <= 0.10f;
    }

    bool SafeReadBytes(const void* address, void* out, size_t size)
    {
        if (!address || !out || size == 0)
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

    void LogCodeWindow(const char* label, uintptr_t rip)
    {
        uint8_t bytes[96]{};
        const uintptr_t start = rip >= 32 ? rip - 32 : rip;
        const bool ok = SafeReadBytes(reinterpret_cast<void*>(start), bytes, sizeof(bytes));

        KAI_Log("[%s] Read=%s Start=%p RIP=%p Bytes=%02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X",
            label,
            ok ? "YES" : "NO",
            reinterpret_cast<void*>(start),
            reinterpret_cast<void*>(rip),
            bytes[0], bytes[1], bytes[2], bytes[3],
            bytes[4], bytes[5], bytes[6], bytes[7],
            bytes[8], bytes[9], bytes[10], bytes[11],
            bytes[12], bytes[13], bytes[14], bytes[15]);

        KAI_Log("[%s] +0x10 Bytes=%02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X",
            label,
            bytes[16], bytes[17], bytes[18], bytes[19],
            bytes[20], bytes[21], bytes[22], bytes[23],
            bytes[24], bytes[25], bytes[26], bytes[27],
            bytes[28], bytes[29], bytes[30], bytes[31]);

        KAI_Log("[%s] +0x20 Bytes=%02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X",
            label,
            bytes[32], bytes[33], bytes[34], bytes[35],
            bytes[36], bytes[37], bytes[38], bytes[39],
            bytes[40], bytes[41], bytes[42], bytes[43],
            bytes[44], bytes[45], bytes[46], bytes[47]);

        KAI_Log("[%s] +0x30 Bytes=%02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X",
            label,
            bytes[48], bytes[49], bytes[50], bytes[51],
            bytes[52], bytes[53], bytes[54], bytes[55],
            bytes[56], bytes[57], bytes[58], bytes[59],
            bytes[60], bytes[61], bytes[62], bytes[63]);

        KAI_Log("[%s] +0x40 Bytes=%02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X",
            label,
            bytes[64], bytes[65], bytes[66], bytes[67],
            bytes[68], bytes[69], bytes[70], bytes[71],
            bytes[72], bytes[73], bytes[74], bytes[75],
            bytes[76], bytes[77], bytes[78], bytes[79]);

        KAI_Log("[%s] +0x50 Bytes=%02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X",
            label,
            bytes[80], bytes[81], bytes[82], bytes[83],
            bytes[84], bytes[85], bytes[86], bytes[87],
            bytes[88], bytes[89], bytes[90], bytes[91],
            bytes[92], bytes[93], bytes[94], bytes[95]);
    }

    void LogDisassemblyAtOffset(const char* label, uintptr_t offset, size_t maxInstructions = 10)
    {
        HMODULE exe = GetModuleHandleW(nullptr);
        const uintptr_t exeBase = reinterpret_cast<uintptr_t>(exe);
        const uintptr_t exeSize = ModuleImageSize(exe);
        if (!exeBase || !exeSize || offset >= exeSize)
        {
            KAI_Log("[LEAD-DISASM] %s Offset=0x%llX Read=NO Reason=BadExeRange",
                label,
                static_cast<unsigned long long>(offset));
            return;
        }

        const uintptr_t address = exeBase + offset;
        const size_t wantedRead = std::min<size_t>(0x400, std::max<size_t>(0x90, maxInstructions * 16));
        const size_t maxRead = std::min<size_t>(wantedRead, static_cast<size_t>((exeBase + exeSize) - address));
        uint8_t bytes[0x400]{};
        if (!SafeReadBytes(reinterpret_cast<void*>(address), bytes, maxRead))
        {
            KAI_Log("[LEAD-DISASM] %s Offset=0x%llX Address=%p Read=NO",
                label,
                static_cast<unsigned long long>(offset),
                reinterpret_cast<void*>(address));
            return;
        }

        csh handle = 0;
        if (cs_open(CS_ARCH_X86, CS_MODE_64, &handle) != CS_ERR_OK)
        {
            KAI_Log("[LEAD-DISASM] %s Offset=0x%llX Address=%p CapstoneOpen=FAILED",
                label,
                static_cast<unsigned long long>(offset),
                reinterpret_cast<void*>(address));
            return;
        }

        cs_option(handle, CS_OPT_DETAIL, CS_OPT_OFF);

        cs_insn* insn = nullptr;
        const size_t count = cs_disasm(handle, bytes, maxRead, address, maxInstructions, &insn);
        KAI_Log("[LEAD-DISASM] %s Offset=0x%llX Address=%p Count=%zu",
            label,
            static_cast<unsigned long long>(offset),
            reinterpret_cast<void*>(address),
            count);

        for (size_t i = 0; i < count; ++i)
        {
            const uintptr_t rel = static_cast<uintptr_t>(insn[i].address - exeBase);
            KAI_Log("[LEAD-DISASM] %s +0x%llX: %s %s",
                label,
                static_cast<unsigned long long>(rel),
                insn[i].mnemonic,
                insn[i].op_str);
        }

        if (insn)
            cs_free(insn, count);

        cs_close(&handle);
    }

    void LogKnownLeadDisassembly()
    {
        if (!kEnableKnownLeadDisassembly)
            return;

        KAI_Log("[LEAD-SUMMARY] Confirmed rendered-camera path: owner kind2 -> D0 copy +0x21F1C9 -> upload +0x2ADCE3. This path rotates visible rendering, but kind1/kind3/kind9 tests did not move CPU culling.");
        KAI_Log("[LEAD-SUMMARY] The packed upload family is now classified as render/per-object submission data rather than the CPU culling-frustum owner. Pivot duplicates outside this owner are the active discovery target.");
        KAI_Log("[LEAD-SUMMARY] Runtime mutation is enabled only for the explicit simulated-yaw write probes; final GPU upload mutation, F3, broad breakpoints, and page guards remain disabled.");
        KAI_Log("[LEAD-SUMMARY] BW/BX/BY draw-stack work found traversal loops at +0x1E13E0/+0x1E18C0 feeding command streams into +0x1F57E0. BZ identified 15 stable command callbacks; CA disassembles those callbacks read-only.");
        KAI_Log("[CPU-CAMERA-CANDIDATE] Reclassified +0x1F73AC/+0x1F8540: the caller writes owner+0x70 and sets kind1 dirty bit 0x2. BK proved kind1 is high-frequency per-object world-transform data, so this producer is rejected for culling.");
        KAI_Log("[CPU-CAMERA-CANDIDATE] Direct MinHook at +0x1F8540 and the +0x213759 matrix-source watch remain disabled; they are both crash-prone and now lead into the rejected kind1 path.");
        KAI_Log("[CPU-CAMERA-CANDIDATE] Upload scratch srcData=0x9FB97100 has been stable across runs, but it is only the D3D upload scratch path. It is useful for validation, not the preferred VR rotation write target.");
        KAI_Log("[CPU-CAMERA-CANDIDATE] Upstream global copy source around Persona5Royal.exe+0x2537300 is an intermediate buffer before scratch upload; treat it as secondary until producer hook evidence confirms ownership.");
        KAI_Log("[CPU-CAMERA-CANDIDATE] Latest runtime watch confirmed Persona5Royal.exe+0x5445A8 as the first observed consumer/copy of the CPU packed camera destination.");
        KAI_Log("[CPU-CAMERA-CANDIDATE] Runtime CPU breakpoints and destination hardware watches are disabled in this build after the capture-2 crash. This pass is passive disassembly plus upload/frustum capture only.");
        KAI_Log("[CPU-D0-COPY-CANDIDATE] Disassembly at +0x21F1B6 loads RDX=(RDI+0xB0), R8=0xD0, then calls +0x17BD20. This build also maps sibling packed-copy callers read-only.");

        struct Lead
        {
            const char* label;
            uintptr_t offset;
            size_t maxInstructions;
        };

        const Lead leads[] = {
            { "UploadCaller", 0x2ADCE3, 8 },
            { "ScratchCopy", 0x5442DE, 8 },
            { "UpstreamCopy", 0x5445A4, 8 },
            { "CpuDstConsumerCopy", 0x544580, 24 },
            { "CpuDstConsumerReturnA", 0x21F18A, 16 },
            { "CpuD0BlockCopyCaller", 0x21F1A8, 120 },
            { "CpuPackedBranchAfterKind3", 0x21F232, 80 },
            { "CpuPackedBranchAfterFlag10", 0x21F276, 80 },
            { "CpuPackedBranchBeforeSmall50", 0x21F300, 80 },
            { "CpuPackedBranchSmall50Return", 0x21F326, 32 },
            { "CpuPackedBranchSmall40Return", 0x21F36C, 32 },
            { "CpuD0BlockCopyCallee", 0x17BD20, 24 },
            { "CpuDstConsumerReturnB", 0x1F7190, 16 },
            { "CpuDstConsumerReturnC", 0x1B8768, 16 },
            { "CpuDstConsumerReturnD", 0x1F4990, 16 },
            { "DrawStackRootA", 0x1B8768, 32 },
            { "DrawStackSharedA", 0x1F4B87, 32 },
            { "DrawStackSharedAFunctionStart", 0x1F4B60, 56 },
            { "DrawStackSharedBFunctionStart", 0x1F4A80, 80 },
            { "DrawStackSharedB", 0x1F4AE8, 32 },
            { "DrawStackSubmitFunctionStart", 0x1F57E0, 64 },
            { "DrawStackSubmitLoop", 0x1F57F8, 48 },
            { "DrawStackDrawWrapperFunctionStart", 0x1F71C0, 64 },
            { "DrawStackDrawWrapperCaller", 0x1F71FB, 32 },
            { "DrawCommandCallback_1F6820", 0x1F6820, 56 },
            { "DrawCommandCallback_1F7010", 0x1F7010, 56 },
            { "DrawCommandCallback_1F7220", 0x1F7220, 48 },
            { "DrawCommandCallback_1F7270", 0x1F7270, 64 },
            { "DrawCommandCallback_1F72B0", 0x1F72B0, 48 },
            { "DrawCommandCallback_1F72F0", 0x1F72F0, 48 },
            { "DrawCommandCallback_1F7320", 0x1F7320, 48 },
            { "DrawCommandCallback_1F7480", 0x1F7480, 56 },
            { "DrawCommandCallback_1F7660", 0x1F7660, 64 },
            { "DrawCommandCallback_1F76A0", 0x1F76A0, 64 },
            { "DrawCommandCallback_1F7810", 0x1F7810, 48 },
            { "DrawCommandCallback_1F78A0", 0x1F78A0, 48 },
            { "DrawCommandCallback_1F7950", 0x1F7950, 64 },
            { "DrawCommandCallback_1F7990", 0x1F7990, 48 },
            { "DrawCommandCallback_1F7B90", 0x1F7B90, 48 },
            { "DrawStackTraversalAStart", 0x1E13E0, 96 },
            { "DrawStackBranchA", 0x1E141F, 40 },
            { "DrawStackBranchB", 0x1E1492, 40 },
            { "DrawStackTraversalCStart", 0x1E18C0, 96 },
            { "DrawStackBranchC", 0x1E1930, 40 },
            { "DrawStackHotWrapper", 0x2B0B8E, 24 },
            { "DrawStackLowFreqCaller", 0x5588675, 24 },
            { "DrawStackLowFreqParent", 0x1A5C79, 24 },
            { "DrawStackLowFreqBranch", 0x1E14C3, 24 },
            { "ProducerFunctionStart", 0x1F8540, 18 },
            { "ProducerWrite", 0x1F85E0, 8 },
            { "ProducerStackA", 0x1F73A4, 8 },
            { "ProducerStackB", 0x1F57F8, 8 },
            { "ProducerStackC", 0x1E1930, 8 },
            { "ProducerStackD", 0x1F4AE8, 8 },
            { "MatrixSourceLead", 0x213759, 8 },
            { "MatrixCallerA", 0x204200, 8 },
            { "MatrixCallerB", 0x2042F9, 8 },
            { "MatrixCallerC", 0x23F040, 8 },
        };

        for (const Lead& lead : leads)
            LogDisassemblyAtOffset(lead.label, lead.offset, lead.maxInstructions);
    }

    void LogMatrixRows(const char* label, const float rows[4][4])
    {
        KAI_Log("[%s] R0=(%.6f %.6f %.6f %.6f) R1=(%.6f %.6f %.6f %.6f)",
            label,
            rows[0][0], rows[0][1], rows[0][2], rows[0][3],
            rows[1][0], rows[1][1], rows[1][2], rows[1][3]);
        KAI_Log("[%s] R2=(%.6f %.6f %.6f %.6f) R3=(%.6f %.6f %.6f %.6f)",
            label,
            rows[2][0], rows[2][1], rows[2][2], rows[2][3],
            rows[3][0], rows[3][1], rows[3][2], rows[3][3]);
    }

    bool ReadFloat4FromBlock(const uint8_t* bytes, size_t byteCount, size_t offset, float out[4])
    {
        if (!bytes || !out || offset + sizeof(float) * 4 > byteCount)
            return false;

        memcpy(out, bytes + offset, sizeof(float) * 4);
        for (int i = 0; i < 4; ++i)
        {
            if (!IsFiniteFloat(out[i]))
                return false;
        }

        return true;
    }

    bool ReadOwnerFloat4(const Capture& capture, UINT offset, float out[4])
    {
        if (!capture.cpuD0OwnerValid)
            return false;

        return ReadFloat4FromBlock(
            capture.cpuD0OwnerBytes,
            sizeof(capture.cpuD0OwnerBytes),
            offset,
            out);
    }

    void LogCpuD0BlockRows(const char* label, const uint8_t* bytes, size_t byteCount)
    {
        static constexpr size_t kOffsets[] = {
            0x00, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70, 0x80, 0x90, 0xA0, 0xB0, 0xC0
        };

        for (size_t offset : kOffsets)
        {
            float v[4]{};
            if (!ReadFloat4FromBlock(bytes, byteCount, offset, v))
            {
                KAI_Log("[%s] offset=0x%04llX unreadable-or-nonfinite",
                    label,
                    static_cast<unsigned long long>(offset));
                continue;
            }

            KAI_Log("[%s] offset=0x%04llX (%.6f %.6f %.6f %.6f)",
                label,
                static_cast<unsigned long long>(offset),
                v[0], v[1], v[2], v[3]);
        }
    }

    int CountFiniteNonzeroFloat4Rows(const uint8_t* bytes, size_t byteCount)
    {
        if (!bytes || byteCount < 0x10)
            return 0;

        int count = 0;
        for (size_t offset = 0; offset + 0x10 <= byteCount; offset += 0x10)
        {
            float v[4]{};
            if (!ReadFloat4FromBlock(bytes, byteCount, offset, v))
                continue;

            float maxAbs = 0.0f;
            for (float lane : v)
                maxAbs = std::max(maxAbs, fabsf(lane));

            if (maxAbs >= 0.00001f)
                ++count;
        }

        return count;
    }

    void LogPackedCopyRows(const char* label, const uint8_t* bytes, size_t byteCount)
    {
        if (!bytes || byteCount < 0x10)
            return;

        for (size_t offset = 0; offset + 0x10 <= byteCount; offset += 0x10)
        {
            float v[4]{};
            if (!ReadFloat4FromBlock(bytes, byteCount, offset, v))
            {
                KAI_Log("[%s] offset=0x%04llX unreadable-or-nonfinite",
                    label,
                    static_cast<unsigned long long>(offset));
                continue;
            }

            KAI_Log("[%s] offset=0x%04llX (%.6f %.6f %.6f %.6f)",
                label,
                static_cast<unsigned long long>(offset),
                v[0], v[1], v[2], v[3]);
        }
    }

    void InferPackedBranchMetadata(uintptr_t retOffset, int& submitKind, int& flagBit, int& flagWordOffset, const char*& submitApi)
    {
        submitKind = -1;
        flagBit = -1;
        flagWordOffset = -1;
        submitApi = "UNKNOWN";

        switch (retOffset)
        {
        case 0x21F18A:
            submitKind = 1;
            flagBit = 0x2;
            flagWordOffset = 0x3B4;
            submitApi = "0x21A810";
            break;
        case 0x21F1CE:
            submitKind = 2;
            flagBit = 0x4;
            flagWordOffset = 0x3B4;
            submitApi = "0x21A810";
            break;
        case 0x21F213:
            submitKind = 3;
            flagBit = 0x8;
            flagWordOffset = 0x3B4;
            submitApi = "0x21A810";
            break;
        case 0x21F258:
            submitKind = 4;
            flagBit = 0x10;
            flagWordOffset = 0x3B4;
            submitApi = "0x21A810";
            break;
        case 0x21F29C:
            submitKind = 5;
            flagBit = 0x20;
            flagWordOffset = 0x3B4;
            submitApi = "0x21A810";
            break;
        case 0x21F2E0:
            submitKind = 6;
            flagBit = 0x40;
            flagWordOffset = 0x3B4;
            submitApi = "0x21A810";
            break;
        case 0x21F326:
            submitKind = 9;
            flagBit = 0x200;
            flagWordOffset = 0x3B4;
            submitApi = "0x21A810";
            break;
        case 0x21F36C:
            submitKind = 10;
            flagBit = 0x400;
            flagWordOffset = 0x3B4;
            submitApi = "0x21A810";
            break;
        case 0x21F3B2:
            submitKind = 11;
            flagBit = 0x800;
            flagWordOffset = 0x3B4;
            submitApi = "0x21A810";
            break;
        case 0x21F3F8:
            submitKind = 12;
            flagBit = 0x1000;
            flagWordOffset = 0x3B4;
            submitApi = "0x21A810";
            break;
        case 0x21F44E:
            submitKind = 0;
            flagBit = 0x1;
            flagWordOffset = 0x624;
            submitApi = "0x21A7D0";
            break;
        default:
            break;
        }
    }

    void LogPackedBranchMap(uintptr_t retOffset, long long srcOwnerOffset, size_t size, LONG callIndex, const uint8_t* srcBytes, size_t byteCount)
    {
        if (srcOwnerOffset < 0)
            return;

        const int finiteRows = CountFiniteNonzeroFloat4Rows(srcBytes, byteCount);
        int mapIndex = -1;
        bool shouldLog = false;

        EnterCriticalSection(&gCpuD0Lock);
        for (int i = 0; i < gCpuPackedBranchMapCount; ++i)
        {
            const CpuPackedBranchMapEntry& entry = gCpuPackedBranchMap[i];
            if (entry.retOffset == retOffset &&
                entry.srcOwnerOffset == srcOwnerOffset &&
                entry.size == size)
            {
                mapIndex = i;
                break;
            }
        }

        if (mapIndex < 0 &&
            gCpuPackedBranchMapCount < static_cast<int>(sizeof(gCpuPackedBranchMap) / sizeof(gCpuPackedBranchMap[0])))
        {
            mapIndex = gCpuPackedBranchMapCount++;
            CpuPackedBranchMapEntry& entry = gCpuPackedBranchMap[mapIndex];
            entry.retOffset = retOffset;
            entry.srcOwnerOffset = srcOwnerOffset;
            entry.size = size;
            entry.firstCallIndex = callIndex;
            entry.finiteRows = finiteRows;
            shouldLog = true;
        }
        LeaveCriticalSection(&gCpuD0Lock);

        if (!shouldLog)
            return;

        const LONG logIndex = InterlockedIncrement(&gCpuPackedBranchMapLogs);
        if (logIndex > kMaxCpuPackedBranchMapLogs)
            return;

        int submitKind = -1;
        int flagBit = -1;
        int flagWordOffset = -1;
        const char* submitApi = "UNKNOWN";
        InferPackedBranchMetadata(retOffset, submitKind, flagBit, flagWordOffset, submitApi);

        if (flagBit >= 0)
        {
            KAI_Log("[PACKED-BRANCH-MAP] #%ld ReturnOffset=0x%llX OwnerOffsetHex=%s0x%04llX Size=0x%llX SubmitKind=%d FlagWord=owner+0x%03X FlagBit=0x%X SubmitApi=%s FirstSeenCall=%ld FiniteFloat4Rows=%d",
                static_cast<long>(logIndex),
                static_cast<unsigned long long>(retOffset),
                srcOwnerOffset >= 0 ? "+" : "-",
                static_cast<unsigned long long>(srcOwnerOffset >= 0 ? srcOwnerOffset : -srcOwnerOffset),
                static_cast<unsigned long long>(size),
                submitKind,
                flagWordOffset,
                flagBit,
                submitApi,
                static_cast<long>(callIndex),
                finiteRows);
            return;
        }

        KAI_Log("[PACKED-BRANCH-MAP] #%ld ReturnOffset=0x%llX OwnerOffsetHex=%s0x%04llX Size=0x%llX SubmitKind=%d FlagBit=UNKNOWN FirstSeenCall=%ld FiniteFloat4Rows=%d",
            static_cast<long>(logIndex),
            static_cast<unsigned long long>(retOffset),
            srcOwnerOffset >= 0 ? "+" : "-",
            static_cast<unsigned long long>(srcOwnerOffset >= 0 ? srcOwnerOffset : -srcOwnerOffset),
            static_cast<unsigned long long>(size),
            submitKind,
            static_cast<long>(callIndex),
            finiteRows);
    }

    void LogCpuD0OwnerRows(const char* label, const uint8_t* bytes, size_t byteCount)
    {
        if (!bytes || byteCount < 0x10)
            return;

        const size_t logLimit = std::min(byteCount, kCpuD0OwnerVerboseFloatLimit);
        for (size_t offset = 0; offset + 0x10 <= logLimit; offset += 0x10)
        {
            float v[4]{};
            if (!ReadFloat4FromBlock(bytes, byteCount, offset, v))
                continue;

            float maxAbs = 0.0f;
            for (float lane : v)
                maxAbs = std::max(maxAbs, fabsf(lane));

            if (maxAbs < 0.00001f)
                continue;

            const long long relativeToD0 = static_cast<long long>(offset) -
                static_cast<long long>(kCpuD0SourceOwnerBackOffset);
            KAI_Log("[%s] ownerOffset=0x%04llX d0Relative=%+lld (%.6f %.6f %.6f %.6f)",
                label,
                static_cast<unsigned long long>(offset),
                relativeToD0,
                v[0], v[1], v[2], v[3]);
        }
    }

    void LogCpuD0OwnerPointerLikeValues(const char* label, const uint8_t* bytes, size_t byteCount)
    {
        if (!bytes || byteCount < sizeof(uint64_t))
            return;

        HMODULE exe = GetModuleHandleW(nullptr);
        const uintptr_t exeBase = reinterpret_cast<uintptr_t>(exe);
        const uintptr_t exeSize = ModuleImageSize(exe);
        int logged = 0;

        for (size_t offset = 0; offset + sizeof(uint64_t) <= byteCount; offset += sizeof(uint64_t))
        {
            uint64_t value = 0;
            memcpy(&value, bytes + offset, sizeof(value));
            if (value < 0x10000ULL)
                continue;

            const uintptr_t ptr = static_cast<uintptr_t>(value);
            MEMORY_BASIC_INFORMATION mbi{};
            const bool inMappedMemory =
                VirtualQuery(reinterpret_cast<const void*>(ptr), &mbi, sizeof(mbi)) == sizeof(mbi) &&
                mbi.State == MEM_COMMIT;
            const bool inExe =
                exeBase && exeSize &&
                ptr >= exeBase &&
                ptr < exeBase + exeSize;

            if (!inMappedMemory && !inExe)
                continue;

            const long long relativeToD0 = static_cast<long long>(offset) -
                static_cast<long long>(kCpuD0SourceOwnerBackOffset);
            KAI_Log("[%s] qwordOffset=0x%04llX d0Relative=%+lld Value=%p RegionBase=%p Protect=0x%lX InExe=%s",
                label,
                static_cast<unsigned long long>(offset),
                relativeToD0,
                reinterpret_cast<void*>(ptr),
                inMappedMemory ? mbi.BaseAddress : nullptr,
                inMappedMemory ? mbi.Protect : 0,
                inExe ? "YES" : "NO");

            ++logged;
            if (logged >= kMaxCpuD0OwnerPointerLogs)
                break;
        }

        if (logged == 0)
            KAI_Log("[%s] no pointer-like qwords in captured owner window", label);
    }

    bool ReadProducerMatrixRows(const void* address, float rows[4][4])
    {
        return LooksLikeReadableMatrix4x4(reinterpret_cast<uintptr_t>(address), rows);
    }

    void StoreCpuCameraReturnSample(
        LONG sampleIndex,
        uintptr_t src,
        uintptr_t dst,
        uintptr_t r8,
        uintptr_t r10,
        bool srcLooks,
        bool dstLooks,
        const float srcRows[4][4],
        const float dstRows[4][4])
    {
        const LONG writeIndex = InterlockedIncrement(&gCpuCameraReturnSampleWrite) - 1;
        CpuCameraReturnSample& sample = gCpuCameraReturnSamples[writeIndex % kMaxCpuCameraReturnSamples];

        sample.sampleIndex = sampleIndex;
        sample.threadId = GetCurrentThreadId();
        sample.tick = GetTickCount();
        sample.src = src;
        sample.dst = dst;
        sample.r8 = r8;
        sample.r10 = r10;
        sample.srcLooks = srcLooks;
        sample.dstLooks = dstLooks;
        if (srcRows)
            memcpy(sample.srcRows, srcRows, sizeof(sample.srcRows));
        if (dstRows)
            memcpy(sample.dstRows, dstRows, sizeof(sample.dstRows));

        LONG count = InterlockedCompareExchange(&gCpuCameraReturnSampleCount, 0, 0);
        while (count < kMaxCpuCameraReturnSamples)
        {
            const LONG observed = InterlockedCompareExchange(&gCpuCameraReturnSampleCount, count + 1, count);
            if (observed == count)
                break;
            count = observed;
        }
    }

    bool ReadMatrixRowsFromCapture(const Capture& capture, UINT offset, float rows[4][4])
    {
        if (!rows || offset + sizeof(float) * 16 > kCameraUploadSize)
            return false;

        for (int row = 0; row < 4; ++row)
        {
            if (!ReadFloat4(capture, offset + static_cast<UINT>(row * 0x10), rows[row]))
                return false;
        }

        return true;
    }

    bool ScoreMatrixRowsAgainstCpuSample(
        const float uploadRows[4][4],
        const float cpuRows[4][4],
        float& outBasisError,
        float& outTranslationError,
        float& outScore)
    {
        outBasisError = 0.0f;
        outTranslationError = 0.0f;
        outScore = 0.0f;

        for (int row = 0; row < 4; ++row)
        {
            for (int col = 0; col < 4; ++col)
            {
                if (!IsFiniteFloat(uploadRows[row][col]) || !IsFiniteFloat(cpuRows[row][col]))
                    return false;
            }
        }

        for (int row = 0; row < 3; ++row)
        {
            for (int col = 0; col < 3; ++col)
                outBasisError += fabsf(uploadRows[row][col] - cpuRows[row][col]);
        }

        const float dx = uploadRows[0][3] - cpuRows[0][3];
        const float dy = uploadRows[1][3] - cpuRows[1][3];
        const float dz = uploadRows[2][3] - cpuRows[2][3];
        outTranslationError = sqrtf(dx * dx + dy * dy + dz * dz);
        outScore = outBasisError + outTranslationError * 0.001f;
        return IsFiniteFloat(outScore);
    }

    void LogCpuCameraUploadCorrelationForCapture(const Capture& capture, const char* label)
    {
        CpuCameraReturnSample samples[kMaxCpuCameraReturnSamples]{};
        const LONG count = std::min<LONG>(
            InterlockedCompareExchange(&gCpuCameraReturnSampleCount, 0, 0),
            kMaxCpuCameraReturnSamples);
        if (count <= 0)
        {
            KAI_Log("[CPU-UPLOAD-CORRELATION] %s skipped Reason=NoCpuReturnSamples", label);
            return;
        }

        memcpy(samples, gCpuCameraReturnSamples, sizeof(samples));

        struct Match
        {
            UINT offset = 0;
            LONG sampleIndex = 0;
            uintptr_t src = 0;
            uintptr_t dst = 0;
            float score = 1000000000.0f;
            float basisError = 0.0f;
            float translationError = 0.0f;
        };

        Match best[kTopCpuCameraUploadMatches]{};
        int bestCount = 0;

        for (LONG i = 0; i < count; ++i)
        {
            const CpuCameraReturnSample& sample = samples[i];
            if (!sample.dstLooks)
                continue;

            for (UINT offset = 0; offset + 64 <= kCameraUploadSize; offset += 0x10)
            {
                float uploadRows[4][4]{};
                if (!ReadMatrixRowsFromCapture(capture, offset, uploadRows))
                    continue;

                float basisError = 0.0f;
                float translationError = 0.0f;
                float score = 0.0f;
                if (!ScoreMatrixRowsAgainstCpuSample(uploadRows, sample.dstRows, basisError, translationError, score))
                    continue;

                Match item{};
                item.offset = offset;
                item.sampleIndex = sample.sampleIndex;
                item.src = sample.src;
                item.dst = sample.dst;
                item.score = score;
                item.basisError = basisError;
                item.translationError = translationError;

                int insertAt = bestCount;
                for (int j = 0; j < bestCount; ++j)
                {
                    if (item.score < best[j].score)
                    {
                        insertAt = j;
                        break;
                    }
                }

                if (insertAt >= kTopCpuCameraUploadMatches)
                    continue;

                if (bestCount < kTopCpuCameraUploadMatches)
                    ++bestCount;

                for (int j = bestCount - 1; j > insertAt; --j)
                    best[j] = best[j - 1];

                best[insertAt] = item;
            }
        }

        KAI_Log("[CPU-UPLOAD-CORRELATION] %s CpuSamples=%ld TopUploadMatches=%d", label, static_cast<long>(count), bestCount);
        for (int i = 0; i < bestCount; ++i)
        {
            float first[4]{};
            ReadFloat4(capture, best[i].offset, first);
            KAI_Log("[CPU-UPLOAD-CORRELATION] rank=%02d UploadOffset=0x%04X CpuSample=%ld Score=%.6f BasisErr=%.6f TranslationErr=%.3f Src=%p Dst=%p First=(%.6f %.6f %.6f %.6f)",
                i + 1,
                best[i].offset,
                static_cast<long>(best[i].sampleIndex),
                best[i].score,
                best[i].basisError,
                best[i].translationError,
                reinterpret_cast<void*>(best[i].src),
                reinterpret_cast<void*>(best[i].dst),
                first[0],
                first[1],
                first[2],
                first[3]);
        }

        if (bestCount > 0 && best[0].score <= 0.05f)
        {
            KAI_Log("[CPU-UPLOAD-CORRELATION] StrongResult=YES UploadOffset=0x%04X matches CPU after-call destination nearly verbatim.",
                best[0].offset);
        }
        else
        {
            KAI_Log("[CPU-UPLOAD-CORRELATION] StrongResult=NO. CPU after-call destination did not appear verbatim in this upload; trace likely needs the later frustum pack path.");
        }
    }

    const char* PackedSimYawPhaseName(LONG phase)
    {
        switch (phase)
        {
        case 0:
            return "WARMUP_BASELINE";
        case 1:
            return "VISIBLE_KIND2_ONLY_A";
        case 2:
            return "VISIBLE_KIND2_ONLY_B";
        case 3:
            return "VISIBLE_KIND2_ONLY_C";
        case 4:
            return "VISIBLE_KIND2_ONLY_D";
        default:
            return "UNKNOWN";
        }
    }

    struct PackedSimYawTiming
    {
        LONG phase = 0;
        DWORD elapsedMs = 0;
        DWORD activeMs = 0;
        DWORD phaseMs = 0;
        float yawRadians = 0.0f;
        float yawDegrees = 0.0f;
    };

    PackedSimYawTiming GetPackedSimYawTiming()
    {
        if (!gPackedSimYawProbeStartMs)
            gPackedSimYawProbeStartMs = GetTickCount64();

        const ULONGLONG now = GetTickCount64();
        const ULONGLONG elapsed64 = now >= gPackedSimYawProbeStartMs ? now - gPackedSimYawProbeStartMs : 0;
        const DWORD elapsed = elapsed64 > 0xFFFFFFFFULL ? 0xFFFFFFFFUL : static_cast<DWORD>(elapsed64);

        PackedSimYawTiming timing{};
        timing.elapsedMs = elapsed;

        if (elapsed < kPackedSimYawWarmupMs)
        {
            timing.phase = 0;
            return timing;
        }

        const DWORD active = elapsed - kPackedSimYawWarmupMs;
        timing.activeMs = active;
        timing.phase = static_cast<LONG>((active / kPackedSimYawPhaseMs) % 4) + 1;
        timing.phaseMs = active % kPackedSimYawPhaseMs;

        constexpr float kPi = 3.14159265358979323846f;
        const DWORD sweepMs = kPackedSimYawSweepMs ? kPackedSimYawSweepMs : 1;
        float t = static_cast<float>(std::min(timing.phaseMs, sweepMs)) / static_cast<float>(sweepMs);
        t = t * t * (3.0f - 2.0f * t);
        const float targetRadians = kPackedSimYawTargetDegrees * (kPi / 180.0f);
        timing.yawRadians = t * targetRadians;
        timing.yawDegrees = timing.yawRadians * (180.0f / kPi);
        return timing;
    }

    void ArmPostCensusSplitProbeTiming()
    {
        if (InterlockedCompareExchange(&gPackedPivotSourcePostCensusTimingArmed, 1, 0) != 0)
            return;

        const ULONGLONG now = GetTickCount64();
        gPackedSimYawProbeStartMs = now > kPackedSimYawWarmupMs
            ? now - kPackedSimYawWarmupMs
            : now;
        InterlockedExchange(&gPackedSimYawProbeLastPhase, -1);
        InterlockedExchange(&gPackedPivotSourceProbeWrites, 0);
        InterlockedExchange(&gPackedPivotSourceProbeSkips, 0);

        KAI_Log("[PACKED-PIVOT-SOURCE-PROBE-TIMING] Post-census timing armed. Candidate projection mutation is disabled; all phases now keep visible kind2 yaw only. ProbeStartMs=%llu WarmupMs=%lu",
            static_cast<unsigned long long>(gPackedSimYawProbeStartMs),
            static_cast<unsigned long>(kPackedSimYawWarmupMs));
    }

    bool ReadPackedKind2Pivot(const uint8_t* bytes, size_t size, float pivot[3])
    {
        if (!bytes || !pivot || kPackedKind2PivotRowOffset + sizeof(float) * 4 > size)
            return false;

        float row[4]{};
        memcpy(row, bytes + kPackedKind2PivotRowOffset, sizeof(row));
        if (!IsFiniteFloat(row[0]) || !IsFiniteFloat(row[1]) ||
            !IsFiniteFloat(row[2]) || !IsFiniteFloat(row[3]))
        {
            return false;
        }

        pivot[0] = row[0];
        pivot[1] = row[1];
        pivot[2] = row[2];
        return true;
    }

    void StorePackedSimYawPivot(const float pivot[3])
    {
        if (!pivot)
            return;

        gPackedSimYawPivot[0] = pivot[0];
        gPackedSimYawPivot[1] = pivot[1];
        gPackedSimYawPivot[2] = pivot[2];
        InterlockedExchange(&gPackedSimYawPivotValid, 1);
    }

    bool LoadPackedSimYawPivot(float pivot[3])
    {
        if (!pivot || InterlockedCompareExchange(&gPackedSimYawPivotValid, 1, 1) != 1)
            return false;

        pivot[0] = gPackedSimYawPivot[0];
        pivot[1] = gPackedSimYawPivot[1];
        pivot[2] = gPackedSimYawPivot[2];
        return IsFiniteFloat(pivot[0]) && IsFiniteFloat(pivot[1]) && IsFiniteFloat(pivot[2]);
    }

    bool RotatePackedFloat4YawInPlace(
        uint8_t* bytes,
        size_t size,
        UINT offset,
        float yawRadians,
        const float pivot[3],
        float before[4],
        float after[4])
    {
        if (!bytes || !pivot || offset + sizeof(float) * 4 > size)
            return false;

        float row[4]{};
        memcpy(row, bytes + offset, sizeof(row));
        if (!IsFiniteFloat(row[0]) || !IsFiniteFloat(row[1]) ||
            !IsFiniteFloat(row[2]) || !IsFiniteFloat(row[3]))
        {
            return false;
        }

        memcpy(before, row, sizeof(row));

        const float c = cosf(yawRadians);
        const float s = sinf(yawRadians);
        const float x = row[0];
        const float z = row[2];
        const float signedOffsetAtPivot =
            row[0] * pivot[0] +
            row[1] * pivot[1] +
            row[2] * pivot[2] +
            row[3];

        row[0] = c * x + s * z;
        row[2] = -s * x + c * z;
        row[3] = signedOffsetAtPivot -
            (row[0] * pivot[0] + row[1] * pivot[1] + row[2] * pivot[2]);

        memcpy(after, row, sizeof(row));
        memcpy(bytes + offset, row, sizeof(row));
        return true;
    }

    bool RotatePackedFloat4YawDirectionInPlace(
        uint8_t* bytes,
        size_t size,
        UINT offset,
        float yawRadians,
        float before[4],
        float after[4])
    {
        if (!bytes || offset + sizeof(float) * 4 > size)
            return false;

        float row[4]{};
        memcpy(row, bytes + offset, sizeof(row));
        if (!IsFiniteFloat(row[0]) || !IsFiniteFloat(row[1]) ||
            !IsFiniteFloat(row[2]) || !IsFiniteFloat(row[3]))
        {
            return false;
        }

        memcpy(before, row, sizeof(row));

        const float c = cosf(yawRadians);
        const float s = sinf(yawRadians);
        const float x = row[0];
        const float z = row[2];
        row[0] = c * x + s * z;
        row[2] = -s * x + c * z;

        memcpy(after, row, sizeof(row));
        memcpy(bytes + offset, row, sizeof(row));
        return true;
    }

    bool ReadFloat4At(uintptr_t address, float out[4])
    {
        if (!address || !out)
            return false;

        __try
        {
            memcpy(out, reinterpret_cast<const void*>(address), sizeof(float) * 4);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }

        return IsFiniteFloat(out[0]) && IsFiniteFloat(out[1]) &&
            IsFiniteFloat(out[2]) && IsFiniteFloat(out[3]);
    }

    bool WriteFloat4At(uintptr_t address, const float in[4])
    {
        if (!address || !in)
            return false;

        __try
        {
            memcpy(reinterpret_cast<void*>(address), in, sizeof(float) * 4);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }

        return true;
    }

    bool IsNearZero(float value, float tolerance = 0.01f)
    {
        return IsFiniteFloat(value) && fabsf(value) <= tolerance;
    }

    bool IsPivotRow(const float row[4], const float pivot[3])
    {
        if (!row || !pivot)
            return false;

        return IsFiniteFloat(row[0]) && IsFiniteFloat(row[1]) &&
            IsFiniteFloat(row[2]) && IsFiniteFloat(row[3]) &&
            fabsf(row[0] - pivot[0]) <= 1.0f &&
            fabsf(row[1] - pivot[1]) <= 1.0f &&
            fabsf(row[2] - pivot[2]) <= 1.0f &&
            row[3] >= 0.0f && row[3] <= 1.1f;
    }

    bool LooksLikeProjectionPivotPacket(uintptr_t base, const float pivot[3])
    {
        if (!base || !pivot || base < 0x10000)
            return false;

        float pos0[4]{};
        float projX[4]{};
        float projY[4]{};
        float projZ[4]{};
        float projW[4]{};
        float pos1[4]{};
        float range[4]{};

        if (!ReadFloat4At(base + 0x00, pos0) ||
            !ReadFloat4At(base + 0x10, projX) ||
            !ReadFloat4At(base + 0x20, projY) ||
            !ReadFloat4At(base + 0x30, projZ) ||
            !ReadFloat4At(base + 0x40, projW) ||
            !ReadFloat4At(base + 0x50, pos1) ||
            !ReadFloat4At(base + 0x60, range))
        {
            return false;
        }

        const bool firstPosition = IsPivotRow(pos0, pivot) && pos0[3] > 0.5f;
        const bool secondPosition = IsPivotRow(pos1, pivot) && pos1[3] > 0.5f;
        const bool projectionX =
            projX[0] > 0.25f && projX[0] < 8.0f &&
            IsNearZero(projX[1], 0.05f) &&
            IsNearZero(projX[2], 0.05f) &&
            IsNearZero(projX[3], 0.05f);
        const bool projectionY =
            projY[1] > 0.25f && projY[1] < 8.0f &&
            IsNearZero(projY[0], 0.05f) &&
            IsNearZero(projY[2], 0.05f) &&
            IsNearZero(projY[3], 0.05f);
        const bool projectionZ =
            IsNearZero(projZ[0], 0.05f) &&
            IsNearZero(projZ[1], 0.05f) &&
            projZ[2] < -0.25f && projZ[2] > -8.0f &&
            projZ[3] < -0.25f && projZ[3] > -8.0f;
        const bool projectionW =
            IsNearZero(projW[0], 0.05f) &&
            IsNearZero(projW[1], 0.05f) &&
            projW[2] < -0.1f &&
            IsNearZero(projW[3], 0.05f);
        const bool rangeLike =
            range[0] > 0.0f &&
            range[1] > range[0] &&
            IsNearZero(range[2], 0.05f) &&
            IsNearZero(range[3], 0.05f);

        return firstPosition && secondPosition &&
            projectionX && projectionY && projectionZ && projectionW && rangeLike;
    }

    void ResetPackedPivotSourceProjectionCandidatesLocked()
    {
        for (int i = 0; i < kMaxPackedPivotSourceProjectionProbeCandidates; ++i)
            gPackedPivotSourceProjectionCandidates[i] = PackedPivotSourceProjectionCandidate{};
        InterlockedExchange(&gPackedPivotSourceProjectionCandidateCount, 0);
    }

    bool RememberPackedPivotSourceProjectionCandidateLocked(
        int censusRank,
        uintptr_t base,
        uintptr_t regionBase,
        size_t regionSize,
        float error)
    {
        if (!base)
            return false;

        LONG count = InterlockedCompareExchange(&gPackedPivotSourceProjectionCandidateCount, 0, 0);
        for (LONG i = 0; i < count && i < kMaxPackedPivotSourceProjectionProbeCandidates; ++i)
        {
            if (gPackedPivotSourceProjectionCandidates[i].valid &&
                gPackedPivotSourceProjectionCandidates[i].base == base)
            {
                return false;
            }
        }

        if (count >= kMaxPackedPivotSourceProjectionProbeCandidates)
            return false;

        PackedPivotSourceProjectionCandidate& candidate = gPackedPivotSourceProjectionCandidates[count];
        candidate.base = base;
        candidate.regionBase = regionBase;
        candidate.regionSize = regionSize;
        candidate.error = error;
        candidate.censusRank = censusRank;
        candidate.valid = true;
        InterlockedExchange(&gPackedPivotSourceProjectionCandidateCount, count + 1);

        KAI_Log("[PACKED-PIVOT-SOURCE-PROBE-CANDIDATE] Stored Index=%ld CensusRank=%d Base=%p Region=%p Size=0x%llX Error=%.6f Layout=projection-pivot-packet MutationProbe=DISABLED",
            static_cast<long>(count + 1),
            censusRank,
            reinterpret_cast<void*>(base),
            reinterpret_cast<void*>(regionBase),
            static_cast<unsigned long long>(regionSize),
            error);
        return true;
    }

    bool Float4NearlyEqual(const float a[4], const float b[4])
    {
        if (!a || !b)
            return false;

        for (int i = 0; i < 4; ++i)
        {
            if (!IsFiniteFloat(a[i]) || !IsFiniteFloat(b[i]))
                return false;

            const float tolerance = 0.001f + 0.0001f * std::max(fabsf(a[i]), fabsf(b[i]));
            if (fabsf(a[i] - b[i]) > tolerance)
                return false;
        }

        return true;
    }

    int RestorePackedSimYawOwnerRowsLocked(LONG callIndex)
    {
        int restored = 0;
        int skipped = 0;

        for (int i = 0; i < kMaxPackedSimYawOwnerMutations; ++i)
        {
            PackedSimYawOwnerMutation& mutation = gPackedSimYawOwnerMutations[i];
            if (!mutation.valid)
                continue;

            float current[4]{};
            if (ReadFloat4At(mutation.address, current) &&
                Float4NearlyEqual(current, mutation.after) &&
                WriteFloat4At(mutation.address, mutation.before))
            {
                ++restored;
            }
            else
            {
                ++skipped;
            }

            mutation = PackedSimYawOwnerMutation{};
        }

        if (restored > 0 || skipped > 0)
        {
            const LONG restoreIndex = InterlockedIncrement(&gPackedSimYawOwnerSourceRestores);
            if (restoreIndex <= 48 || (restoreIndex % 240) == 1)
            {
                KAI_Log("[PACKED-SIM-YAW-OWNER-RESTORE] #%ld Call=%ld RestoredRows=%d SkippedRows=%d Reason=before-reapply-if-still-probe-written",
                    static_cast<long>(restoreIndex),
                    static_cast<long>(callIndex),
                    restored,
                    skipped);
            }
        }

        return restored;
    }

    void RememberPackedSimYawOwnerMutationLocked(uintptr_t address, const float before[4], const float after[4])
    {
        if (!address || !before || !after)
            return;

        for (int i = 0; i < kMaxPackedSimYawOwnerMutations; ++i)
        {
            PackedSimYawOwnerMutation& mutation = gPackedSimYawOwnerMutations[i];
            if (mutation.valid)
                continue;

            mutation.address = address;
            memcpy(mutation.before, before, sizeof(mutation.before));
            memcpy(mutation.after, after, sizeof(mutation.after));
            mutation.valid = true;
            return;
        }
    }

    int ApplyPackedSimYawOwnerBlockLocked(
        uintptr_t ownerBase,
        UINT ownerOffset,
        size_t blockSize,
        const UINT* rows,
        int rowCount,
        const PackedSimYawTiming& timing,
        const float pivot[3],
        const char* blockName,
        LONG callIndex)
    {
        if (!ownerBase || !rows || rowCount <= 0 || !pivot || !blockName)
            return 0;

        int modifiedRows = 0;
        UINT firstRel = 0;
        float firstBefore[4]{};
        float firstAfter[4]{};

        for (int i = 0; i < rowCount; ++i)
        {
            const UINT rel = rows[i];
            if (rel + sizeof(float) * 4 > blockSize)
                continue;

            const uintptr_t address = ownerBase + ownerOffset + rel;
            float before[4]{};
            if (!ReadFloat4At(address, before))
                continue;

            float local[4]{};
            memcpy(local, before, sizeof(local));
            float rotatedBefore[4]{};
            float after[4]{};
            if (!RotatePackedFloat4YawInPlace(reinterpret_cast<uint8_t*>(local), sizeof(local), 0, timing.yawRadians, pivot, rotatedBefore, after))
                continue;

            if (!WriteFloat4At(address, after))
                continue;

            RememberPackedSimYawOwnerMutationLocked(address, before, after);

            if (modifiedRows == 0)
            {
                firstRel = rel;
                memcpy(firstBefore, before, sizeof(firstBefore));
                memcpy(firstAfter, after, sizeof(firstAfter));
            }
            ++modifiedRows;
        }

        if (modifiedRows > 0)
        {
            const LONG writeIndex = InterlockedIncrement(&gPackedSimYawOwnerSourceWrites);
            if (writeIndex <= 96 || (writeIndex % 240) == 1)
            {
                KAI_Log("[PACKED-SIM-YAW-OWNER-WRITE] #%ld Phase=%s Block=%s Call=%ld OwnerBase=%p OwnerOffset=0x%04X Size=0x%llX YawDeg=%.3f Pivot=(%.3f %.3f %.3f) RowsRequested=%d RowsModified=%d FirstRel=0x%03X FirstBefore=(%.5f %.5f %.5f %.5f) FirstAfter=(%.5f %.5f %.5f %.5f)",
                    static_cast<long>(writeIndex),
                    PackedSimYawPhaseName(timing.phase),
                    blockName,
                    static_cast<long>(callIndex),
                    reinterpret_cast<void*>(ownerBase),
                    ownerOffset,
                    static_cast<unsigned long long>(blockSize),
                    timing.yawDegrees,
                    pivot[0], pivot[1], pivot[2],
                    rowCount,
                    modifiedRows,
                    firstRel,
                    firstBefore[0], firstBefore[1], firstBefore[2], firstBefore[3],
                    firstAfter[0], firstAfter[1], firstAfter[2], firstAfter[3]);
            }
        }

        return modifiedRows;
    }

    int ApplyPackedPivotSourceProjectionProbeLocked(
        const PackedSimYawTiming& timing,
        const float pivot[3],
        LONG callIndex)
    {
        if (!kEnablePackedPivotSourceProjectionWriteProbe || !pivot)
            return 0;
        if (InterlockedCompareExchange(&gPackedPivotSourcePostCensusTimingArmed, 0, 0) != 1)
            return 0;

        const bool writeBothBasisPlusVp = timing.phase == 2;
        const bool writeBothVpOnly = timing.phase == 4;
        if (!writeBothBasisPlusVp && !writeBothVpOnly)
            return 0;

        const char* modeName = writeBothBasisPlusVp ? "both-candidates-basis-plus-vp" : "both-candidates-vp-rows";
        const LONG count = InterlockedCompareExchange(&gPackedPivotSourceProjectionCandidateCount, 0, 0);
        if (count <= 0)
        {
            const LONG skipIndex = InterlockedIncrement(&gPackedPivotSourceProbeSkips);
            if (skipIndex <= 8 || (skipIndex % 240) == 1)
            {
                KAI_Log("[PACKED-PIVOT-SOURCE-PROBE-SKIP] #%ld Phase=%s Call=%ld CandidateScope=all Candidates=%ld Mode=%s Reason=NoProjectionPivotCandidateYet WaitForCensus=YES",
                    static_cast<long>(skipIndex),
                    PackedSimYawPhaseName(timing.phase),
                    static_cast<long>(callIndex),
                    static_cast<long>(count),
                    modeName);
            }
            return 0;
        }

        static constexpr int kProjectionPacketBasisRows[] = {
            -0x030, -0x020, -0x010,
        };
        static constexpr int kProjectionPacketVpRows[] = {
            0x070, 0x080, 0x090, 0x0A0,
        };

        int totalModifiedRows = 0;
        uintptr_t firstBase = 0;
        int firstRel = 0;
        float firstBefore[4]{};
        float firstAfter[4]{};

        const LONG candidateLimit = std::min<LONG>(count, kMaxPackedPivotSourceProjectionProbeCandidates);
        for (LONG candidateIndex = 0; candidateIndex < candidateLimit; ++candidateIndex)
        {
            const PackedPivotSourceProjectionCandidate& candidate =
                gPackedPivotSourceProjectionCandidates[candidateIndex];
            if (candidate.valid && candidate.base && LooksLikeProjectionPivotPacket(candidate.base, pivot))
            {
                if (writeBothBasisPlusVp)
                {
                    for (int rel : kProjectionPacketBasisRows)
                    {
                        const uintptr_t address = candidate.base - static_cast<uintptr_t>(-rel);
                        float before[4]{};
                        if (!ReadFloat4At(address, before))
                            continue;

                        float local[4]{};
                        memcpy(local, before, sizeof(local));
                        float rotatedBefore[4]{};
                        float after[4]{};
                        if (!RotatePackedFloat4YawDirectionInPlace(reinterpret_cast<uint8_t*>(local), sizeof(local), 0, timing.yawRadians, rotatedBefore, after))
                            continue;

                        if (!WriteFloat4At(address, after))
                            continue;

                        RememberPackedSimYawOwnerMutationLocked(address, before, after);

                        if (totalModifiedRows == 0)
                        {
                            firstBase = candidate.base;
                            firstRel = rel;
                            memcpy(firstBefore, before, sizeof(firstBefore));
                            memcpy(firstAfter, after, sizeof(firstAfter));
                        }
                        ++totalModifiedRows;
                    }
                }

                for (int rel : kProjectionPacketVpRows)
                {
                    const uintptr_t address = candidate.base + static_cast<uintptr_t>(rel);
                    float before[4]{};
                    if (!ReadFloat4At(address, before))
                        continue;

                    float local[4]{};
                    memcpy(local, before, sizeof(local));
                    float rotatedBefore[4]{};
                    float after[4]{};
                    if (!RotatePackedFloat4YawInPlace(reinterpret_cast<uint8_t*>(local), sizeof(local), 0, timing.yawRadians, pivot, rotatedBefore, after))
                        continue;

                    if (!WriteFloat4At(address, after))
                        continue;

                    RememberPackedSimYawOwnerMutationLocked(address, before, after);

                    if (totalModifiedRows == 0)
                    {
                        firstBase = candidate.base;
                        firstRel = rel;
                        memcpy(firstBefore, before, sizeof(firstBefore));
                        memcpy(firstAfter, after, sizeof(firstAfter));
                    }
                    ++totalModifiedRows;
                }
            }
        }

        if (totalModifiedRows > 0)
        {
            const LONG writeIndex = InterlockedIncrement(&gPackedPivotSourceProbeWrites);
            if (writeIndex <= 96 || (writeIndex % 240) == 1)
            {
                KAI_Log("[PACKED-PIVOT-SOURCE-PROBE-WRITE] #%ld Phase=%s Call=%ld CandidateScope=all Candidates=%ld Mode=%s RowsModified=%d YawDeg=%.3f Pivot=(%.3f %.3f %.3f) FirstBase=%p FirstRel=%+d FirstBefore=(%.5f %.5f %.5f %.5f) FirstAfter=(%.5f %.5f %.5f %.5f)",
                    static_cast<long>(writeIndex),
                    PackedSimYawPhaseName(timing.phase),
                    static_cast<long>(callIndex),
                    static_cast<long>(count),
                    modeName,
                    totalModifiedRows,
                    timing.yawDegrees,
                    pivot[0], pivot[1], pivot[2],
                    reinterpret_cast<void*>(firstBase),
                    firstRel,
                    firstBefore[0], firstBefore[1], firstBefore[2], firstBefore[3],
                    firstAfter[0], firstAfter[1], firstAfter[2], firstAfter[3]);
            }
        }

        return totalModifiedRows;
    }

    bool ForcePackedDirtyFlag(
        uintptr_t ownerBase,
        LONG callIndex,
        const PackedSimYawTiming& timing,
        uint32_t dirtyBit,
        const char* blockName,
        uintptr_t expectedReturnOffset)
    {
        if (!ownerBase || timing.phase != 2)
            return false;

        const uintptr_t flagAddress = ownerBase + kPackedOwnerFlagWordOffset;
        uint32_t before = 0;
        uint32_t after = 0;
        bool ok = false;

        __try
        {
            auto* flagWord = reinterpret_cast<volatile uint32_t*>(flagAddress);
            before = *flagWord;
            after = before | dirtyBit;
            *flagWord = after;
            ok = true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            ok = false;
        }

        const LONG forceIndex = InterlockedIncrement(&gPackedSimYawDirtyForces);
        if (!ok || forceIndex <= 64 || (forceIndex % 240) == 1)
        {
            KAI_Log("[PACKED-SIM-YAW-FORCE-FLAG] #%ld Result=%s Phase=%s Block=%s Call=%ld OwnerBase=%p FlagAddress=%p FlagOffset=0x%03llX DirtyBit=0x%X Before=0x%08X After=0x%08X ExpectReturnOffset=0x%llX",
                static_cast<long>(forceIndex),
                ok ? "OK" : "FAILED",
                PackedSimYawPhaseName(timing.phase),
                blockName ? blockName : "unknown",
                static_cast<long>(callIndex),
                reinterpret_cast<void*>(ownerBase),
                reinterpret_cast<void*>(flagAddress),
                static_cast<unsigned long long>(kPackedOwnerFlagWordOffset),
                dirtyBit,
                before,
                after,
                static_cast<unsigned long long>(expectedReturnOffset));
        }

        return ok;
    }

    bool ApplyPackedSimYawOwnerSourceWriteProbe(
        size_t size,
        uintptr_t retOffset,
        long long srcOwnerOffset,
        uintptr_t inferredOwnerBase,
        LONG callIndex)
    {
        if (!kEnablePackedSimulatedYawOwnerSourceWriteProbe || !inferredOwnerBase)
            return false;

        static constexpr UINT kKind2YawRows[] = {
            0x000, 0x010, 0x020, 0x030,
            0x040, 0x050, 0x060,
            0x090, 0x0A0, 0x0B0, 0x0C0,
        };
        const bool isKind2Copy =
            retOffset == kPackedKind2ReturnOffset &&
            size == kPackedKind2Size &&
            srcOwnerOffset == kPackedKind2OwnerOffset;

        if (!isKind2Copy)
            return false;

        const PackedSimYawTiming timing = GetPackedSimYawTiming();
        if (timing.phase == 0)
            return false;

        const uintptr_t kind2Base = inferredOwnerBase + static_cast<uintptr_t>(kPackedKind2OwnerOffset);
        float pivot[3]{};
        const bool pivotValid = ReadPackedKind2Pivot(reinterpret_cast<const uint8_t*>(kind2Base), kPackedKind2Size, pivot);
        if (!pivotValid)
            return false;

        StorePackedSimYawPivot(pivot);

        EnterCriticalSection(&gCpuD0Lock);

        RestorePackedSimYawOwnerRowsLocked(callIndex);

        int modifiedRows = 0;
        modifiedRows += ApplyPackedSimYawOwnerBlockLocked(
            inferredOwnerBase,
            static_cast<UINT>(kPackedKind2OwnerOffset),
            kPackedKind2Size,
            kKind2YawRows,
            static_cast<int>(sizeof(kKind2YawRows) / sizeof(kKind2YawRows[0])),
            timing,
            pivot,
            "kind2_owner_exact_upload_visible",
            callIndex);

        modifiedRows += ApplyPackedPivotSourceProjectionProbeLocked(
            timing,
            pivot,
            callIndex);

        LeaveCriticalSection(&gCpuD0Lock);
        return modifiedRows > 0;
    }

    bool ApplyPackedSimYawWriteProbe(
        void* dst,
        size_t size,
        uintptr_t retOffset,
        long long srcOwnerOffset,
        uintptr_t inferredOwnerBase,
        LONG callIndex)
    {
        if (!kEnablePackedSimulatedYawWriteProbe || !dst || !inferredOwnerBase)
            return false;

        const PackedSimYawTiming timing = GetPackedSimYawTiming();
        const LONG previousPhase = InterlockedExchange(&gPackedSimYawProbeLastPhase, timing.phase);
        if (previousPhase != timing.phase)
        {
            KAI_Log("[PACKED-SIM-YAW-PHASE] Phase=%s(%ld) ElapsedMs=%lu ActiveMs=%lu PhaseMs=%lu TargetDeg=%.2f SweepMs=%lu WarmupMs=%lu ComparePhaseMs=%lu Mode=%s",
                PackedSimYawPhaseName(timing.phase),
                static_cast<long>(timing.phase),
                static_cast<unsigned long>(timing.elapsedMs),
                static_cast<unsigned long>(timing.activeMs),
                static_cast<unsigned long>(timing.phaseMs),
                kPackedSimYawTargetDegrees,
                static_cast<unsigned long>(kPackedSimYawSweepMs),
                static_cast<unsigned long>(kPackedSimYawWarmupMs),
                static_cast<unsigned long>(kPackedSimYawPhaseMs),
                (timing.phase >= 1 && timing.phase <= 4) ? "visible-camera-only" : "baseline-no-mutation");
        }

        if (timing.phase == 0)
            return false;

        static constexpr UINT kKind2YawRows[] = {
            0x000, 0x010, 0x020, 0x030,
            0x040, 0x050, 0x060,
            0x090, 0x0A0, 0x0B0, 0x0C0,
        };

        const char* blockName = nullptr;
        const UINT* rows = nullptr;
        int rowCount = 0;
        bool shouldApply = false;

        if (retOffset == kPackedKind2ReturnOffset &&
            size == kPackedKind2Size &&
            srcOwnerOffset == kPackedKind2OwnerOffset)
        {
            blockName = "kind2_exact_upload_visible";
            rows = kKind2YawRows;
            rowCount = static_cast<int>(sizeof(kKind2YawRows) / sizeof(kKind2YawRows[0]));
            shouldApply = true;
        }

        if (!shouldApply)
            return false;

        float pivot[3]{};
        bool pivotValid = false;
        if (retOffset == kPackedKind2ReturnOffset)
        {
            pivotValid = ReadPackedKind2Pivot(reinterpret_cast<const uint8_t*>(dst), size, pivot);
            if (pivotValid)
                StorePackedSimYawPivot(pivot);
        }
        else
        {
            pivotValid = LoadPackedSimYawPivot(pivot);
        }

        if (!pivotValid)
        {
            const LONG writeIndex = InterlockedIncrement(&gPackedSimYawProbeWrites);
            if (writeIndex <= 32 || (writeIndex % 240) == 1)
            {
                KAI_Log("[PACKED-SIM-YAW-SKIP] #%ld Phase=%s Branch=%s ReturnOffset=0x%llX Call=%ld Reason=NoValidPivot Kind2PivotRel=0x%03X",
                    static_cast<long>(writeIndex),
                    PackedSimYawPhaseName(timing.phase),
                    blockName ? blockName : "unknown",
                    static_cast<unsigned long long>(retOffset),
                    static_cast<long>(callIndex),
                    kPackedKind2PivotRowOffset);
            }
            return false;
        }

        int modifiedRows = 0;
        float firstBefore[4]{};
        float firstAfter[4]{};
        UINT firstOffset = 0;
        for (int i = 0; i < rowCount; ++i)
        {
            float before[4]{};
            float after[4]{};
            if (!RotatePackedFloat4YawInPlace(reinterpret_cast<uint8_t*>(dst), size, rows[i], timing.yawRadians, pivot, before, after))
                continue;

            if (modifiedRows == 0)
            {
                firstOffset = rows[i];
                memcpy(firstBefore, before, sizeof(firstBefore));
                memcpy(firstAfter, after, sizeof(firstAfter));
            }
            ++modifiedRows;
        }

        const LONG writeIndex = InterlockedIncrement(&gPackedSimYawProbeWrites);
        if (writeIndex <= 96 || (writeIndex % 240) == 1)
        {
            KAI_Log("[PACKED-SIM-YAW-WRITE] #%ld Phase=%s Branch=%s ReturnOffset=0x%llX Call=%ld OwnerBase=%p SrcOwnerOffset=0x%04llX Dst=%p Size=0x%llX YawDeg=%.3f Pivot=(%.3f %.3f %.3f) RowsRequested=%d RowsModified=%d FirstRel=0x%03X FirstBefore=(%.5f %.5f %.5f %.5f) FirstAfter=(%.5f %.5f %.5f %.5f)",
                static_cast<long>(writeIndex),
                PackedSimYawPhaseName(timing.phase),
                blockName,
                static_cast<unsigned long long>(retOffset),
                static_cast<long>(callIndex),
                reinterpret_cast<void*>(inferredOwnerBase),
                static_cast<unsigned long long>(srcOwnerOffset),
                dst,
                static_cast<unsigned long long>(size),
                timing.yawDegrees,
                pivot[0], pivot[1], pivot[2],
                rowCount,
                modifiedRows,
                firstOffset,
                firstBefore[0], firstBefore[1], firstBefore[2], firstBefore[3],
                firstAfter[0], firstAfter[1], firstAfter[2], firstAfter[3]);
        }

        return modifiedRows > 0;
    }

    void* __fastcall HookCpuD0BlockCopy(void* dst, const void* src, size_t size)
    {
        void* returnAddress = _ReturnAddress();
        const LONG callIndex = InterlockedIncrement(&gCpuD0BlockCopyCalls);

        HMODULE exe = GetModuleHandleW(nullptr);
        const uintptr_t exeBase = reinterpret_cast<uintptr_t>(exe);
        const uintptr_t ret = reinterpret_cast<uintptr_t>(returnAddress);
        const uintptr_t retOffset = exeBase && ret >= exeBase ? ret - exeBase : 0;
        const bool isTargetCaller =
            exeBase != 0 &&
            ret == exeBase + kCpuD0BlockCopyReturnOffset &&
            size == kCpuD0BlockCopySize;
        const bool isPackedCaller =
            exeBase != 0 &&
            ret >= exeBase + kCpuPackedCopyReturnMinOffset &&
            ret <= exeBase + kCpuPackedCopyReturnMaxOffset &&
            size >= 0x10 &&
            size <= kCpuPackedCopyMaxReadSize;

        uint8_t srcBytes[kCpuD0BlockCopySize]{};
        uint8_t dstBytes[kCpuD0BlockCopySize]{};
        uint8_t packedSrcBytes[kCpuPackedCopyMaxReadSize]{};
        uint8_t packedDstBytes[kCpuPackedCopyMaxReadSize]{};
        uint8_t ownerBytes[kCpuD0SourceOwnerReadSize]{};
        const uintptr_t srcAddress = reinterpret_cast<uintptr_t>(src);
        const void* ownerBase = srcAddress >= kCpuD0SourceOwnerBackOffset
            ? reinterpret_cast<const void*>(srcAddress - kCpuD0SourceOwnerBackOffset)
            : nullptr;
        uintptr_t latestOwnerBase = 0;
        EnterCriticalSection(&gCpuD0Lock);
        if (gLatestCpuD0Block.ownerValid)
            latestOwnerBase = reinterpret_cast<uintptr_t>(gLatestCpuD0Block.ownerBase);
        LeaveCriticalSection(&gCpuD0Lock);

        uintptr_t inferredOwnerBase = isTargetCaller ? reinterpret_cast<uintptr_t>(ownerBase) : 0;
        if (!isTargetCaller && latestOwnerBase &&
            srcAddress >= latestOwnerBase &&
            srcAddress < latestOwnerBase + kCpuD0SourceOwnerReadSize)
        {
            inferredOwnerBase = latestOwnerBase;
        }

        const long long srcOwnerOffsetForProbe = inferredOwnerBase && srcAddress >= inferredOwnerBase
            ? static_cast<long long>(srcAddress - inferredOwnerBase)
            : -1;

        const LONG currentLogs = InterlockedCompareExchange(&gCpuD0BlockCopyLogs, 0, 0);
        const bool shouldLog = isTargetCaller && currentLogs < kMaxCpuD0BlockCopyLogs;
        const bool srcRead = shouldLog && SafeReadBytes(src, srcBytes, sizeof(srcBytes));
        const bool ownerRead = isTargetCaller && ownerBase &&
            SafeReadBytes(ownerBase, ownerBytes, sizeof(ownerBytes));
        const LONG currentPackedLogs = InterlockedCompareExchange(&gCpuPackedCopyLogs, 0, 0);
        const bool shouldLogPacked = isPackedCaller && currentPackedLogs < kMaxCpuPackedCopyLogs;
        const size_t packedReadSize = std::min(size, kCpuPackedCopyMaxReadSize);
        const bool packedSrcRead = shouldLogPacked && SafeReadBytes(src, packedSrcBytes, packedReadSize);

        const bool ownerSourceProbeApplied = ApplyPackedSimYawOwnerSourceWriteProbe(
            size,
            retOffset,
            srcOwnerOffsetForProbe,
            inferredOwnerBase,
            callIndex);

        void* result = gOriginalCpuD0BlockCopy(dst, src, size);

        const bool packedProbeApplied = ApplyPackedSimYawWriteProbe(
            dst,
            size,
            retOffset,
            srcOwnerOffsetForProbe,
            inferredOwnerBase,
            callIndex);

        const bool dstRead = isTargetCaller && SafeReadBytes(dst, dstBytes, sizeof(dstBytes));
        const bool packedDstRead = shouldLogPacked && SafeReadBytes(dst, packedDstBytes, packedReadSize);
        if (dstRead)
        {
            EnterCriticalSection(&gCpuD0Lock);
            memcpy(gLatestCpuD0Block.bytes, dstBytes, sizeof(dstBytes));
            gLatestCpuD0Block.dst = dst;
            gLatestCpuD0Block.src = src;
            gLatestCpuD0Block.callIndex = callIndex;
            gLatestCpuD0Block.threadId = GetCurrentThreadId();
            QueryPerformanceCounter(&gLatestCpuD0Block.qpc);
            gLatestCpuD0Block.valid = true;
            if (ownerRead)
            {
                memcpy(gLatestCpuD0Block.ownerBytes, ownerBytes, sizeof(ownerBytes));
                gLatestCpuD0Block.ownerBase = ownerBase;
                gLatestCpuD0Block.ownerValid = true;
            }
            else
            {
                memset(gLatestCpuD0Block.ownerBytes, 0, sizeof(gLatestCpuD0Block.ownerBytes));
                gLatestCpuD0Block.ownerBase = ownerBase;
                gLatestCpuD0Block.ownerValid = false;
            }
            LeaveCriticalSection(&gCpuD0Lock);
        }

        if (shouldLogPacked)
        {
            const LONG packedLogIndex = InterlockedIncrement(&gCpuPackedCopyLogs);
            if (packedLogIndex <= kMaxCpuPackedCopyLogs)
            {
                const long long srcOwnerOffset = srcOwnerOffsetForProbe;
                const uintptr_t dstAddress = reinterpret_cast<uintptr_t>(dst);
                const long long dstOwnerOffset = inferredOwnerBase && dstAddress >= inferredOwnerBase && dstAddress < inferredOwnerBase + kCpuD0SourceOwnerReadSize
                    ? static_cast<long long>(dstAddress - inferredOwnerBase)
                    : -1;
                KAI_Log("[CPU-PACKED-COPY] #%ld Call=%ld Return=Persona5Royal.exe+0x%llX Dst=%p Src=%p Size=0x%llX InferredOwner=%p SrcOwnerOffset=%+lld DstOwnerOffset=%+lld SrcRead=%s DstRead=%s PackedSimYawOwnerSourceApplied=%s PackedSimYawProbeApplied=%s",
                    static_cast<long>(packedLogIndex),
                    static_cast<long>(callIndex),
                    static_cast<unsigned long long>(retOffset),
                    dst,
                    src,
                    static_cast<unsigned long long>(size),
                    reinterpret_cast<void*>(inferredOwnerBase),
                    srcOwnerOffset,
                    dstOwnerOffset,
                    packedSrcRead ? "YES" : "NO",
                    packedDstRead ? "YES" : "NO",
                    ownerSourceProbeApplied ? "YES" : "NO",
                    packedProbeApplied ? "YES" : "NO");

                if (packedSrcRead)
                    LogPackedBranchMap(retOffset, srcOwnerOffset, size, callIndex, packedSrcBytes, packedReadSize);
                if (packedSrcRead)
                    LogPackedCopyRows("CPU-PACKED-COPY-SRC", packedSrcBytes, packedReadSize);
                if (packedDstRead)
                    LogPackedCopyRows("CPU-PACKED-COPY-DST", packedDstBytes, packedReadSize);
            }
        }

        if (!shouldLog)
            return result;

        const LONG logIndex = InterlockedIncrement(&gCpuD0BlockCopyLogs);
        if (logIndex > kMaxCpuD0BlockCopyLogs)
            return result;

        KAI_Log("[CPU-D0-COPY] #%ld Call=%ld Return=Persona5Royal.exe+0x%llX Dst=%p Src=%p OwnerBase=Src-0x%llX=%p Size=0x%llX SrcRead=%s DstRead=%s OwnerRead=%s",
            static_cast<long>(logIndex),
            static_cast<long>(callIndex),
            static_cast<unsigned long long>(kCpuD0BlockCopyReturnOffset),
            dst,
            src,
            static_cast<unsigned long long>(kCpuD0SourceOwnerBackOffset),
            ownerBase,
            static_cast<unsigned long long>(size),
            srcRead ? "YES" : "NO",
            dstRead ? "YES" : "NO",
            ownerRead ? "YES" : "NO");

        if (srcRead)
            LogCpuD0BlockRows("CPU-D0-COPY-SRC", srcBytes, sizeof(srcBytes));
        if (dstRead)
            LogCpuD0BlockRows("CPU-D0-COPY-DST", dstBytes, sizeof(dstBytes));
        if (ownerRead)
        {
            LogCpuD0OwnerRows("CPU-D0-OWNER-COPY", ownerBytes, sizeof(ownerBytes));
            LogCpuD0OwnerPointerLikeValues("CPU-D0-OWNER-COPY-PTR", ownerBytes, sizeof(ownerBytes));
        }

        return result;
    }

    bool InstallCpuD0BlockCopyHook()
    {
        if (!kEnableCpuD0BlockCopyHook)
        {
            KAI_Log("[CPU-D0-COPY-HOOK] Install skipped Reason=Disabled Target=Persona5Royal.exe+0x%llX",
                static_cast<unsigned long long>(kCpuD0BlockCopyOffset));
            return true;
        }

        HMODULE exe = GetModuleHandleW(nullptr);
        const uintptr_t exeBase = reinterpret_cast<uintptr_t>(exe);
        const uintptr_t exeSize = ModuleImageSize(exe);
        if (!exeBase || !exeSize || kCpuD0BlockCopyOffset >= exeSize)
        {
            KAI_Log("[CPU-D0-COPY-HOOK] Install skipped Reason=BadExeRange Offset=0x%llX",
                static_cast<unsigned long long>(kCpuD0BlockCopyOffset));
            return false;
        }

        void* target = reinterpret_cast<void*>(exeBase + kCpuD0BlockCopyOffset);
        MH_STATUS status = MH_CreateHook(
            target,
            reinterpret_cast<void*>(&HookCpuD0BlockCopy),
            reinterpret_cast<void**>(&gOriginalCpuD0BlockCopy));

        if (status == MH_ERROR_ALREADY_CREATED)
            status = MH_OK;

        const bool ok = status == MH_OK && MH_EnableHook(target) == MH_OK;
        KAI_Log("[CPU-D0-COPY-HOOK] Install %s Target=Persona5Royal.exe+0x%llX ReturnFilter=Persona5Royal.exe+0x%llX Size=0x%llX Address=%p",
            ok ? "OK" : "FAILED",
            static_cast<unsigned long long>(kCpuD0BlockCopyOffset),
            static_cast<unsigned long long>(kCpuD0BlockCopyReturnOffset),
            static_cast<unsigned long long>(kCpuD0BlockCopySize),
            target);
        return ok;
    }

    bool InstallDrawCommandSubmitHook()
    {
        if (!kEnableDrawCommandSubmitSurvey)
        {
            KAI_Log("[DRAW-COMMAND-SUBMIT-HOOK] Install skipped Reason=Disabled Target=Persona5Royal.exe+0x%llX",
                static_cast<unsigned long long>(kDrawCommandSubmitOffset));
            return true;
        }

        HMODULE exe = GetModuleHandleW(nullptr);
        const uintptr_t exeBase = reinterpret_cast<uintptr_t>(exe);
        const uintptr_t exeSize = ModuleImageSize(exe);
        if (!exeBase || !exeSize || kDrawCommandSubmitOffset >= exeSize)
        {
            KAI_Log("[DRAW-COMMAND-SUBMIT-HOOK] Install skipped Reason=BadExeRange Offset=0x%llX",
                static_cast<unsigned long long>(kDrawCommandSubmitOffset));
            return false;
        }

        void* target = reinterpret_cast<void*>(exeBase + kDrawCommandSubmitOffset);
        MH_STATUS status = MH_CreateHook(
            target,
            reinterpret_cast<void*>(&HookDrawCommandSubmit),
            reinterpret_cast<void**>(&gOriginalDrawCommandSubmit));

        if (status == MH_ERROR_ALREADY_CREATED)
            status = MH_OK;

        const bool ok = status == MH_OK && MH_EnableHook(target) == MH_OK;
        KAI_Log("[DRAW-COMMAND-SUBMIT-HOOK] Install %s Target=Persona5Royal.exe+0x%llX Address=%p SampleStride=%ld",
            ok ? "OK" : "FAILED",
            static_cast<unsigned long long>(kDrawCommandSubmitOffset),
            target,
            static_cast<long>(kDrawCommandSubmitSampleStride));
        return ok;
    }

    void __fastcall HookCpuCameraProducer(void* dst, const void* src)
    {
        const LONG callIndex = InterlockedIncrement(&gCpuCameraProducerCalls);
        const bool sampleThisCall = callIndex <= 64 || (callIndex % 240) == 0;

        float srcRows[4][4]{};
        const bool srcLooksCamera = sampleThisCall && ReadProducerMatrixRows(src, srcRows);

        gOriginalCpuCameraProducer(dst, src);

        if (!srcLooksCamera)
            return;

        LONG currentLogs = InterlockedCompareExchange(&gCpuCameraProducerLogs, 0, 0);
        if (currentLogs >= kMaxCpuCameraHookLogs)
            return;

        const LONG logIndex = InterlockedIncrement(&gCpuCameraProducerLogs);
        if (logIndex > kMaxCpuCameraHookLogs)
            return;

        float dstRows[4][4]{};
        const bool dstLooksCamera = ReadProducerMatrixRows(dst, dstRows);
        const float srcDeltaT = sqrtf(
            (srcRows[3][0] - dstRows[3][0]) * (srcRows[3][0] - dstRows[3][0]) +
            (srcRows[3][1] - dstRows[3][1]) * (srcRows[3][1] - dstRows[3][1]) +
            (srcRows[3][2] - dstRows[3][2]) * (srcRows[3][2] - dstRows[3][2]));

        KAI_Log("[CPU-CAMERA-HOOK] #%ld Call=%ld Src=%p Dst=%p SrcLooks=YES DstLooks=%s DeltaT=%.6f",
            static_cast<long>(logIndex),
            static_cast<long>(callIndex),
            src,
            dst,
            dstLooksCamera ? "YES" : "NO",
            dstLooksCamera && IsFiniteFloat(srcDeltaT) ? srcDeltaT : -1.0f);
        LogMatrixRows("CPU-CAMERA-HOOK-SRC", srcRows);
        if (dstLooksCamera)
            LogMatrixRows("CPU-CAMERA-HOOK-DST", dstRows);
    }

    bool InstallCpuCameraProducerHook()
    {
        if (!kEnableCpuCameraProducerHook)
        {
            KAI_Log("[CPU-CAMERA-HOOK] Install skipped Reason=DisabledAfterCrash Target=Persona5Royal.exe+0x%llX",
                static_cast<unsigned long long>(kCpuCameraProducerOffset));
            return true;
        }

        HMODULE exe = GetModuleHandleW(nullptr);
        const uintptr_t exeBase = reinterpret_cast<uintptr_t>(exe);
        const uintptr_t exeSize = ModuleImageSize(exe);
        if (!exeBase || !exeSize || kCpuCameraProducerOffset >= exeSize)
        {
            KAI_Log("[CPU-CAMERA-HOOK] Install skipped Reason=BadExeRange Offset=0x%llX",
                static_cast<unsigned long long>(kCpuCameraProducerOffset));
            return false;
        }

        void* target = reinterpret_cast<void*>(exeBase + kCpuCameraProducerOffset);
        MH_STATUS status = MH_CreateHook(
            target,
            reinterpret_cast<void*>(&HookCpuCameraProducer),
            reinterpret_cast<void**>(&gOriginalCpuCameraProducer));

        if (status == MH_ERROR_ALREADY_CREATED)
            status = MH_OK;

        const bool ok = status == MH_OK && MH_EnableHook(target) == MH_OK;
        KAI_Log("[CPU-CAMERA-HOOK] Install %s Target=Persona5Royal.exe+0x%llX Address=%p",
            ok ? "OK" : "FAILED",
            static_cast<unsigned long long>(kCpuCameraProducerOffset),
            target);
        return ok;
    }

    void RestoreCpuCameraCallsiteBreakpoint()
    {
        if (!gCpuCameraCallsiteAddress || !gCpuCameraCallsiteOriginalByte)
            return;

        DWORD oldProtect = 0;
        if (VirtualProtect(
            reinterpret_cast<void*>(gCpuCameraCallsiteAddress),
            1,
            PAGE_EXECUTE_READWRITE,
            &oldProtect))
        {
            *reinterpret_cast<uint8_t*>(gCpuCameraCallsiteAddress) = gCpuCameraCallsiteOriginalByte;
            FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(gCpuCameraCallsiteAddress), 1);
            DWORD ignored = 0;
            VirtualProtect(
                reinterpret_cast<void*>(gCpuCameraCallsiteAddress),
                1,
                oldProtect,
                &ignored);
        }
    }

    void RestoreCpuCameraReturnBreakpoint()
    {
        if (!gCpuCameraReturnAddress || !gCpuCameraReturnOriginalByte)
            return;

        DWORD oldProtect = 0;
        if (VirtualProtect(
            reinterpret_cast<void*>(gCpuCameraReturnAddress),
            1,
            PAGE_EXECUTE_READWRITE,
            &oldProtect))
        {
            *reinterpret_cast<uint8_t*>(gCpuCameraReturnAddress) = gCpuCameraReturnOriginalByte;
            FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(gCpuCameraReturnAddress), 1);
            DWORD ignored = 0;
            VirtualProtect(
                reinterpret_cast<void*>(gCpuCameraReturnAddress),
                1,
                oldProtect,
                &ignored);
        }
    }

    bool ArmCpuCameraReturnBreakpoint()
    {
        if (InterlockedCompareExchange(&gCpuCameraReturnBpArmed, 1, 1) == 1)
            return true;

        HMODULE exe = GetModuleHandleW(nullptr);
        const uintptr_t exeBase = reinterpret_cast<uintptr_t>(exe);
        const uintptr_t exeSize = ModuleImageSize(exe);
        if (!exeBase || !exeSize || kCpuCameraCallsiteReturnOffset >= exeSize)
        {
            KAI_Log("[CPU-CAMERA-RETURN-BP] Arm failed Reason=BadExeRange Offset=0x%llX",
                static_cast<unsigned long long>(kCpuCameraCallsiteReturnOffset));
            return false;
        }

        const uintptr_t address = exeBase + kCpuCameraCallsiteReturnOffset;
        uint8_t currentByte = 0;
        if (!SafeReadBytes(reinterpret_cast<void*>(address), &currentByte, sizeof(currentByte)))
        {
            KAI_Log("[CPU-CAMERA-RETURN-BP] Arm failed Reason=ReadByte Address=%p",
                reinterpret_cast<void*>(address));
            return false;
        }

        DWORD oldProtect = 0;
        if (!VirtualProtect(reinterpret_cast<void*>(address), 1, PAGE_EXECUTE_READWRITE, &oldProtect))
        {
            KAI_Log("[CPU-CAMERA-RETURN-BP] Arm failed Reason=VirtualProtect Address=%p GLE=%lu",
                reinterpret_cast<void*>(address),
                GetLastError());
            return false;
        }

        gCpuCameraReturnAddress = address;
        gCpuCameraReturnOriginalByte = currentByte;
        *reinterpret_cast<uint8_t*>(address) = 0xCC;
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(address), 1);

        DWORD ignored = 0;
        VirtualProtect(reinterpret_cast<void*>(address), 1, oldProtect, &ignored);

        InterlockedExchange(&gCpuCameraReturnBpArmed, 1);
        KAI_Log("[CPU-CAMERA-RETURN-BP] Armed Sample=%ld Return=Persona5Royal.exe+0x%llX Address=%p OriginalByte=0x%02X",
            static_cast<long>(gCpuCameraPendingSample),
            static_cast<unsigned long long>(kCpuCameraCallsiteReturnOffset),
            reinterpret_cast<void*>(address),
            currentByte);
        return true;
    }

    bool ArmCpuCameraCallsiteBreakpoint()
    {
        if (!kEnableCpuCameraCallsiteOneShot)
        {
            KAI_Log("[CPU-CAMERA-CALLSITE-BP] Arm skipped Reason=Disabled Target=Persona5Royal.exe+0x%llX",
                static_cast<unsigned long long>(kCpuCameraCallsiteOffset));
            return true;
        }

        if (InterlockedCompareExchange(&gCpuCameraCallsiteBpHits, 0, 0) >= kMaxCpuCameraCallsiteSamples)
            return true;

        if (InterlockedCompareExchange(&gCpuCameraCallsiteBpArmed, 1, 1) == 1)
            return true;

        HMODULE exe = GetModuleHandleW(nullptr);
        const uintptr_t exeBase = reinterpret_cast<uintptr_t>(exe);
        const uintptr_t exeSize = ModuleImageSize(exe);
        if (!exeBase || !exeSize || kCpuCameraCallsiteOffset >= exeSize)
        {
            KAI_Log("[CPU-CAMERA-CALLSITE-BP] Arm failed Reason=BadExeRange Offset=0x%llX",
                static_cast<unsigned long long>(kCpuCameraCallsiteOffset));
            return false;
        }

        const uintptr_t address = exeBase + kCpuCameraCallsiteOffset;
        uint8_t currentByte = 0;
        if (!SafeReadBytes(reinterpret_cast<void*>(address), &currentByte, sizeof(currentByte)))
        {
            KAI_Log("[CPU-CAMERA-CALLSITE-BP] Arm failed Reason=ReadByte Address=%p",
                reinterpret_cast<void*>(address));
            return false;
        }

        if (currentByte != 0xE8)
        {
            KAI_Log("[CPU-CAMERA-CALLSITE-BP] Arm failed Reason=UnexpectedByte Address=%p Byte=0x%02X Expected=0xE8",
                reinterpret_cast<void*>(address),
                currentByte);
            return false;
        }

        DWORD oldProtect = 0;
        if (!VirtualProtect(reinterpret_cast<void*>(address), 1, PAGE_EXECUTE_READWRITE, &oldProtect))
        {
            KAI_Log("[CPU-CAMERA-CALLSITE-BP] Arm failed Reason=VirtualProtect Address=%p GLE=%lu",
                reinterpret_cast<void*>(address),
                GetLastError());
            return false;
        }

        gCpuCameraCallsiteAddress = address;
        gCpuCameraCallsiteOriginalByte = currentByte;
        *reinterpret_cast<uint8_t*>(address) = 0xCC;
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(address), 1);

        DWORD ignored = 0;
        VirtualProtect(reinterpret_cast<void*>(address), 1, oldProtect, &ignored);

        InterlockedExchange(&gCpuCameraCallsiteBpArmed, 1);
        InterlockedExchange(&gCpuCameraCallsiteBpDone, 0);
        KAI_Log("[CPU-CAMERA-CALLSITE-BP] Armed SampleNext=%ld/%ld Target=Persona5Royal.exe+0x%llX Address=%p OriginalByte=0x%02X",
            static_cast<long>(InterlockedCompareExchange(&gCpuCameraCallsiteBpHits, 0, 0) + 1),
            static_cast<long>(kMaxCpuCameraCallsiteSamples),
            static_cast<unsigned long long>(kCpuCameraCallsiteOffset),
            reinterpret_cast<void*>(address),
            currentByte);
        return true;
    }

    bool HandleCpuCameraCallsiteBreakpoint(EXCEPTION_POINTERS* exceptionInfo)
    {
        if (!exceptionInfo ||
            !exceptionInfo->ExceptionRecord ||
            !exceptionInfo->ContextRecord ||
            exceptionInfo->ExceptionRecord->ExceptionCode != EXCEPTION_BREAKPOINT ||
            InterlockedCompareExchange(&gCpuCameraCallsiteBpArmed, 1, 1) != 1)
        {
            return false;
        }

        CONTEXT* ctx = exceptionInfo->ContextRecord;
        uintptr_t rip = static_cast<uintptr_t>(ctx->Rip);
        uintptr_t breakpointAddress = rip;
        if (breakpointAddress == gCpuCameraCallsiteAddress + 1)
            breakpointAddress = gCpuCameraCallsiteAddress;

        if (breakpointAddress != gCpuCameraCallsiteAddress)
            return false;

        InterlockedExchange(&gCpuCameraCallsiteBpArmed, 0);
        InterlockedExchange(&gCpuCameraCallsiteBpDone, 0);
        RestoreCpuCameraCallsiteBreakpoint();
        const LONG sampleIndex = InterlockedIncrement(&gCpuCameraCallsiteBpHits);

        const uintptr_t expectedSrcPtrAddress = static_cast<uintptr_t>(ctx->R10) + 0x10;
        const uintptr_t expectedDst = static_cast<uintptr_t>(ctx->R8) + 0x70;
        uintptr_t loadedSrc = 0;
        const bool readSrcPtr = SafeReadBytes(
            reinterpret_cast<void*>(expectedSrcPtrAddress),
            &loadedSrc,
            sizeof(loadedSrc));

        float srcRows[4][4]{};
        float dstRows[4][4]{};
        const bool srcLooks = readSrcPtr && ReadProducerMatrixRows(reinterpret_cast<void*>(loadedSrc), srcRows);
        const bool dstLooks = ReadProducerMatrixRows(reinterpret_cast<void*>(expectedDst), dstRows);

        KAI_Log("[CPU-CAMERA-CALLSITE-BP] Hit Sample=%ld/%ld Target=Persona5Royal.exe+0x%llX RIP=%p Thread=%lu R8=%p R10=%p R10Plus10=%p ReadSrcPtr=%s Src=%p Dst=R8+0x70=%p SrcLooks=%s DstLooks=%s",
            static_cast<long>(sampleIndex),
            static_cast<long>(kMaxCpuCameraCallsiteSamples),
            static_cast<unsigned long long>(kCpuCameraCallsiteOffset),
            reinterpret_cast<void*>(ctx->Rip),
            static_cast<unsigned long>(GetCurrentThreadId()),
            reinterpret_cast<void*>(ctx->R8),
            reinterpret_cast<void*>(ctx->R10),
            reinterpret_cast<void*>(expectedSrcPtrAddress),
            readSrcPtr ? "YES" : "NO",
            reinterpret_cast<void*>(loadedSrc),
            reinterpret_cast<void*>(expectedDst),
            srcLooks ? "YES" : "NO",
            dstLooks ? "YES" : "NO");

        KAI_Log("[CPU-CAMERA-CALLSITE-REGS] RAX=%p RBX=%p RCX=%p RDX=%p RSI=%p RDI=%p R8=%p R9=%p R10=%p R11=%p",
            reinterpret_cast<void*>(ctx->Rax),
            reinterpret_cast<void*>(ctx->Rbx),
            reinterpret_cast<void*>(ctx->Rcx),
            reinterpret_cast<void*>(ctx->Rdx),
            reinterpret_cast<void*>(ctx->Rsi),
            reinterpret_cast<void*>(ctx->Rdi),
            reinterpret_cast<void*>(ctx->R8),
            reinterpret_cast<void*>(ctx->R9),
            reinterpret_cast<void*>(ctx->R10),
            reinterpret_cast<void*>(ctx->R11));

        if (srcLooks)
            LogMatrixRows("CPU-CAMERA-CALLSITE-SRC", srcRows);
        if (dstLooks)
            LogMatrixRows("CPU-CAMERA-CALLSITE-DST-BEFORE", dstRows);

        gCpuCameraPendingSample = sampleIndex;
        gCpuCameraPendingSrc = loadedSrc;
        gCpuCameraPendingDst = expectedDst;
        gCpuCameraPendingR8 = static_cast<uintptr_t>(ctx->R8);
        gCpuCameraPendingR10 = static_cast<uintptr_t>(ctx->R10);
        if (!ArmCpuCameraReturnBreakpoint())
        {
            InterlockedExchange(&gCpuCameraCallsiteBpDone, 1);
            gCpuCameraCallsiteNextArmAt = GetTickCount() + kCpuCameraCallsiteSampleIntervalMs;
        }

        ctx->Rip = gCpuCameraCallsiteAddress;
        return true;
    }

    bool HandleCpuCameraReturnBreakpoint(EXCEPTION_POINTERS* exceptionInfo)
    {
        if (!exceptionInfo ||
            !exceptionInfo->ExceptionRecord ||
            !exceptionInfo->ContextRecord ||
            exceptionInfo->ExceptionRecord->ExceptionCode != EXCEPTION_BREAKPOINT ||
            InterlockedCompareExchange(&gCpuCameraReturnBpArmed, 1, 1) != 1)
        {
            return false;
        }

        CONTEXT* ctx = exceptionInfo->ContextRecord;
        uintptr_t rip = static_cast<uintptr_t>(ctx->Rip);
        uintptr_t breakpointAddress = rip;
        if (breakpointAddress == gCpuCameraReturnAddress + 1)
            breakpointAddress = gCpuCameraReturnAddress;

        if (breakpointAddress != gCpuCameraReturnAddress)
            return false;

        InterlockedExchange(&gCpuCameraReturnBpArmed, 0);
        RestoreCpuCameraReturnBreakpoint();

        float dstRows[4][4]{};
        const bool dstLooks = ReadProducerMatrixRows(reinterpret_cast<void*>(gCpuCameraPendingDst), dstRows);
        float srcRows[4][4]{};
        const bool srcStillLooks = ReadProducerMatrixRows(reinterpret_cast<void*>(gCpuCameraPendingSrc), srcRows);

        KAI_Log("[CPU-CAMERA-RETURN-BP] Hit Sample=%ld/%ld RIP=%p Thread=%lu Src=%p Dst=%p R8=%p R10=%p SrcStillLooks=%s DstAfterLooks=%s",
            static_cast<long>(gCpuCameraPendingSample),
            static_cast<long>(kMaxCpuCameraCallsiteSamples),
            reinterpret_cast<void*>(ctx->Rip),
            static_cast<unsigned long>(GetCurrentThreadId()),
            reinterpret_cast<void*>(gCpuCameraPendingSrc),
            reinterpret_cast<void*>(gCpuCameraPendingDst),
            reinterpret_cast<void*>(gCpuCameraPendingR8),
            reinterpret_cast<void*>(gCpuCameraPendingR10),
            srcStillLooks ? "YES" : "NO",
            dstLooks ? "YES" : "NO");

        if (srcStillLooks)
            LogMatrixRows("CPU-CAMERA-RETURN-SRC-STILL", srcRows);
        if (dstLooks)
            LogMatrixRows("CPU-CAMERA-RETURN-DST-AFTER", dstRows);

        StoreCpuCameraReturnSample(
            gCpuCameraPendingSample,
            gCpuCameraPendingSrc,
            gCpuCameraPendingDst,
            gCpuCameraPendingR8,
            gCpuCameraPendingR10,
            srcStillLooks,
            dstLooks,
            srcRows,
            dstRows);

        if (dstLooks)
            ArmCpuDstConsumerWatchInContext(ctx, gCpuCameraPendingDst, gCpuCameraPendingSample);

        InterlockedExchange(&gCpuCameraCallsiteBpDone, 1);
        gCpuCameraCallsiteNextArmAt = GetTickCount() + kCpuCameraCallsiteSampleIntervalMs;
        ctx->Rip = gCpuCameraReturnAddress;
        return true;
    }

    void M128AToFloat4(const M128A& value, float out[4])
    {
        uint64_t lanes[2]{
            static_cast<uint64_t>(value.Low),
            static_cast<uint64_t>(value.High)
        };
        memcpy(out, lanes, sizeof(float) * 4);
    }

    void LogXmmFloat4(const char* label, int index, const M128A& value)
    {
        float v[4]{};
        M128AToFloat4(value, v);
        KAI_Log("[%s] XMM%d=(%.6f %.6f %.6f %.6f)",
            label,
            index,
            v[0],
            v[1],
            v[2],
            v[3]);
    }

    void LogFloat4AtAddress(const char* label, uintptr_t base, int offset)
    {
        if (!base)
            return;

        const uintptr_t address = offset < 0
            ? base - static_cast<uintptr_t>(-offset)
            : base + static_cast<uintptr_t>(offset);

        float v[4]{};
        const bool ok = SafeReadBytes(reinterpret_cast<void*>(address), v, sizeof(v)) &&
            IsFiniteFloat(v[0]) && IsFiniteFloat(v[1]) &&
            IsFiniteFloat(v[2]) && IsFiniteFloat(v[3]);

        KAI_Log("[HW-PRODUCER-MEM] %s Base=%p Offset=%+d Addr=%p Read=%s F4=(%.6f %.6f %.6f %.6f)",
            label,
            reinterpret_cast<void*>(base),
            offset,
            reinterpret_cast<void*>(address),
            ok ? "YES" : "NO",
            v[0],
            v[1],
            v[2],
            v[3]);
    }

    void LogProducerFloatWindow(const char* label, uintptr_t base)
    {
        if (!base)
            return;

        LogFloat4AtAddress(label, base, -0x40);
        LogFloat4AtAddress(label, base, -0x30);
        LogFloat4AtAddress(label, base, -0x20);
        LogFloat4AtAddress(label, base, -0x10);
        LogFloat4AtAddress(label, base, 0x00);
        LogFloat4AtAddress(label, base, 0x10);
        LogFloat4AtAddress(label, base, 0x20);
        LogFloat4AtAddress(label, base, 0x30);
        LogFloat4AtAddress(label, base, 0x40);
        LogFloat4AtAddress(label, base, 0x50);
        LogFloat4AtAddress(label, base, 0x60);
    }

    void LogProducerStackCandidates(const CONTEXT* ctx)
    {
        if (!ctx)
            return;

        uintptr_t stackValues[48]{};
        const bool ok = SafeReadBytes(reinterpret_cast<void*>(ctx->Rsp), stackValues, sizeof(stackValues));

        HMODULE exe = GetModuleHandleW(nullptr);
        const uintptr_t exeBase = reinterpret_cast<uintptr_t>(exe);
        const uintptr_t exeSize = ModuleImageSize(exe);

        int logged = 0;
        for (int i = 0; ok && i < static_cast<int>(sizeof(stackValues) / sizeof(stackValues[0])); ++i)
        {
            const uintptr_t value = stackValues[i];
            if (exeBase && exeSize && value >= exeBase && value < exeBase + exeSize)
            {
                KAI_Log("[HW-PRODUCER-STACK] slot=%02d rsp+0x%02X value=%p Persona5Royal.exe+0x%llX",
                    i,
                    i * static_cast<int>(sizeof(uintptr_t)),
                    reinterpret_cast<void*>(value),
                    static_cast<unsigned long long>(value - exeBase));
                if (++logged >= 12)
                    break;
            }
        }

        if (!ok || logged == 0)
        {
            KAI_Log("[HW-PRODUCER-STACK] Read=%s executable-return-candidates=%d RSP=%p",
                ok ? "YES" : "NO",
                logged,
                reinterpret_cast<void*>(ctx->Rsp));
        }
    }

    void LogProducerContextDetails(const CONTEXT* ctx)
    {
        if (!ctx)
            return;

        LogCodeWindow("HW-PRODUCER-CODE-WINDOW", static_cast<uintptr_t>(ctx->Rip));

        LogXmmFloat4("HW-PRODUCER-XMM", 0, ctx->Xmm0);
        LogXmmFloat4("HW-PRODUCER-XMM", 1, ctx->Xmm1);
        LogXmmFloat4("HW-PRODUCER-XMM", 2, ctx->Xmm2);
        LogXmmFloat4("HW-PRODUCER-XMM", 3, ctx->Xmm3);
        LogXmmFloat4("HW-PRODUCER-XMM", 4, ctx->Xmm4);
        LogXmmFloat4("HW-PRODUCER-XMM", 5, ctx->Xmm5);
        LogXmmFloat4("HW-PRODUCER-XMM", 6, ctx->Xmm6);
        LogXmmFloat4("HW-PRODUCER-XMM", 7, ctx->Xmm7);
        LogXmmFloat4("HW-PRODUCER-XMM", 8, ctx->Xmm8);
        LogXmmFloat4("HW-PRODUCER-XMM", 9, ctx->Xmm9);
        LogXmmFloat4("HW-PRODUCER-XMM", 10, ctx->Xmm10);
        LogXmmFloat4("HW-PRODUCER-XMM", 11, ctx->Xmm11);
        LogXmmFloat4("HW-PRODUCER-XMM", 12, ctx->Xmm12);
        LogXmmFloat4("HW-PRODUCER-XMM", 13, ctx->Xmm13);
        LogXmmFloat4("HW-PRODUCER-XMM", 14, ctx->Xmm14);
        LogXmmFloat4("HW-PRODUCER-XMM", 15, ctx->Xmm15);

        LogProducerFloatWindow("RCX_DEST", static_cast<uintptr_t>(ctx->Rcx));
        LogProducerFloatWindow("R8_DEST_MINUS_30", static_cast<uintptr_t>(ctx->R8));
        LogProducerFloatWindow("RDX_SOURCE", static_cast<uintptr_t>(ctx->Rdx));
        LogProducerFloatWindow("RBX_RSI_SOURCE", static_cast<uintptr_t>(ctx->Rbx));
        if (ctx->Rsi != ctx->Rbx)
            LogProducerFloatWindow("RSI_SOURCE", static_cast<uintptr_t>(ctx->Rsi));
        LogProducerFloatWindow("R11_SOURCE", static_cast<uintptr_t>(ctx->R11));
        LogProducerFloatWindow("R10_CONTEXT", static_cast<uintptr_t>(ctx->R10));
        LogProducerFloatWindow("RDI_CONTEXT", static_cast<uintptr_t>(ctx->Rdi));
        LogProducerStackCandidates(ctx);
    }

    void RestoreSourceGuardPage()
    {
        if (!gSourceGuardPage || !gSourceGuardOldProtect)
            return;

        DWORD ignored = 0;
        VirtualProtect(
            reinterpret_cast<void*>(gSourceGuardPage),
            gPageSize,
            gSourceGuardOldProtect,
            &ignored);
    }

    const char* GuardAccessName(ULONG_PTR accessType)
    {
        switch (accessType)
        {
        case 0:
            return "READ";
        case 1:
            return "WRITE";
        case 8:
            return "EXECUTE";
        default:
            return "UNKNOWN";
        }
    }

    DWORD64 BuildWriteWatchDr7()
    {
        DWORD64 dr7 = 0;

        // Local enable bits for DR0-DR3.
        dr7 |= (1ull << 0);
        dr7 |= (1ull << 2);
        dr7 |= (1ull << 4);
        dr7 |= (1ull << 6);

        // RW=01b means write watch. LEN=11b means 4 bytes.
        dr7 |= (1ull << 16) | (3ull << 18);
        dr7 |= (1ull << 20) | (3ull << 22);
        dr7 |= (1ull << 24) | (3ull << 26);
        dr7 |= (1ull << 28) | (3ull << 30);

        return dr7;
    }

    DWORD64 BuildReadWriteWatchDr7()
    {
        DWORD64 dr7 = 0;

        // Local enable bits for DR0-DR3.
        dr7 |= (1ull << 0);
        dr7 |= (1ull << 2);
        dr7 |= (1ull << 4);
        dr7 |= (1ull << 6);

        // RW=11b means data read/write watch. LEN=11b means 4 bytes.
        dr7 |= (3ull << 16) | (3ull << 18);
        dr7 |= (3ull << 20) | (3ull << 22);
        dr7 |= (3ull << 24) | (3ull << 26);
        dr7 |= (3ull << 28) | (3ull << 30);

        return dr7;
    }

    const char* HwWatchStageName(LONG stage)
    {
        switch (stage)
        {
        case 1:
            return "ScratchUpload";
        case 2:
            return "UpstreamSource";
        case 3:
            return "ProducerSource";
        case 4:
            return "MatrixSource";
        case 5:
            return "CpuDstConsumer";
        default:
            return "Unknown";
        }
    }

    bool LooksLikeExecutableImageAddress(uintptr_t address)
    {
        HMODULE exe = GetModuleHandleW(nullptr);
        const uintptr_t exeBase = reinterpret_cast<uintptr_t>(exe);
        const uintptr_t exeSize = ModuleImageSize(exe);
        return exeBase && exeSize && address >= exeBase && address < exeBase + exeSize;
    }

    uintptr_t InferUpstreamBaseFromCopy(const CONTEXT* ctx)
    {
        if (!ctx || !gHwWatchBase)
            return 0;

        uintptr_t progress = 0;
        if (ctx->Rdi >= gHwWatchBase && ctx->Rdi <= gHwWatchBase + 0x00D0)
            progress = static_cast<uintptr_t>(ctx->Rdi - gHwWatchBase);

        const uintptr_t fromRsi = ctx->Rsi >= progress ? static_cast<uintptr_t>(ctx->Rsi - progress) : 0;
        const uintptr_t fromR9 = static_cast<uintptr_t>(ctx->R9);
        const uintptr_t fromR10 = static_cast<uintptr_t>(ctx->R10);

        if (fromR9 && fromR10 && fromR9 == fromR10)
            return fromR9;

        const uintptr_t deltaR9 = fromR9 > fromRsi ? fromR9 - fromRsi : fromRsi - fromR9;
        const uintptr_t deltaR10 = fromR10 > fromRsi ? fromR10 - fromRsi : fromRsi - fromR10;

        if (fromR9 && fromRsi && deltaR9 <= 0x10)
            return fromR9;

        if (fromR10 && fromRsi && deltaR10 <= 0x10)
            return fromR10;

        if (fromRsi)
            return fromRsi;

        return fromR9 ? fromR9 : fromR10;
    }

    uintptr_t InferProducerBaseFromVectorCopy(const CONTEXT* ctx)
    {
        if (!ctx)
            return 0;

        const uintptr_t fromR10 = static_cast<uintptr_t>(ctx->R10);
        if (fromR10)
            return fromR10;

        const uintptr_t effectiveSource = static_cast<uintptr_t>(ctx->Rcx + ctx->Rdx);
        if (effectiveSource >= 0x10)
            return effectiveSource - 0x10;

        return effectiveSource;
    }

    void SetWatchpointsInContext(CONTEXT* ctx, uintptr_t base)
    {
        ctx->Dr0 = base + kHwWatchOffsets[0];
        ctx->Dr1 = base + kHwWatchOffsets[1];
        ctx->Dr2 = base + kHwWatchOffsets[2];
        ctx->Dr3 = base + kHwWatchOffsets[3];
        ctx->Dr6 = 0;
        ctx->Dr7 = BuildWriteWatchDr7();
    }

    void SetCpuDstConsumerWatchpointsInContext(CONTEXT* ctx, uintptr_t base)
    {
        ctx->Dr0 = base + 0x00;
        ctx->Dr1 = base + 0x10;
        ctx->Dr2 = base + 0x20;
        ctx->Dr3 = base + 0x30;
        ctx->Dr6 = 0;
        ctx->Dr7 = BuildReadWriteWatchDr7();
    }

    void ArmCpuDstConsumerWatchInContext(CONTEXT* ctx, uintptr_t dstBase, LONG sampleIndex)
    {
        if (!kEnableCpuDstConsumerWatch || !ctx || !dstBase)
            return;

        if (InterlockedCompareExchange(&gHwWatchInstalled, 1, 1) == 1 &&
            InterlockedCompareExchange(&gHwWatchDone, 0, 0) == 0)
        {
            KAI_Log("[CPU-DST-CONSUMER-ARM] Skipped Sample=%ld Reason=ExistingWatchActive Stage=%s Base=%p",
                static_cast<long>(sampleIndex),
                HwWatchStageName(InterlockedCompareExchange(&gHwWatchStage, 0, 0)),
                reinterpret_cast<void*>(gHwWatchBase));
            return;
        }

        gHwWatchBase = dstBase;
        gHwWatchThreadId = GetCurrentThreadId();
        InterlockedExchange(&gHwWatchStage, 5);
        InterlockedExchange(&gHwWatchDone, 0);
        InterlockedExchange(&gHwWatchInstalled, 1);
        SetCpuDstConsumerWatchpointsInContext(ctx, dstBase);

        KAI_Log("[CPU-DST-CONSUMER-ARM] Sample=%ld Base=%p Thread=%lu Watch0=%p Watch1=%p Watch2=%p Watch3=%p DR7=0x%llX",
            static_cast<long>(sampleIndex),
            reinterpret_cast<void*>(dstBase),
            static_cast<unsigned long>(gHwWatchThreadId),
            reinterpret_cast<void*>(dstBase + 0x00),
            reinterpret_cast<void*>(dstBase + 0x10),
            reinterpret_cast<void*>(dstBase + 0x20),
            reinterpret_cast<void*>(dstBase + 0x30),
            static_cast<unsigned long long>(ctx->Dr7));
    }

    bool SetThreadHardwareWatchpoints(DWORD threadId, uintptr_t base, bool enable, bool logSuccess = true)
    {
        HANDLE thread = OpenThread(
            THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_QUERY_INFORMATION,
            FALSE,
            threadId);
        if (!thread)
        {
            KAI_Log("[HW-WRITE-ARM] OpenThread failed Thread=%lu Enable=%s GLE=%lu",
                static_cast<unsigned long>(threadId),
                enable ? "YES" : "NO",
                GetLastError());
            return false;
        }

        bool ok = false;
        const DWORD suspendResult = SuspendThread(thread);
        if (suspendResult == static_cast<DWORD>(-1))
        {
            KAI_Log("[HW-WRITE-ARM] SuspendThread failed Thread=%lu Enable=%s GLE=%lu",
                static_cast<unsigned long>(threadId),
                enable ? "YES" : "NO",
                GetLastError());
            CloseHandle(thread);
            return false;
        }

        CONTEXT ctx{};
        ctx.ContextFlags = CONTEXT_DEBUG_REGISTERS;
        if (GetThreadContext(thread, &ctx))
        {
            const DWORD64 oldDr7 = ctx.Dr7;

            if (enable)
            {
                ctx.Dr0 = base + kHwWatchOffsets[0];
                ctx.Dr1 = base + kHwWatchOffsets[1];
                ctx.Dr2 = base + kHwWatchOffsets[2];
                ctx.Dr3 = base + kHwWatchOffsets[3];
                ctx.Dr6 = 0;
                ctx.Dr7 = BuildWriteWatchDr7();
            }
            else
            {
                ctx.Dr0 = 0;
                ctx.Dr1 = 0;
                ctx.Dr2 = 0;
                ctx.Dr3 = 0;
                ctx.Dr6 = 0;
                ctx.Dr7 = 0;
            }

            ok = SetThreadContext(thread, &ctx) != FALSE;
            if (logSuccess || !ok)
            {
                KAI_Log("[HW-WRITE-ARM] %s Thread=%lu Base=%p Watch0=%p Watch1=%p Watch2=%p Watch3=%p OldDR7=0x%llX NewDR7=0x%llX GLE=%lu",
                    ok ? (enable ? "Installed" : "Cleared") : "Failed",
                    static_cast<unsigned long>(threadId),
                    reinterpret_cast<void*>(base),
                    reinterpret_cast<void*>(base + kHwWatchOffsets[0]),
                    reinterpret_cast<void*>(base + kHwWatchOffsets[1]),
                    reinterpret_cast<void*>(base + kHwWatchOffsets[2]),
                    reinterpret_cast<void*>(base + kHwWatchOffsets[3]),
                    static_cast<unsigned long long>(oldDr7),
                    static_cast<unsigned long long>(ctx.Dr7),
                    ok ? 0 : GetLastError());
            }
        }
        else
        {
            KAI_Log("[HW-WRITE-ARM] GetThreadContext failed Thread=%lu Enable=%s GLE=%lu",
                static_cast<unsigned long>(threadId),
                enable ? "YES" : "NO",
                GetLastError());
        }

        ResumeThread(thread);
        CloseHandle(thread);
        return ok;
    }

    void SetAllOtherThreadHardwareWatchpoints(uintptr_t base, bool enable)
    {
        if (!base)
            return;

        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snapshot == INVALID_HANDLE_VALUE)
        {
            KAI_Log("[HW-ALLTHREAD-ARM] Snapshot failed Enable=%s Base=%p GLE=%lu",
                enable ? "YES" : "NO",
                reinterpret_cast<void*>(base),
                GetLastError());
            return;
        }

        const DWORD pid = GetCurrentProcessId();
        const DWORD currentThread = GetCurrentThreadId();
        int attempted = 0;
        int okCount = 0;
        int failCount = 0;
        int skipped = 0;

        THREADENTRY32 entry{};
        entry.dwSize = sizeof(entry);
        if (Thread32First(snapshot, &entry))
        {
            do
            {
                if (entry.th32OwnerProcessID != pid)
                    continue;

                if (entry.th32ThreadID == currentThread)
                {
                    ++skipped;
                    continue;
                }

                ++attempted;
                if (SetThreadHardwareWatchpoints(entry.th32ThreadID, base, enable, false))
                    ++okCount;
                else
                    ++failCount;
            } while (Thread32Next(snapshot, &entry));
        }
        else
        {
            KAI_Log("[HW-ALLTHREAD-ARM] Thread32First failed Enable=%s Base=%p GLE=%lu",
                enable ? "YES" : "NO",
                reinterpret_cast<void*>(base),
                GetLastError());
        }

        CloseHandle(snapshot);

        KAI_Log("[HW-ALLTHREAD-ARM] Enable=%s Base=%p Attempted=%d InstalledOrCleared=%d Failed=%d SkippedCurrent=%d",
            enable ? "YES" : "NO",
            reinterpret_cast<void*>(base),
            attempted,
            okCount,
            failCount,
            skipped);
    }

    DWORD WINAPI HwWriteWatchInstallThreadProc(void*)
    {
        const DWORD threadId = gHwWatchThreadId;
        const uintptr_t base = gHwWatchBase;
        const bool ok = threadId != 0 && base != 0 && SetThreadHardwareWatchpoints(threadId, base, true);
        InterlockedExchange(&gHwWatchInstalled, ok ? 1 : 0);
        if (!ok)
        {
            InterlockedExchange(&gHwWatchDone, 1);
            KAI_Log("[HW-WRITE-ARM] Failed permanently Thread=%lu Base=%p",
                static_cast<unsigned long>(threadId),
                reinterpret_cast<void*>(base));
        }
        return 0;
    }

    void ScheduleHwWriteWatchInstall(DWORD threadId)
    {
        gHwWatchThreadId = threadId;
        HANDLE thread = CreateThread(nullptr, 0, HwWriteWatchInstallThreadProc, nullptr, 0, nullptr);
        if (!thread)
        {
            InterlockedExchange(&gHwWatchDone, 1);
            KAI_Log("[HW-WRITE-ARM] CreateThread failed Thread=%lu Base=%p GLE=%lu",
                static_cast<unsigned long>(threadId),
                reinterpret_cast<void*>(gHwWatchBase),
                GetLastError());
            return;
        }

        CloseHandle(thread);
    }

    bool HandleHardwareWriteWatch(EXCEPTION_POINTERS* exceptionInfo)
    {
        if (!exceptionInfo ||
            !exceptionInfo->ContextRecord ||
            InterlockedCompareExchange(&gHwWatchInstalled, 1, 1) != 1 ||
            InterlockedCompareExchange(&gHwWatchDone, 0, 0) != 0)
        {
            return false;
        }

        CONTEXT* ctx = exceptionInfo->ContextRecord;
        const DWORD64 dr6 = ctx->Dr6;
        const DWORD64 hitMask = dr6 & 0x0F;
        if (!hitMask)
            return false;

        const LONG stage = InterlockedCompareExchange(&gHwWatchStage, 0, 0);
        const uintptr_t watch0 = gHwWatchBase + ((stage == 5) ? 0x00 : kHwWatchOffsets[0]);
        const uintptr_t watch1 = gHwWatchBase + ((stage == 5) ? 0x10 : kHwWatchOffsets[1]);
        const uintptr_t watch2 = gHwWatchBase + ((stage == 5) ? 0x20 : kHwWatchOffsets[2]);
        const uintptr_t watch3 = gHwWatchBase + ((stage == 5) ? 0x30 : kHwWatchOffsets[3]);

        if (stage == 5)
        {
            ctx->Dr0 = 0;
            ctx->Dr1 = 0;
            ctx->Dr2 = 0;
            ctx->Dr3 = 0;
            ctx->Dr6 = 0;
            ctx->Dr7 = 0;
            InterlockedExchange(&gHwWatchStage, 0);
            InterlockedExchange(&gHwWatchInstalled, 0);
            InterlockedExchange(&gHwWatchDone, 1);
        }

        uint8_t codeBytes[16]{};
        const bool haveCodeBytes = SafeReadBytes(reinterpret_cast<void*>(ctx->Rip), codeBytes, sizeof(codeBytes));

        KAI_Log("[HW-WRITE-HIT] Stage=%s DR6=0x%llX HitMask=0x%llX RIP=%p Thread=%lu Base=%p Watch0=%p Watch1=%p Watch2=%p Watch3=%p",
            HwWatchStageName(stage),
            static_cast<unsigned long long>(dr6),
            static_cast<unsigned long long>(hitMask),
            reinterpret_cast<void*>(ctx->Rip),
            static_cast<unsigned long>(GetCurrentThreadId()),
            reinterpret_cast<void*>(gHwWatchBase),
            reinterpret_cast<void*>(watch0),
            reinterpret_cast<void*>(watch1),
            reinterpret_cast<void*>(watch2),
            reinterpret_cast<void*>(watch3));

        KAI_Log("[HW-WRITE-REGS] RAX=%p RBX=%p RCX=%p RDX=%p RSI=%p RDI=%p R8=%p R9=%p R10=%p R11=%p",
            reinterpret_cast<void*>(ctx->Rax),
            reinterpret_cast<void*>(ctx->Rbx),
            reinterpret_cast<void*>(ctx->Rcx),
            reinterpret_cast<void*>(ctx->Rdx),
            reinterpret_cast<void*>(ctx->Rsi),
            reinterpret_cast<void*>(ctx->Rdi),
            reinterpret_cast<void*>(ctx->R8),
            reinterpret_cast<void*>(ctx->R9),
            reinterpret_cast<void*>(ctx->R10),
            reinterpret_cast<void*>(ctx->R11));

        KAI_Log("[HW-WRITE-CODE] Read=%s RIP=%p Bytes=%02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X",
            haveCodeBytes ? "YES" : "NO",
            reinterpret_cast<void*>(ctx->Rip),
            codeBytes[0],
            codeBytes[1],
            codeBytes[2],
            codeBytes[3],
            codeBytes[4],
            codeBytes[5],
            codeBytes[6],
            codeBytes[7],
            codeBytes[8],
            codeBytes[9],
            codeBytes[10],
            codeBytes[11],
            codeBytes[12],
            codeBytes[13],
            codeBytes[14],
            codeBytes[15]);

        LogCallsite(reinterpret_cast<void*>(ctx->Rip));

        if (stage == 5)
        {
            KAI_Log("[CPU-DST-CONSUMER-HIT] RIP=%p Thread=%lu DstBase=%p HitMask=0x%llX Watch0=%p Watch1=%p Watch2=%p Watch3=%p",
                reinterpret_cast<void*>(ctx->Rip),
                static_cast<unsigned long>(GetCurrentThreadId()),
                reinterpret_cast<void*>(gHwWatchBase),
                static_cast<unsigned long long>(hitMask),
                reinterpret_cast<void*>(watch0),
                reinterpret_cast<void*>(watch1),
                reinterpret_cast<void*>(watch2),
                reinterpret_cast<void*>(watch3));

            LogCodeWindow("CPU-DST-CONSUMER-CODE-WINDOW", static_cast<uintptr_t>(ctx->Rip));
            LogProducerStackCandidates(ctx);
        }
        else if (stage == 1)
        {
            const uintptr_t progress =
                (ctx->Rdi >= gHwWatchBase && ctx->Rdi <= gHwWatchBase + 0x00D0)
                ? static_cast<uintptr_t>(ctx->Rdi - gHwWatchBase)
                : 0;
            const uintptr_t fromRsi = ctx->Rsi >= progress ? static_cast<uintptr_t>(ctx->Rsi - progress) : 0;
            const uintptr_t upstreamBase = InferUpstreamBaseFromCopy(ctx);
            uint8_t upstreamBytes[16]{};
            const bool upstreamReadable = SafeReadBytes(reinterpret_cast<void*>(upstreamBase), upstreamBytes, sizeof(upstreamBytes));
            const bool upstreamInExe = LooksLikeExecutableImageAddress(upstreamBase);

            KAI_Log("[HW-UPSTREAM-REQUEST] CopyRIP=%p ScratchBase=%p Progress=0x%llX RDI=%p RSI=%p FromRSI=%p R9=%p R10=%p UpstreamBase=%p Readable=%s ExeImage=%s",
                reinterpret_cast<void*>(ctx->Rip),
                reinterpret_cast<void*>(gHwWatchBase),
                static_cast<unsigned long long>(progress),
                reinterpret_cast<void*>(ctx->Rdi),
                reinterpret_cast<void*>(ctx->Rsi),
                reinterpret_cast<void*>(fromRsi),
                reinterpret_cast<void*>(ctx->R9),
                reinterpret_cast<void*>(ctx->R10),
                reinterpret_cast<void*>(upstreamBase),
                upstreamReadable ? "YES" : "NO",
                upstreamInExe ? "YES" : "NO");

            if (upstreamBase &&
                upstreamBase != gHwWatchBase &&
                upstreamReadable)
            {
                gHwWatchUpstreamBase = upstreamBase;
                gHwWatchBase = upstreamBase;
                InterlockedExchange(&gHwWatchStage, 2);
                SetWatchpointsInContext(ctx, upstreamBase);

                KAI_Log("[HW-UPSTREAM-ARM-IN-CONTEXT] Base=%p Watch0=%p Watch1=%p Watch2=%p Watch3=%p DR7=0x%llX",
                    reinterpret_cast<void*>(gHwWatchBase),
                    reinterpret_cast<void*>(gHwWatchBase + kHwWatchOffsets[0]),
                    reinterpret_cast<void*>(gHwWatchBase + kHwWatchOffsets[1]),
                    reinterpret_cast<void*>(gHwWatchBase + kHwWatchOffsets[2]),
                    reinterpret_cast<void*>(gHwWatchBase + kHwWatchOffsets[3]),
                    static_cast<unsigned long long>(ctx->Dr7));

                return true;
            }

            KAI_Log("[HW-UPSTREAM-SKIP] Reason=BadOrUnreadableBase UpstreamBase=%p ScratchBase=%p",
                reinterpret_cast<void*>(upstreamBase),
                reinterpret_cast<void*>(gHwWatchBase));
        }
        else if (stage == 2)
        {
            KAI_Log("[HW-UPSTREAM-HIT] RIP=%p Thread=%lu UpstreamBase=%p ScratchBase=%p",
                reinterpret_cast<void*>(ctx->Rip),
                static_cast<unsigned long>(GetCurrentThreadId()),
                reinterpret_cast<void*>(gHwWatchUpstreamBase),
                const_cast<void*>(gCaptures[0].srcData));

            const uintptr_t producerBase = InferProducerBaseFromVectorCopy(ctx);
            uint8_t producerBytes[16]{};
            const bool producerReadable = SafeReadBytes(reinterpret_cast<void*>(producerBase), producerBytes, sizeof(producerBytes));
            const bool producerInExe = LooksLikeExecutableImageAddress(producerBase);

            KAI_Log("[HW-PRODUCER-REQUEST] UpstreamRIP=%p UpstreamBase=%p RCX=%p RDX=%p R10=%p ProducerBase=%p Readable=%s ExeImage=%s",
                reinterpret_cast<void*>(ctx->Rip),
                reinterpret_cast<void*>(gHwWatchUpstreamBase),
                reinterpret_cast<void*>(ctx->Rcx),
                reinterpret_cast<void*>(ctx->Rdx),
                reinterpret_cast<void*>(ctx->R10),
                reinterpret_cast<void*>(producerBase),
                producerReadable ? "YES" : "NO",
                producerInExe ? "YES" : "NO");

            if (producerBase &&
                producerBase != gHwWatchBase &&
                producerReadable)
            {
                gHwWatchProducerBase = producerBase;
                gHwWatchBase = producerBase;
                InterlockedExchange(&gHwWatchStage, 3);
                SetWatchpointsInContext(ctx, producerBase);

                KAI_Log("[HW-PRODUCER-ARM-IN-CONTEXT] Base=%p Watch0=%p Watch1=%p Watch2=%p Watch3=%p DR7=0x%llX",
                    reinterpret_cast<void*>(gHwWatchBase),
                    reinterpret_cast<void*>(gHwWatchBase + kHwWatchOffsets[0]),
                    reinterpret_cast<void*>(gHwWatchBase + kHwWatchOffsets[1]),
                    reinterpret_cast<void*>(gHwWatchBase + kHwWatchOffsets[2]),
                    reinterpret_cast<void*>(gHwWatchBase + kHwWatchOffsets[3]),
                    static_cast<unsigned long long>(ctx->Dr7));

                return true;
            }

            KAI_Log("[HW-PRODUCER-SKIP] Reason=BadOrUnreadableBase ProducerBase=%p UpstreamBase=%p",
                reinterpret_cast<void*>(producerBase),
                reinterpret_cast<void*>(gHwWatchUpstreamBase));
        }
        else if (stage == 3)
        {
            const uintptr_t matrixSourceBase = static_cast<uintptr_t>(ctx->Rdx);
            float sourceRows[4][4]{};
            const bool matrixSourceReadable = LooksLikeReadableMatrix4x4(matrixSourceBase, sourceRows);

            if (!matrixSourceBase || !matrixSourceReadable || matrixSourceBase == gHwWatchBase)
            {
                const LONG ignored = InterlockedIncrement(&gHwProducerIgnoredHits);
                KAI_Log("[HW-PRODUCER-IGNORED] Count=%ld/%ld RIP=%p ProducerBase=%p RDX=%p ReadableMatrix=%s Reason=%s",
                    static_cast<long>(ignored),
                    static_cast<long>(kMaxProducerIgnoredHits),
                    reinterpret_cast<void*>(ctx->Rip),
                    reinterpret_cast<void*>(gHwWatchProducerBase),
                    reinterpret_cast<void*>(matrixSourceBase),
                    matrixSourceReadable ? "YES" : "NO",
                    matrixSourceBase == gHwWatchBase ? "SourceEqualsProducerBase" : "NoReadableMatrixSource");

                if (ignored <= kMaxProducerIgnoredHits)
                {
                    SetWatchpointsInContext(ctx, gHwWatchBase);
                    return true;
                }

                KAI_Log("[HW-PRODUCER-IGNORE-LIMIT] Reached limit waiting for matrix packer. LastRIP=%p ProducerBase=%p LastRDX=%p",
                    reinterpret_cast<void*>(ctx->Rip),
                    reinterpret_cast<void*>(gHwWatchProducerBase),
                    reinterpret_cast<void*>(matrixSourceBase));
            }

            KAI_Log("[HW-PRODUCER-HIT] RIP=%p Thread=%lu ProducerBase=%p UpstreamBase=%p ScratchBase=%p",
                reinterpret_cast<void*>(ctx->Rip),
                static_cast<unsigned long>(GetCurrentThreadId()),
                reinterpret_cast<void*>(gHwWatchProducerBase),
                reinterpret_cast<void*>(gHwWatchUpstreamBase),
                const_cast<void*>(gCaptures[0].srcData));

            LogProducerContextDetails(ctx);

            KAI_Log("[HW-MATRIX-SOURCE-REQUEST] ProducerRIP=%p MatrixSource=%p Readable=%s Row0=(%.6f %.6f %.6f %.6f) Row3=(%.6f %.6f %.6f %.6f)",
                reinterpret_cast<void*>(ctx->Rip),
                reinterpret_cast<void*>(matrixSourceBase),
                matrixSourceReadable ? "YES" : "NO",
                sourceRows[0][0],
                sourceRows[0][1],
                sourceRows[0][2],
                sourceRows[0][3],
                sourceRows[3][0],
                sourceRows[3][1],
                sourceRows[3][2],
                sourceRows[3][3]);

            if (matrixSourceBase &&
                matrixSourceBase != gHwWatchBase &&
                matrixSourceReadable)
            {
                gHwWatchMatrixSourceBase = matrixSourceBase;
                gHwWatchBase = matrixSourceBase;
                InterlockedExchange(&gHwWatchStage, 4);
                SetWatchpointsInContext(ctx, matrixSourceBase);

                KAI_Log("[HW-MATRIX-SOURCE-ARM-IN-CONTEXT] Base=%p Watch0=%p Watch1=%p Watch2=%p Watch3=%p DR7=0x%llX",
                    reinterpret_cast<void*>(gHwWatchBase),
                    reinterpret_cast<void*>(gHwWatchBase + kHwWatchOffsets[0]),
                    reinterpret_cast<void*>(gHwWatchBase + kHwWatchOffsets[1]),
                    reinterpret_cast<void*>(gHwWatchBase + kHwWatchOffsets[2]),
                    reinterpret_cast<void*>(gHwWatchBase + kHwWatchOffsets[3]),
                    static_cast<unsigned long long>(ctx->Dr7));

                if (kEnableAllThreadMatrixSourceWatch)
                {
                    gHwWatchAllThreadsBase = matrixSourceBase;
                    InterlockedExchange(&gHwWatchAllThreadsInstallRequested, 1);
                    KAI_Log("[HW-ALLTHREAD-REQUEST] MatrixSource=%p Reason=CatchWriterOnAnyThread",
                        reinterpret_cast<void*>(matrixSourceBase));
                }
                else
                {
                    KAI_Log("[HW-ALLTHREAD-SKIP] MatrixSource=%p Reason=DisabledAfterCrash LastLead=Persona5Royal.exe+0x213759 HitWasMatrixSourcePlus0x80",
                        reinterpret_cast<void*>(matrixSourceBase));
                }

                KAI_Log("[SOURCE-GUARD-ARM] Skipped MatrixSourceFromPacker Reason=ReadOnlyProducerTrace_NoUploadMutation");

                return true;
            }

            KAI_Log("[HW-MATRIX-SOURCE-SKIP] Reason=BadOrUnreadableBase MatrixSource=%p ProducerBase=%p",
                reinterpret_cast<void*>(matrixSourceBase),
                reinterpret_cast<void*>(gHwWatchProducerBase));
        }
        else if (stage == 4)
        {
            KAI_Log("[HW-MATRIX-SOURCE-HIT] RIP=%p Thread=%lu MatrixSource=%p ProducerBase=%p UpstreamBase=%p ScratchBase=%p",
                reinterpret_cast<void*>(ctx->Rip),
                static_cast<unsigned long>(GetCurrentThreadId()),
                reinterpret_cast<void*>(gHwWatchMatrixSourceBase),
                reinterpret_cast<void*>(gHwWatchProducerBase),
                reinterpret_cast<void*>(gHwWatchUpstreamBase),
                const_cast<void*>(gCaptures[0].srcData));

            LogCodeWindow("HW-MATRIX-SOURCE-CODE-WINDOW", static_cast<uintptr_t>(ctx->Rip));
            LogXmmFloat4("HW-MATRIX-SOURCE-XMM", 0, ctx->Xmm0);
            LogXmmFloat4("HW-MATRIX-SOURCE-XMM", 1, ctx->Xmm1);
            LogXmmFloat4("HW-MATRIX-SOURCE-XMM", 2, ctx->Xmm2);
            LogXmmFloat4("HW-MATRIX-SOURCE-XMM", 3, ctx->Xmm3);
            LogXmmFloat4("HW-MATRIX-SOURCE-XMM", 4, ctx->Xmm4);
            LogXmmFloat4("HW-MATRIX-SOURCE-XMM", 5, ctx->Xmm5);
            LogXmmFloat4("HW-MATRIX-SOURCE-XMM", 6, ctx->Xmm6);
            LogXmmFloat4("HW-MATRIX-SOURCE-XMM", 7, ctx->Xmm7);
            LogProducerFloatWindow("MATRIX_SOURCE", gHwWatchMatrixSourceBase);
            LogProducerStackCandidates(ctx);
        }

        ctx->Dr0 = 0;
        ctx->Dr1 = 0;
        ctx->Dr2 = 0;
        ctx->Dr3 = 0;
        ctx->Dr6 = 0;
        ctx->Dr7 = 0;
        InterlockedExchange(&gHwWatchStage, 0);
        InterlockedExchange(&gHwWatchInstalled, 0);
        InterlockedExchange(&gHwWatchDone, 1);
        return true;
    }

    LONG CALLBACK SourceGuardVeh(EXCEPTION_POINTERS* exceptionInfo)
    {
        if (HandleCpuCameraReturnBreakpoint(exceptionInfo))
            return EXCEPTION_CONTINUE_EXECUTION;

        if (HandleCpuCameraCallsiteBreakpoint(exceptionInfo))
            return EXCEPTION_CONTINUE_EXECUTION;

        if (exceptionInfo &&
            exceptionInfo->ExceptionRecord &&
            exceptionInfo->ExceptionRecord->ExceptionCode == EXCEPTION_SINGLE_STEP &&
            HandleHardwareWriteWatch(exceptionInfo))
        {
            return EXCEPTION_CONTINUE_EXECUTION;
        }

        if (!exceptionInfo ||
            !exceptionInfo->ExceptionRecord ||
            !exceptionInfo->ContextRecord ||
            exceptionInfo->ExceptionRecord->ExceptionCode != STATUS_GUARD_PAGE_VIOLATION ||
            InterlockedCompareExchange(&gSourceGuardArmed, 1, 1) != 1)
        {
            return EXCEPTION_CONTINUE_SEARCH;
        }

        EXCEPTION_RECORD* record = exceptionInfo->ExceptionRecord;
        CONTEXT* ctx = exceptionInfo->ContextRecord;
        const ULONG_PTR accessType = record->NumberParameters > 0 ? record->ExceptionInformation[0] : 0;
        const uintptr_t faultAddress = record->NumberParameters > 1 ? static_cast<uintptr_t>(record->ExceptionInformation[1]) : 0;
        const bool inSelectedBlock =
            faultAddress >= gSourceGuardTargetStart &&
            faultAddress < gSourceGuardTargetEnd;
        const uintptr_t relativeOffset =
            faultAddress >= gSourceGuardTargetStart ? faultAddress - gSourceGuardTargetStart : 0;
        const bool isWrite = accessType == 1;

        InterlockedExchange(&gSourceGuardArmed, 0);
        RestoreSourceGuardPage();

        uint8_t codeBytes[16]{};
        const bool haveCodeBytes = SafeReadBytes(reinterpret_cast<void*>(ctx->Rip), codeBytes, sizeof(codeBytes));

        if (!isWrite)
        {
            const LONG ignored = InterlockedIncrement(&gSourceGuardIgnoredReads);
            KAI_Log("[SOURCE-GUARD-IGNORED] Access=%s(%llu) Count=%ld/%ld InSelectedBlock=%s Fault=%p Offset=0x%llX RIP=%p Thread=%lu",
                GuardAccessName(accessType),
                static_cast<unsigned long long>(accessType),
                ignored,
                kMaxSourceGuardIgnoredReads,
                inSelectedBlock ? "YES" : "NO",
                reinterpret_cast<void*>(faultAddress),
                static_cast<unsigned long long>(relativeOffset),
                reinterpret_cast<void*>(ctx->Rip),
                static_cast<unsigned long>(GetCurrentThreadId()));

            if (ignored < kMaxSourceGuardIgnoredReads &&
                InterlockedCompareExchange(&gSourceGuardDone, 0, 0) == 0)
            {
                InterlockedExchange(&gSourceGuardNeedsRearm, 1);
            }
            else
            {
                InterlockedExchange(&gSourceGuardDone, 1);
                KAI_Log("[SOURCE-GUARD-DONE] Stopped after ignored read limit. No writer was caught.");
            }

            return EXCEPTION_CONTINUE_EXECUTION;
        }

        InterlockedExchange(&gSourceGuardDone, 1);

        KAI_Log("[SOURCE-GUARD-HIT] Access=%s(%llu) InSelectedBlock=%s Fault=%p Offset=0x%llX Target=%p..%p RIP=%p Thread=%lu",
            GuardAccessName(accessType),
            static_cast<unsigned long long>(accessType),
            inSelectedBlock ? "YES" : "NO",
            reinterpret_cast<void*>(faultAddress),
            static_cast<unsigned long long>(relativeOffset),
            reinterpret_cast<void*>(gSourceGuardTargetStart),
            reinterpret_cast<void*>(gSourceGuardTargetEnd),
            reinterpret_cast<void*>(ctx->Rip),
            static_cast<unsigned long>(GetCurrentThreadId()));

        KAI_Log("[SOURCE-GUARD-REGS] RAX=%p RBX=%p RCX=%p RDX=%p RSI=%p RDI=%p R8=%p R9=%p R10=%p R11=%p",
            reinterpret_cast<void*>(ctx->Rax),
            reinterpret_cast<void*>(ctx->Rbx),
            reinterpret_cast<void*>(ctx->Rcx),
            reinterpret_cast<void*>(ctx->Rdx),
            reinterpret_cast<void*>(ctx->Rsi),
            reinterpret_cast<void*>(ctx->Rdi),
            reinterpret_cast<void*>(ctx->R8),
            reinterpret_cast<void*>(ctx->R9),
            reinterpret_cast<void*>(ctx->R10),
            reinterpret_cast<void*>(ctx->R11));

        KAI_Log("[SOURCE-GUARD-CODE] Read=%s RIP=%p Bytes=%02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X",
            haveCodeBytes ? "YES" : "NO",
            reinterpret_cast<void*>(ctx->Rip),
            codeBytes[0],
            codeBytes[1],
            codeBytes[2],
            codeBytes[3],
            codeBytes[4],
            codeBytes[5],
            codeBytes[6],
            codeBytes[7],
            codeBytes[8],
            codeBytes[9],
            codeBytes[10],
            codeBytes[11],
            codeBytes[12],
            codeBytes[13],
            codeBytes[14],
            codeBytes[15]);

        LogCallsite(reinterpret_cast<void*>(ctx->Rip));
        return EXCEPTION_CONTINUE_EXECUTION;
    }

    void ArmSourceGuardForAddress(const void* srcData, size_t targetSize, const char* reason)
    {
        if (!srcData ||
            targetSize == 0 ||
            InterlockedCompareExchange(&gSourceGuardDone, 0, 0) != 0 ||
            InterlockedCompareExchange(&gSourceGuardArmed, 0, 0) != 0)
        {
            return;
        }

        SYSTEM_INFO systemInfo{};
        GetSystemInfo(&systemInfo);
        if (systemInfo.dwPageSize)
            gPageSize = systemInfo.dwPageSize;

        const uintptr_t target = reinterpret_cast<uintptr_t>(srcData);
        const uintptr_t page = target & ~(static_cast<uintptr_t>(gPageSize) - 1);
        DWORD oldProtect = 0;

        if (!VirtualProtect(
            reinterpret_cast<void*>(page),
            gPageSize,
            PAGE_READWRITE | PAGE_GUARD,
            &oldProtect))
        {
            KAI_Log("[SOURCE-GUARD-ARM] Failed Target=%p Page=%p GLE=%lu",
                srcData,
                reinterpret_cast<void*>(page),
                GetLastError());
            return;
        }

        gSourceGuardPage = page;
        gSourceGuardTargetStart = target;
        gSourceGuardTargetSize = targetSize;
        gSourceGuardTargetEnd = target + targetSize;
        gSourceGuardOldProtect = oldProtect;
        InterlockedExchange(&gSourceGuardArmed, 1);
        InterlockedExchange(&gSourceGuardNeedsRearm, 0);

        KAI_Log("[SOURCE-GUARD-ARM] Reason=%s Page=%p Target=%p..%p Bytes=0x%llX Protect=0x%lX PageSize=%lu IgnoredReads=%ld/%ld",
            reason ? reason : "Unknown",
            reinterpret_cast<void*>(gSourceGuardPage),
            reinterpret_cast<void*>(gSourceGuardTargetStart),
            reinterpret_cast<void*>(gSourceGuardTargetEnd),
            static_cast<unsigned long long>(gSourceGuardTargetSize),
            static_cast<unsigned long>(gSourceGuardOldProtect),
            static_cast<unsigned long>(gPageSize),
            InterlockedCompareExchange(&gSourceGuardIgnoredReads, 0, 0),
            kMaxSourceGuardIgnoredReads);
    }

    void ArmStableSourceGuardForAddress(const void* srcData, const char* reason)
    {
        ArmSourceGuardForAddress(srcData, 0x00D0, reason);
    }

    void ArmStableSourceGuardFromCaptures()
    {
        if (gCaptureCount < kMaxCaptures)
            return;

        const void* srcData = gCaptures[0].srcData;
        if (!srcData)
        {
            KAI_Log("[SOURCE-GUARD-ARM] Skipped: selected capture has no srcData.");
            return;
        }

        for (int c = 1; c < kMaxCaptures; ++c)
        {
            if (gCaptures[c].srcData != srcData)
            {
                KAI_Log("[SOURCE-GUARD-ARM] Skipped: srcData changed across captures.");
                return;
            }
        }

        ArmStableSourceGuardForAddress(srcData, "AfterStableCaptures");
    }

    void RequestHwWriteWatchFromCaptures()
    {
        if (gCaptureCount < kMaxCaptures)
            return;

        const void* srcData = gCaptures[0].srcData;
        if (!srcData)
        {
            KAI_Log("[HW-WRITE-REQUEST] Skipped: selected capture has no srcData.");
            return;
        }

        for (int c = 1; c < kMaxCaptures; ++c)
        {
            if (gCaptures[c].srcData != srcData)
            {
                KAI_Log("[HW-WRITE-REQUEST] Skipped: srcData changed across captures.");
                return;
            }
        }

        gHwWatchBase = reinterpret_cast<uintptr_t>(srcData);
        gHwWatchUpstreamBase = 0;
        gHwWatchProducerBase = 0;
        gHwWatchMatrixSourceBase = 0;
        InterlockedExchange(&gHwProducerIgnoredHits, 0);
        gHwWatchThreadId = gCaptures[kMaxCaptures - 1].threadId;
        InterlockedExchange(&gHwWatchDone, 0);
        InterlockedExchange(&gHwWatchInstalled, 0);
        InterlockedExchange(&gHwWatchStage, 1);
        InterlockedExchange(&gHwWatchInstallRequested, 1);

        KAI_Log("[HW-WRITE-REQUEST] Stage=%s Base=%p InitialThread=%lu Watch0=%p Watch1=%p Watch2=%p Watch3=%p",
            HwWatchStageName(1),
            reinterpret_cast<void*>(gHwWatchBase),
            static_cast<unsigned long>(gHwWatchThreadId),
            reinterpret_cast<void*>(gHwWatchBase + kHwWatchOffsets[0]),
            reinterpret_cast<void*>(gHwWatchBase + kHwWatchOffsets[1]),
            reinterpret_cast<void*>(gHwWatchBase + kHwWatchOffsets[2]),
            reinterpret_cast<void*>(gHwWatchBase + kHwWatchOffsets[3]));
    }

    bool ScoreSixPlaneCandidate(const Capture& capture, UINT offset, PlaneScore& out)
    {
        float totalLen = 0.0f;
        float totalLenError = 0.0f;
        float maxAbsD = 0.0f;

        for (int i = 0; i < 6; ++i)
        {
            float p[4]{};
            if (!ReadFloat4(capture, offset + i * 16, p))
                return false;

            const float len = NormalLength(p);
            if (!IsFiniteFloat(len) || len < 0.25f || len > 4.0f)
                return false;

            const float absD = fabsf(p[3]);
            if (!IsFiniteFloat(absD) || absD > 1000000.0f)
                return false;

            totalLen += len;
            totalLenError += fabsf(len - 1.0f);
            maxAbsD = std::max(maxAbsD, absD);
        }

        out.offset = offset;
        out.avgNormalLen = totalLen / 6.0f;
        out.maxAbsD = maxAbsD;
        out.score = 1.0f / (1.0f + totalLenError);
        return true;
    }

    void LogPlaneScan(const Capture& capture, const char* label)
    {
        PlaneScore best[kTopPlaneRegions]{};
        int count = 0;

        for (UINT offset = 0; offset + 6 * 16 <= kCameraUploadSize; offset += 16)
        {
            PlaneScore score{};
            if (!ScoreSixPlaneCandidate(capture, offset, score))
                continue;

            int insertAt = count;
            for (int i = 0; i < count; ++i)
            {
                if (score.score > best[i].score)
                {
                    insertAt = i;
                    break;
                }
            }

            if (insertAt >= kTopPlaneRegions)
                continue;

            if (count < kTopPlaneRegions)
                ++count;

            for (int i = count - 1; i > insertAt; --i)
                best[i] = best[i - 1];

            best[insertAt] = score;
        }

        KAI_Log("[PLANE-SCAN] %s top six-float4 candidates=%d", label, count);
        for (int i = 0; i < count; ++i)
        {
            float p0[4]{};
            ReadFloat4(capture, best[i].offset, p0);
            KAI_Log("[PLANE-SCAN] rank=%02d offset=0x%04X score=%.4f avgN=%.4f maxAbsD=%.2f first=(%.6f %.6f %.6f %.6f)",
                i + 1,
                best[i].offset,
                best[i].score,
                best[i].avgNormalLen,
                best[i].maxAbsD,
                p0[0],
                p0[1],
                p0[2],
                p0[3]);
        }
    }

    bool ScorePlaneArrayAcrossCaptures(UINT offset, PlaneArrayYawScore& out)
    {
        if (gCaptureCount < kMaxCaptures)
            return false;

        PlaneScore perCapture[kMaxCaptures]{};
        for (int c = 0; c < kMaxCaptures; ++c)
        {
            if (!ScoreSixPlaneCandidate(gCaptures[c], offset, perCapture[c]))
                return false;
        }

        float totalNormalDelta = 0.0f;
        float totalDistanceDelta = 0.0f;
        float totalNormalLen = 0.0f;
        float maxAbsD = 0.0f;

        for (int plane = 0; plane < 6; ++plane)
        {
            float previousN[3]{};
            float previousD = 0.0f;

            for (int c = 0; c < kMaxCaptures; ++c)
            {
                float p[4]{};
                if (!ReadFloat4(gCaptures[c], offset + plane * 16, p))
                    return false;

                const float len = NormalLength(p);
                if (!IsFiniteFloat(len) || len < 0.25f || len > 4.0f)
                    return false;

                const float n[3] = { p[0] / len, p[1] / len, p[2] / len };
                totalNormalLen += len;
                maxAbsD = std::max(maxAbsD, fabsf(p[3]));

                if (c > 0)
                {
                    const float dx = n[0] - previousN[0];
                    const float dy = n[1] - previousN[1];
                    const float dz = n[2] - previousN[2];
                    totalNormalDelta += sqrtf(dx * dx + dy * dy + dz * dz);
                    totalDistanceDelta += fabsf(p[3] - previousD);
                }

                previousN[0] = n[0];
                previousN[1] = n[1];
                previousN[2] = n[2];
                previousD = p[3];
            }
        }

        if (totalNormalDelta <= 0.001f)
            return false;

        out.offset = offset;
        out.normalDelta = totalNormalDelta;
        out.distanceDelta = totalDistanceDelta;
        out.avgNormalLen = totalNormalLen / static_cast<float>(kMaxCaptures * 6);
        out.maxAbsD = maxAbsD;
        out.score = totalNormalDelta;
        return true;
    }

    void AnalyzeFrustumPlaneArrays()
    {
        if (gCaptureCount < kMaxCaptures)
            return;

        PlaneArrayYawScore best[kTopFrustumArrayRegions]{};
        int count = 0;

        for (UINT offset = 0; offset + 6 * 16 <= kCameraUploadSize; offset += 16)
        {
            PlaneArrayYawScore score{};
            if (!ScorePlaneArrayAcrossCaptures(offset, score))
                continue;

            int insertAt = count;
            for (int i = 0; i < count; ++i)
            {
                if (score.score > best[i].score)
                {
                    insertAt = i;
                    break;
                }
            }

            if (insertAt >= kTopFrustumArrayRegions)
                continue;

            if (count < kTopFrustumArrayRegions)
                ++count;

            for (int i = count - 1; i > insertAt; --i)
                best[i] = best[i - 1];

            best[insertAt] = score;
        }

        KAI_Log("[FRUSTUM-RANK] Six-plane arrays across four yaw captures=%d", count);
        for (int i = 0; i < count; ++i)
        {
            float c1[4]{};
            float c2[4]{};
            float c3[4]{};
            float c4[4]{};
            ReadFloat4(gCaptures[0], best[i].offset, c1);
            ReadFloat4(gCaptures[1], best[i].offset, c2);
            ReadFloat4(gCaptures[2], best[i].offset, c3);
            ReadFloat4(gCaptures[3], best[i].offset, c4);

            KAI_Log("[FRUSTUM-RANK] rank=%02d offset=0x%04X normalDelta=%.6f distanceDelta=%.2f avgN=%.4f maxAbsD=%.2f p0c1=(%.5f %.5f %.5f %.5f) p0c2=(%.5f %.5f %.5f %.5f) p0c3=(%.5f %.5f %.5f %.5f) p0c4=(%.5f %.5f %.5f %.5f)",
                i + 1,
                best[i].offset,
                best[i].normalDelta,
                best[i].distanceDelta,
                best[i].avgNormalLen,
                best[i].maxAbsD,
                c1[0],
                c1[1],
                c1[2],
                c1[3],
                c2[0],
                c2[1],
                c2[2],
                c2[3],
                c3[0],
                c3[1],
                c3[2],
                c3[3],
                c4[0],
                c4[1],
                c4[2],
                c4[3]);
        }
    }

    void LogFocusedFrustumDetails()
    {
        if (gCaptureCount < kMaxCaptures)
            return;

        const UINT offsets[] = { 0x0000, 0x0010 };
        for (UINT offset : offsets)
        {
            PlaneArrayYawScore score{};
            const bool valid = ScorePlaneArrayAcrossCaptures(offset, score);
            KAI_Log("[FRUSTUM-DETAIL] Offset=0x%04X Valid=%s NormalDelta=%.6f DistanceDelta=%.2f AvgN=%.4f MaxAbsD=%.2f",
                offset,
                valid ? "YES" : "NO",
                score.normalDelta,
                score.distanceDelta,
                score.avgNormalLen,
                score.maxAbsD);

            for (int c = 0; c < kMaxCaptures; ++c)
            {
                for (int plane = 0; plane < 6; ++plane)
                {
                    float p[4]{};
                    if (!ReadFloat4(gCaptures[c], offset + plane * 16, p))
                    {
                        KAI_Log("[FRUSTUM-DETAIL] Offset=0x%04X Capture=%d Plane=%d invalid-float4",
                            offset,
                            c + 1,
                            plane);
                        continue;
                    }

                    const float len = NormalLength(p);
                    float nx = 0.0f;
                    float ny = 0.0f;
                    float nz = 0.0f;
                    if (IsFiniteFloat(len) && len > 0.00001f)
                    {
                        nx = p[0] / len;
                        ny = p[1] / len;
                        nz = p[2] / len;
                    }

                    KAI_Log("[FRUSTUM-DETAIL] Offset=0x%04X Capture=%d Plane=%d Raw=(%.6f %.6f %.6f %.6f) N=(%.6f %.6f %.6f) Len=%.6f D=%.2f",
                        offset,
                        c + 1,
                        plane,
                        p[0],
                        p[1],
                        p[2],
                        p[3],
                        nx,
                        ny,
                        nz,
                        len,
                        p[3]);
                }
            }
        }
    }

    bool ReadNormalizedFloat4(const Capture& capture, UINT offset, float raw[4], float normal[3], float& len)
    {
        if (!ReadFloat4(capture, offset, raw))
            return false;

        len = NormalLength(raw);
        if (!IsFiniteFloat(len) || len <= 0.00001f)
            return false;

        normal[0] = raw[0] / len;
        normal[1] = raw[1] / len;
        normal[2] = raw[2] / len;
        return IsFiniteFloat(normal[0]) && IsFiniteFloat(normal[1]) && IsFiniteFloat(normal[2]);
    }

    float Dot3(const float a[3], const float b[3])
    {
        return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    }

    void LogPackedBlockRelation(const char* label, UINT lhsOffset, UINT rhsOffset, bool opposite)
    {
        float minDot = 2.0f;
        float maxAbsDistanceDelta = 0.0f;
        float avgLhsLen = 0.0f;
        float avgRhsLen = 0.0f;
        bool valid = true;

        for (int c = 0; c < kMaxCaptures; ++c)
        {
            float lhs[4]{};
            float rhs[4]{};
            float lhsN[3]{};
            float rhsN[3]{};
            float lhsLen = 0.0f;
            float rhsLen = 0.0f;

            if (!ReadNormalizedFloat4(gCaptures[c], lhsOffset, lhs, lhsN, lhsLen) ||
                !ReadNormalizedFloat4(gCaptures[c], rhsOffset, rhs, rhsN, rhsLen))
            {
                valid = false;
                break;
            }

            float dot = Dot3(lhsN, rhsN);
            if (opposite)
                dot = -dot;

            minDot = std::min(minDot, dot);
            maxAbsDistanceDelta = std::max(maxAbsDistanceDelta, fabsf(lhs[3] - (opposite ? -rhs[3] : rhs[3])));
            avgLhsLen += lhsLen;
            avgRhsLen += rhsLen;
        }

        if (valid)
        {
            avgLhsLen /= static_cast<float>(kMaxCaptures);
            avgRhsLen /= static_cast<float>(kMaxCaptures);
        }

        KAI_Log("[FRUSTUM-BLOCK] Relation=%s LHS=0x%04X RHS=%s0x%04X Valid=%s MinDot=%.6f MaxAbsDDelta=%.2f AvgLen=(%.6f %.6f)",
            label,
            lhsOffset,
            opposite ? "-" : "",
            rhsOffset,
            valid ? "YES" : "NO",
            valid ? minDot : 0.0f,
            valid ? maxAbsDistanceDelta : 0.0f,
            valid ? avgLhsLen : 0.0f,
            valid ? avgRhsLen : 0.0f);
    }

    void LogUploadSourceSummary()
    {
        if (gCaptureCount < kMaxCaptures)
            return;

        bool sameResource = true;
        bool sameSrcData = true;
        bool sameReturn = true;
        for (int c = 1; c < kMaxCaptures; ++c)
        {
            sameResource = sameResource && (gCaptures[c].resource == gCaptures[0].resource);
            sameSrcData = sameSrcData && (gCaptures[c].srcData == gCaptures[0].srcData);
            sameReturn = sameReturn && (gCaptures[c].returnAddress == gCaptures[0].returnAddress);
        }

        KAI_Log("[UPLOAD-SOURCE] SameResource=%s SameSrcData=%s SameReturn=%s",
            sameResource ? "YES" : "NO",
            sameSrcData ? "YES" : "NO",
            sameReturn ? "YES" : "NO");

        for (int c = 0; c < kMaxCaptures; ++c)
        {
            KAI_Log("[UPLOAD-SOURCE] Capture=%d Resource=%p SrcData=%p RowPitch=%u DepthPitch=%u Samples=%d Score=%.6f ChangedFloat4s=%u Source=%s Return=%p",
                c + 1,
                gCaptures[c].resource,
                gCaptures[c].srcData,
                gCaptures[c].srcRowPitch,
                gCaptures[c].srcDepthPitch,
                gCaptures[c].sourceSamples,
                gCaptures[c].candidateScore,
                gCaptures[c].changedFloat4s,
                gCaptures[c].source,
                gCaptures[c].returnAddress);
        }
    }

    bool ReconstructCpuSourceMatrixFromUpload(const Capture& capture, float outRows[4][4])
    {
        if (!outRows)
            return false;

        float dstRows[4][4]{};
        for (int row = 0; row < 4; ++row)
        {
            if (!ReadFloat4(capture, 0x0040 + static_cast<UINT>(row * 0x10), dstRows[row]))
                return false;
        }

        if (fabsf(dstRows[3][0]) > 0.01f ||
            fabsf(dstRows[3][1]) > 0.01f ||
            fabsf(dstRows[3][2]) > 0.01f ||
            fabsf(dstRows[3][3] - 1.0f) > 0.01f)
        {
            return false;
        }

        outRows[0][0] = dstRows[0][0];
        outRows[0][1] = dstRows[1][0];
        outRows[0][2] = dstRows[2][0];
        outRows[0][3] = 0.0f;

        outRows[1][0] = dstRows[0][1];
        outRows[1][1] = dstRows[1][1];
        outRows[1][2] = dstRows[2][1];
        outRows[1][3] = 0.0f;

        outRows[2][0] = dstRows[0][2];
        outRows[2][1] = dstRows[1][2];
        outRows[2][2] = dstRows[2][2];
        outRows[2][3] = 0.0f;

        outRows[3][0] = dstRows[0][3];
        outRows[3][1] = dstRows[1][3];
        outRows[3][2] = dstRows[2][3];
        outRows[3][3] = 1.0f;

        return true;
    }

    bool IsReadableWritablePrivateRegion(const MEMORY_BASIC_INFORMATION& mbi)
    {
        if (mbi.State != MEM_COMMIT || mbi.Type != MEM_PRIVATE)
            return false;

        if ((mbi.Protect & PAGE_GUARD) || (mbi.Protect & PAGE_NOACCESS))
            return false;

        const DWORD protect = mbi.Protect & 0xFF;
        return protect == PAGE_READWRITE ||
            protect == PAGE_WRITECOPY ||
            protect == PAGE_EXECUTE_READWRITE ||
            protect == PAGE_EXECUTE_WRITECOPY;
    }

    bool ScoreCpuSourceMatrixCandidate(
        const float candidateRows[4][4],
        const float patternRows[4][4],
        float& outScore,
        float& outMaxBasisError,
        float& outTranslationError)
    {
        outScore = 0.0f;
        outMaxBasisError = 0.0f;
        outTranslationError = 0.0f;

        for (int r = 0; r < 4; ++r)
        {
            for (int c = 0; c < 4; ++c)
            {
                if (!IsFiniteFloat(candidateRows[r][c]))
                    return false;
            }
        }

        if (fabsf(candidateRows[0][3]) > 0.02f ||
            fabsf(candidateRows[1][3]) > 0.02f ||
            fabsf(candidateRows[2][3]) > 0.02f ||
            fabsf(candidateRows[3][3] - 1.0f) > 0.02f)
        {
            return false;
        }

        const float len0 = NormalLength(candidateRows[0]);
        const float len1 = NormalLength(candidateRows[1]);
        const float len2 = NormalLength(candidateRows[2]);
        if (len0 < 0.80f || len0 > 1.20f ||
            len1 < 0.80f || len1 > 1.20f ||
            len2 < 0.80f || len2 > 1.20f)
        {
            return false;
        }

        float basisError = 0.0f;
        for (int r = 0; r < 3; ++r)
        {
            for (int c = 0; c < 3; ++c)
            {
                const float err = fabsf(candidateRows[r][c] - patternRows[r][c]);
                basisError += err;
                outMaxBasisError = std::max(outMaxBasisError, err);
            }
        }

        const float dx = candidateRows[3][0] - patternRows[3][0];
        const float dy = candidateRows[3][1] - patternRows[3][1];
        const float dz = candidateRows[3][2] - patternRows[3][2];
        outTranslationError = sqrtf(dx * dx + dy * dy + dz * dz);

        if (outMaxBasisError > 0.12f || outTranslationError > 350.0f)
            return false;

        outScore = basisError + outTranslationError * 0.002f;
        return IsFiniteFloat(outScore);
    }

    void InsertCpuSourceScanMatch(
        uintptr_t address,
        uintptr_t regionBase,
        size_t regionSize,
        DWORD protect,
        int captureIndex,
        float score,
        float maxBasisError,
        float translationError,
        float rows[4][4],
        uintptr_t bestAddresses[kMaxCpuCameraSourceScanMatches],
        uintptr_t bestRegionBases[kMaxCpuCameraSourceScanMatches],
        size_t bestRegionSizes[kMaxCpuCameraSourceScanMatches],
        DWORD bestProtects[kMaxCpuCameraSourceScanMatches],
        int bestCaptureIndexes[kMaxCpuCameraSourceScanMatches],
        float bestScores[kMaxCpuCameraSourceScanMatches],
        float bestBasisErrors[kMaxCpuCameraSourceScanMatches],
        float bestTranslationErrors[kMaxCpuCameraSourceScanMatches],
        float bestRows[kMaxCpuCameraSourceScanMatches][4][4],
        int& bestCount)
    {
        for (int i = 0; i < bestCount; ++i)
        {
            if (bestAddresses[i] == address)
            {
                if (score >= bestScores[i])
                    return;
                bestCaptureIndexes[i] = captureIndex;
                bestScores[i] = score;
                bestBasisErrors[i] = maxBasisError;
                bestTranslationErrors[i] = translationError;
                memcpy(bestRows[i], rows, sizeof(float) * 16);
                return;
            }
        }

        int insertAt = bestCount;
        for (int i = 0; i < bestCount; ++i)
        {
            if (score < bestScores[i])
            {
                insertAt = i;
                break;
            }
        }

        if (insertAt >= kMaxCpuCameraSourceScanMatches)
            return;

        if (bestCount < kMaxCpuCameraSourceScanMatches)
            ++bestCount;

        for (int i = bestCount - 1; i > insertAt; --i)
        {
            bestAddresses[i] = bestAddresses[i - 1];
            bestRegionBases[i] = bestRegionBases[i - 1];
            bestRegionSizes[i] = bestRegionSizes[i - 1];
            bestProtects[i] = bestProtects[i - 1];
            bestCaptureIndexes[i] = bestCaptureIndexes[i - 1];
            bestScores[i] = bestScores[i - 1];
            bestBasisErrors[i] = bestBasisErrors[i - 1];
            bestTranslationErrors[i] = bestTranslationErrors[i - 1];
            memcpy(bestRows[i], bestRows[i - 1], sizeof(float) * 16);
        }

        bestAddresses[insertAt] = address;
        bestRegionBases[insertAt] = regionBase;
        bestRegionSizes[insertAt] = regionSize;
        bestProtects[insertAt] = protect;
        bestCaptureIndexes[insertAt] = captureIndex;
        bestScores[insertAt] = score;
        bestBasisErrors[insertAt] = maxBasisError;
        bestTranslationErrors[insertAt] = translationError;
        memcpy(bestRows[insertAt], rows, sizeof(float) * 16);
    }

    void ScanForCpuCameraSourceCandidates()
    {
        if (!kEnableCpuCameraSourceMemoryScan || gCaptureCount <= 0)
            return;

        float patterns[kMaxCaptures][4][4]{};
        bool validPattern[kMaxCaptures]{};
        int validPatternCount = 0;
        const int patternCaptureCount = std::min(gCaptureCount, kMaxCaptures);
        for (int c = 0; c < patternCaptureCount; ++c)
        {
            validPattern[c] = ReconstructCpuSourceMatrixFromUpload(gCaptures[c], patterns[c]);
            if (validPattern[c])
                ++validPatternCount;
        }

        if (validPatternCount <= 0)
        {
            KAI_Log("[CPU-CAMERA-SCAN] Skipped Reason=NoValidReconstructedSourceMatrix");
            return;
        }

        KAI_Log("[CPU-CAMERA-SCAN] Starting read-only private writable memory scan. Patterns=%d Range=%p..%p MaxBytes=0x%llX",
            validPatternCount,
            reinterpret_cast<void*>(kCpuCameraSourceScanMinAddress),
            reinterpret_cast<void*>(kCpuCameraSourceScanMaxAddress),
            static_cast<unsigned long long>(kCpuCameraSourceScanMaxBytes));

        LogMatrixRows("CPU-CAMERA-SCAN-PATTERN-LATEST", patterns[patternCaptureCount - 1]);

        uintptr_t bestAddresses[kMaxCpuCameraSourceScanMatches]{};
        uintptr_t bestRegionBases[kMaxCpuCameraSourceScanMatches]{};
        size_t bestRegionSizes[kMaxCpuCameraSourceScanMatches]{};
        DWORD bestProtects[kMaxCpuCameraSourceScanMatches]{};
        int bestCaptureIndexes[kMaxCpuCameraSourceScanMatches]{};
        float bestScores[kMaxCpuCameraSourceScanMatches]{};
        float bestBasisErrors[kMaxCpuCameraSourceScanMatches]{};
        float bestTranslationErrors[kMaxCpuCameraSourceScanMatches]{};
        float bestRows[kMaxCpuCameraSourceScanMatches][4][4]{};
        int bestCount = 0;

        uint8_t chunk[kCpuCameraSourceScanChunkSize]{};
        size_t scannedBytes = 0;
        size_t scannedRegions = 0;
        size_t scannedChunks = 0;
        const uintptr_t scannerStackAddress = reinterpret_cast<uintptr_t>(&scannedBytes);
        uintptr_t cursor = kCpuCameraSourceScanMinAddress;
        while (cursor < kCpuCameraSourceScanMaxAddress &&
            scannedBytes < kCpuCameraSourceScanMaxBytes)
        {
            MEMORY_BASIC_INFORMATION mbi{};
            if (!VirtualQuery(reinterpret_cast<void*>(cursor), &mbi, sizeof(mbi)))
            {
                cursor += gPageSize;
                continue;
            }

            const uintptr_t regionBase = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
            const uintptr_t regionEnd = regionBase + mbi.RegionSize;
            cursor = regionEnd > cursor ? regionEnd : cursor + gPageSize;

            if (!IsReadableWritablePrivateRegion(mbi))
                continue;

            if (scannerStackAddress >= regionBase && scannerStackAddress < regionEnd)
                continue;

            const uintptr_t scanStart = std::max(regionBase, kCpuCameraSourceScanMinAddress);
            const uintptr_t scanEnd = std::min(regionEnd, kCpuCameraSourceScanMaxAddress);
            if (scanEnd <= scanStart + sizeof(float) * 16)
                continue;

            ++scannedRegions;
            for (uintptr_t chunkStart = scanStart;
                chunkStart + sizeof(float) * 16 <= scanEnd &&
                scannedBytes < kCpuCameraSourceScanMaxBytes;
                chunkStart += kCpuCameraSourceScanChunkSize - sizeof(float) * 16)
            {
                const size_t chunkSize = std::min<size_t>(
                    kCpuCameraSourceScanChunkSize,
                    static_cast<size_t>(scanEnd - chunkStart));

                if (!SafeReadBytes(reinterpret_cast<void*>(chunkStart), chunk, chunkSize))
                    continue;

                ++scannedChunks;
                scannedBytes += chunkSize;
                for (size_t offset = 0; offset + sizeof(float) * 16 <= chunkSize; offset += 0x10)
                {
                    float candidateRows[4][4]{};
                    memcpy(candidateRows, chunk + offset, sizeof(candidateRows));

                    for (int c = 0; c < patternCaptureCount; ++c)
                    {
                        if (!validPattern[c])
                            continue;

                        float score = 0.0f;
                        float maxBasisError = 0.0f;
                        float translationError = 0.0f;
                        if (!ScoreCpuSourceMatrixCandidate(
                            candidateRows,
                            patterns[c],
                            score,
                            maxBasisError,
                            translationError))
                        {
                            continue;
                        }

                        InsertCpuSourceScanMatch(
                            chunkStart + offset,
                            regionBase,
                            mbi.RegionSize,
                            mbi.Protect,
                            c + 1,
                            score,
                            maxBasisError,
                            translationError,
                            candidateRows,
                            bestAddresses,
                            bestRegionBases,
                            bestRegionSizes,
                            bestProtects,
                            bestCaptureIndexes,
                            bestScores,
                            bestBasisErrors,
                            bestTranslationErrors,
                            bestRows,
                            bestCount);
                    }
                }
            }
        }

        KAI_Log("[CPU-CAMERA-SCAN] Complete Regions=%zu Chunks=%zu Bytes=0x%llX Matches=%d",
            scannedRegions,
            scannedChunks,
            static_cast<unsigned long long>(scannedBytes),
            bestCount);

        for (int i = 0; i < bestCount; ++i)
        {
            const bool isUploadScratch =
                reinterpret_cast<uintptr_t>(gCaptures[patternCaptureCount - 1].srcData) <= bestAddresses[i] &&
                bestAddresses[i] < reinterpret_cast<uintptr_t>(gCaptures[patternCaptureCount - 1].srcData) + kCameraUploadSize;

            KAI_Log("[CPU-CAMERA-SCAN] rank=%02d Address=%p CapturePattern=%d Score=%.6f MaxBasisErr=%.6f TranslationErr=%.3f Region=%p Size=0x%llX Protect=0x%lX UploadScratch=%s",
                i + 1,
                reinterpret_cast<void*>(bestAddresses[i]),
                bestCaptureIndexes[i],
                bestScores[i],
                bestBasisErrors[i],
                bestTranslationErrors[i],
                reinterpret_cast<void*>(bestRegionBases[i]),
                static_cast<unsigned long long>(bestRegionSizes[i]),
                static_cast<unsigned long>(bestProtects[i]),
                isUploadScratch ? "YES" : "NO");
            LogMatrixRows("CPU-CAMERA-SCAN-MATCH", bestRows[i]);
        }
    }

    float NormalizedFloat4Delta(const float a[4], const float b[4])
    {
        if (!a || !b)
            return 1.0e30f;

        float score = 0.0f;
        for (int i = 0; i < 4; ++i)
        {
            if (!IsFiniteFloat(a[i]) || !IsFiniteFloat(b[i]))
                return 1.0e30f;
            score += fabsf(a[i] - b[i]) / (1.0f + fabsf(b[i]));
        }
        return score;
    }

    void ScanForPackedFrustumRowCopies(
        uintptr_t ownerBase,
        uintptr_t scanMin,
        uintptr_t scanMax,
        const void* uploadScratch)
    {
        if (!ownerBase || scanMax <= scanMin)
            return;

        uint8_t ownerBytes[kCpuD0SourceOwnerReadSize]{};
        bool ownerValid = false;
        EnterCriticalSection(&gCpuD0Lock);
        if (gLatestCpuD0Block.ownerValid)
        {
            memcpy(ownerBytes, gLatestCpuD0Block.ownerBytes, sizeof(ownerBytes));
            ownerValid = true;
        }
        LeaveCriticalSection(&gCpuD0Lock);

        if (!ownerValid)
        {
            KAI_Log("[FRUSTUM-ROW-CENSUS] Skipped Reason=NoOwnerSnapshot");
            return;
        }

        static constexpr UINT kFrustumRows[] = { 0x090, 0x0A0, 0x0B0, 0x0C0 };
        float targetRows[4][4]{};
        for (int i = 0; i < 4; ++i)
        {
            const size_t ownerOffset = static_cast<size_t>(kPackedKind2OwnerOffset) + kFrustumRows[i];
            if (ownerOffset + sizeof(float) * 4 > sizeof(ownerBytes))
            {
                KAI_Log("[FRUSTUM-ROW-CENSUS] Skipped Reason=TargetOutOfOwnerSnapshot Row=0x%03X OwnerOffset=0x%llX",
                    kFrustumRows[i],
                    static_cast<unsigned long long>(ownerOffset));
                return;
            }

            memcpy(targetRows[i], ownerBytes + ownerOffset, sizeof(targetRows[i]));
            if (!IsFiniteFloat(targetRows[i][0]) || !IsFiniteFloat(targetRows[i][1]) ||
                !IsFiniteFloat(targetRows[i][2]) || !IsFiniteFloat(targetRows[i][3]))
            {
                KAI_Log("[FRUSTUM-ROW-CENSUS] Skipped Reason=NonFiniteTarget Row=0x%03X",
                    kFrustumRows[i]);
                return;
            }
        }

        struct Match
        {
            uintptr_t address = 0;
            uintptr_t regionBase = 0;
            size_t regionSize = 0;
            DWORD protect = 0;
            float rowScore = 1.0e30f;
            float quartetScore = 1.0e30f;
            int finiteRows = 0;
        };

        static constexpr int kMaxMatches = 16;
        Match best[kMaxMatches]{};
        int bestCount = 0;
        uint8_t chunk[kCpuCameraSourceScanChunkSize]{};
        size_t scannedBytes = 0;
        size_t scannedRegions = 0;
        size_t scannedChunks = 0;
        const uintptr_t scannerStackAddress = reinterpret_cast<uintptr_t>(&scannedBytes);
        const uintptr_t uploadBase = reinterpret_cast<uintptr_t>(uploadScratch);

        KAI_Log("[FRUSTUM-ROW-CENSUS] Starting read-only scan Owner=%p TargetOwnerRows=0x%03X,0x%03X,0x%03X,0x%03X Row0=(%.6f %.6f %.6f %.6f) Range=%p..%p MaxBytes=0x%llX",
            reinterpret_cast<void*>(ownerBase),
            kFrustumRows[0], kFrustumRows[1], kFrustumRows[2], kFrustumRows[3],
            targetRows[0][0], targetRows[0][1], targetRows[0][2], targetRows[0][3],
            reinterpret_cast<void*>(scanMin),
            reinterpret_cast<void*>(scanMax),
            static_cast<unsigned long long>(kPackedPivotSourceCensusMaxBytes));

        uintptr_t cursor = scanMin;
        while (cursor < scanMax && scannedBytes < kPackedPivotSourceCensusMaxBytes)
        {
            MEMORY_BASIC_INFORMATION mbi{};
            if (!VirtualQuery(reinterpret_cast<void*>(cursor), &mbi, sizeof(mbi)))
            {
                cursor += gPageSize;
                continue;
            }

            const uintptr_t regionBase = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
            const uintptr_t regionEnd = regionBase <= UINTPTR_MAX - mbi.RegionSize
                ? regionBase + mbi.RegionSize
                : UINTPTR_MAX;
            cursor = regionEnd > cursor ? regionEnd : cursor + gPageSize;

            if (!IsReadableWritablePrivateRegion(mbi))
                continue;
            if (scannerStackAddress >= regionBase && scannerStackAddress < regionEnd)
                continue;

            const uintptr_t regionScanStart = std::max(regionBase, scanMin);
            const uintptr_t regionScanEnd = std::min(regionEnd, scanMax);
            if (regionScanEnd <= regionScanStart + sizeof(float) * 4)
                continue;

            ++scannedRegions;
            for (uintptr_t chunkStart = regionScanStart;
                chunkStart + sizeof(float) * 4 <= regionScanEnd &&
                scannedBytes < kPackedPivotSourceCensusMaxBytes;)
            {
                const size_t chunkSize = std::min<size_t>(
                    kCpuCameraSourceScanChunkSize,
                    static_cast<size_t>(regionScanEnd - chunkStart));
                if (chunkSize < sizeof(float) * 4)
                    break;

                if (SafeReadBytes(reinterpret_cast<void*>(chunkStart), chunk, chunkSize))
                {
                    ++scannedChunks;
                    scannedBytes += chunkSize;
                    for (size_t offset = 0; offset + sizeof(float) * 4 <= chunkSize; offset += 0x10)
                    {
                        float candidateRow[4]{};
                        memcpy(candidateRow, chunk + offset, sizeof(candidateRow));
                        const float rowScore = NormalizedFloat4Delta(candidateRow, targetRows[0]);
                        if (!IsFiniteFloat(rowScore) || rowScore > 0.025f)
                            continue;

                        float quartetScore = rowScore;
                        int finiteRows = 1;
                        for (int rowIndex = 1; rowIndex < 4; ++rowIndex)
                        {
                            const size_t rowOffset = offset + static_cast<size_t>(rowIndex) * 0x10;
                            if (rowOffset + sizeof(float) * 4 > chunkSize)
                                break;
                            float nextRow[4]{};
                            memcpy(nextRow, chunk + rowOffset, sizeof(nextRow));
                            const float rowDelta = NormalizedFloat4Delta(nextRow, targetRows[rowIndex]);
                            if (!IsFiniteFloat(rowDelta))
                                break;
                            quartetScore += rowDelta;
                            ++finiteRows;
                        }

                        Match match{};
                        match.address = chunkStart + offset;
                        match.regionBase = regionBase;
                        match.regionSize = mbi.RegionSize;
                        match.protect = mbi.Protect;
                        match.rowScore = rowScore;
                        match.quartetScore = quartetScore;
                        match.finiteRows = finiteRows;

                        int insertAt = bestCount;
                        for (int i = 0; i < bestCount; ++i)
                        {
                            if (match.quartetScore < best[i].quartetScore)
                            {
                                insertAt = i;
                                break;
                            }
                        }
                        if (insertAt >= kMaxMatches)
                            continue;
                        if (bestCount < kMaxMatches)
                            ++bestCount;
                        for (int i = bestCount - 1; i > insertAt; --i)
                            best[i] = best[i - 1];
                        best[insertAt] = match;
                    }
                }

                const uintptr_t next = chunkStart + chunkSize;
                if (next <= chunkStart)
                    break;
                chunkStart = next;
            }
        }

        KAI_Log("[FRUSTUM-ROW-CENSUS] Complete Regions=%zu Chunks=%zu Bytes=0x%llX Matches=%d",
            scannedRegions,
            scannedChunks,
            static_cast<unsigned long long>(scannedBytes),
            bestCount);

        for (int i = 0; i < bestCount; ++i)
        {
            const bool inPackedOwner =
                best[i].address >= ownerBase &&
                best[i].address < ownerBase + kCpuD0SourceOwnerReadSize;
            const bool inUploadScratch =
                uploadBase &&
                best[i].address >= uploadBase &&
                best[i].address < uploadBase + kCameraUploadSize;

            KAI_Log("[FRUSTUM-ROW-CENSUS] rank=%02d Address=%p RowScore=%.6f QuartetScore=%.6f FiniteRows=%d Region=%p Size=0x%llX Protect=0x%lX PackedOwner=%s OwnerOffset=%+lld UploadScratch=%s",
                i + 1,
                reinterpret_cast<void*>(best[i].address),
                best[i].rowScore,
                best[i].quartetScore,
                best[i].finiteRows,
                reinterpret_cast<void*>(best[i].regionBase),
                static_cast<unsigned long long>(best[i].regionSize),
                static_cast<unsigned long>(best[i].protect),
                inPackedOwner ? "YES" : "NO",
                inPackedOwner ? static_cast<long long>(best[i].address - ownerBase) : -1,
                inUploadScratch ? "YES" : "NO");

            for (int rel = -0x20; rel <= 0x60; rel += 0x10)
            {
                if (rel < 0 && best[i].address < static_cast<uintptr_t>(-rel))
                    continue;

                const uintptr_t rowAddress = rel < 0
                    ? best[i].address - static_cast<uintptr_t>(-rel)
                    : best[i].address + static_cast<uintptr_t>(rel);
                float row[4]{};
                if (!ReadFloat4At(rowAddress, row))
                    continue;

                KAI_Log("[FRUSTUM-ROW-CONTEXT] rank=%02d Rel=%+d Address=%p Row=(%.6f %.6f %.6f %.6f)",
                    i + 1,
                    rel,
                    reinterpret_cast<void*>(rowAddress),
                    row[0], row[1], row[2], row[3]);
            }
        }
    }

    void ScanForPackedPivotSourceCandidates()
    {
        if (!kEnablePackedPivotSourceCensus)
            return;

        float pivot[3]{};
        if (!LoadPackedSimYawPivot(pivot))
        {
            KAI_Log("[PACKED-PIVOT-CENSUS] Skipped Reason=NoValidPackedKind2Pivot");
            return;
        }

        uintptr_t ownerBase = 0;
        const void* uploadScratch = nullptr;
        EnterCriticalSection(&gCpuD0Lock);
        if (gLatestCpuD0Block.ownerValid)
            ownerBase = reinterpret_cast<uintptr_t>(gLatestCpuD0Block.ownerBase);
        LeaveCriticalSection(&gCpuD0Lock);
        if (gCaptureCount > 0)
            uploadScratch = gCaptures[gCaptureCount - 1].srcData;

        if (!ownerBase)
        {
            KAI_Log("[PACKED-PIVOT-CENSUS] Skipped Reason=NoValidPackedOwner Pivot=(%.6f %.6f %.6f)",
                pivot[0], pivot[1], pivot[2]);
            return;
        }

        constexpr uintptr_t kAddressRadius = 0x40000000ULL;
        const uintptr_t scanMin = ownerBase > kAddressRadius ? ownerBase - kAddressRadius : 0x10000;
        const uintptr_t scanMax = ownerBase <= UINTPTR_MAX - kAddressRadius
            ? ownerBase + kAddressRadius
            : UINTPTR_MAX;

        struct Match
        {
            uintptr_t address = 0;
            uintptr_t regionBase = 0;
            size_t regionSize = 0;
            DWORD protect = 0;
            float error = 0.0f;
        };

        Match best[kMaxPackedPivotSourceCensusMatches]{};
        int bestCount = 0;
        uint8_t chunk[kCpuCameraSourceScanChunkSize]{};
        size_t scannedBytes = 0;
        size_t scannedRegions = 0;
        size_t scannedChunks = 0;
        const uintptr_t scannerStackAddress = reinterpret_cast<uintptr_t>(&scannedBytes);

        KAI_Log("[PACKED-PIVOT-CENSUS] Starting read-only writable-private scan Pivot=(%.6f %.6f %.6f) Owner=%p Range=%p..%p MaxBytes=0x%llX Tolerance=%.3f",
            pivot[0], pivot[1], pivot[2],
            reinterpret_cast<void*>(ownerBase),
            reinterpret_cast<void*>(scanMin),
            reinterpret_cast<void*>(scanMax),
            static_cast<unsigned long long>(kPackedPivotSourceCensusMaxBytes),
            kPackedPivotSourceCensusTolerance);

        EnterCriticalSection(&gCpuD0Lock);
        ResetPackedPivotSourceProjectionCandidatesLocked();
        LeaveCriticalSection(&gCpuD0Lock);

        uintptr_t cursor = scanMin;
        while (cursor < scanMax && scannedBytes < kPackedPivotSourceCensusMaxBytes)
        {
            MEMORY_BASIC_INFORMATION mbi{};
            if (!VirtualQuery(reinterpret_cast<void*>(cursor), &mbi, sizeof(mbi)))
            {
                cursor += gPageSize;
                continue;
            }

            const uintptr_t regionBase = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
            const uintptr_t regionEnd = regionBase <= UINTPTR_MAX - mbi.RegionSize
                ? regionBase + mbi.RegionSize
                : UINTPTR_MAX;
            cursor = regionEnd > cursor ? regionEnd : cursor + gPageSize;

            if (!IsReadableWritablePrivateRegion(mbi))
                continue;
            if (scannerStackAddress >= regionBase && scannerStackAddress < regionEnd)
                continue;

            const uintptr_t regionScanStart = std::max(regionBase, scanMin);
            const uintptr_t regionScanEnd = std::min(regionEnd, scanMax);
            if (regionScanEnd <= regionScanStart + sizeof(float) * 3)
                continue;

            ++scannedRegions;
            for (uintptr_t chunkStart = regionScanStart;
                chunkStart + sizeof(float) * 3 <= regionScanEnd &&
                scannedBytes < kPackedPivotSourceCensusMaxBytes;)
            {
                const size_t chunkSize = std::min<size_t>(
                    kCpuCameraSourceScanChunkSize,
                    static_cast<size_t>(regionScanEnd - chunkStart));
                if (chunkSize < sizeof(float) * 3)
                    break;

                if (SafeReadBytes(reinterpret_cast<void*>(chunkStart), chunk, chunkSize))
                {
                    ++scannedChunks;
                    scannedBytes += chunkSize;
                    for (size_t offset = 0; offset + sizeof(float) * 3 <= chunkSize; offset += sizeof(float))
                    {
                        float candidate[3]{};
                        memcpy(candidate, chunk + offset, sizeof(candidate));
                        if (!IsFiniteFloat(candidate[0]) ||
                            !IsFiniteFloat(candidate[1]) ||
                            !IsFiniteFloat(candidate[2]))
                        {
                            continue;
                        }

                        const float dx = fabsf(candidate[0] - pivot[0]);
                        const float dy = fabsf(candidate[1] - pivot[1]);
                        const float dz = fabsf(candidate[2] - pivot[2]);
                        if (dx > kPackedPivotSourceCensusTolerance ||
                            dy > kPackedPivotSourceCensusTolerance ||
                            dz > kPackedPivotSourceCensusTolerance)
                        {
                            continue;
                        }

                        Match match{};
                        match.address = chunkStart + offset;
                        match.regionBase = regionBase;
                        match.regionSize = mbi.RegionSize;
                        match.protect = mbi.Protect;
                        match.error = dx + dy + dz;

                        int insertAt = bestCount;
                        for (int i = 0; i < bestCount; ++i)
                        {
                            if (match.error < best[i].error)
                            {
                                insertAt = i;
                                break;
                            }
                        }
                        if (insertAt >= kMaxPackedPivotSourceCensusMatches)
                            continue;
                        if (bestCount < kMaxPackedPivotSourceCensusMatches)
                            ++bestCount;
                        for (int i = bestCount - 1; i > insertAt; --i)
                            best[i] = best[i - 1];
                        best[insertAt] = match;
                    }
                }

                const uintptr_t next = chunkStart + chunkSize;
                if (next <= chunkStart)
                    break;
                chunkStart = next;
            }
        }

        KAI_Log("[PACKED-PIVOT-CENSUS] Complete Regions=%zu Chunks=%zu Bytes=0x%llX Matches=%d",
            scannedRegions,
            scannedChunks,
            static_cast<unsigned long long>(scannedBytes),
            bestCount);

        const uintptr_t uploadBase = reinterpret_cast<uintptr_t>(uploadScratch);
        for (int i = 0; i < bestCount; ++i)
        {
            const bool inPackedOwner =
                best[i].address >= ownerBase &&
                best[i].address < ownerBase + kCpuD0SourceOwnerReadSize;
            const bool inUploadScratch =
                uploadBase &&
                best[i].address >= uploadBase &&
                best[i].address < uploadBase + kCameraUploadSize;
            const uintptr_t alignedAddress = best[i].address & ~static_cast<uintptr_t>(0xF);

            KAI_Log("[PACKED-PIVOT-CENSUS] rank=%02d Address=%p Aligned=%p Error=%.6f Region=%p Size=0x%llX Protect=0x%lX PackedOwner=%s OwnerOffset=%+lld UploadScratch=%s",
                i + 1,
                reinterpret_cast<void*>(best[i].address),
                reinterpret_cast<void*>(alignedAddress),
                best[i].error,
                reinterpret_cast<void*>(best[i].regionBase),
                static_cast<unsigned long long>(best[i].regionSize),
                static_cast<unsigned long>(best[i].protect),
                inPackedOwner ? "YES" : "NO",
                inPackedOwner ? static_cast<long long>(best[i].address - ownerBase) : -1,
                inUploadScratch ? "YES" : "NO");

            if (!inPackedOwner && !inUploadScratch)
            {
                uintptr_t candidateBase = 0;
                if (LooksLikeProjectionPivotPacket(alignedAddress, pivot))
                {
                    candidateBase = alignedAddress;
                }
                else if (alignedAddress >= 0x50 &&
                    LooksLikeProjectionPivotPacket(alignedAddress - 0x50, pivot))
                {
                    candidateBase = alignedAddress - 0x50;
                }

                if (candidateBase)
                {
                    EnterCriticalSection(&gCpuD0Lock);
                    RememberPackedPivotSourceProjectionCandidateLocked(
                        i + 1,
                        candidateBase,
                        best[i].regionBase,
                        best[i].regionSize,
                        best[i].error);
                    LeaveCriticalSection(&gCpuD0Lock);
                }
            }

            for (int rel = -0x40; rel <= 0x80; rel += 0x10)
            {
                if (rel < 0 && alignedAddress < static_cast<uintptr_t>(-rel))
                    continue;

                const uintptr_t rowAddress = rel < 0
                    ? alignedAddress - static_cast<uintptr_t>(-rel)
                    : alignedAddress + static_cast<uintptr_t>(rel);
                float row[4]{};
                if (!ReadFloat4At(rowAddress, row))
                    continue;

                KAI_Log("[PACKED-PIVOT-CONTEXT] rank=%02d Rel=%+d Address=%p Row=(%.6f %.6f %.6f %.6f)",
                    i + 1,
                    rel,
                    reinterpret_cast<void*>(rowAddress),
                    row[0], row[1], row[2], row[3]);
            }
        }

        ScanForPackedFrustumRowCopies(ownerBase, scanMin, scanMax, uploadScratch);

        if (InterlockedCompareExchange(&gPackedPivotSourceProjectionCandidateCount, 0, 0) > 0)
            ArmPostCensusSplitProbeTiming();
    }

    void LogPackedFrustumBlock()
    {
        if (gCaptureCount < kMaxCaptures)
            return;

        KAI_Log("[FRUSTUM-BLOCK] The six-plane scan is heuristic only. Offsets 0x0000 and 0x0010 are overlapping windows into the same packed block.");
        KAI_Log("[FRUSTUM-BLOCK] Dumping float4 rows 0x0000..0x00C0 for the selected upload; Len is xyz length.");

        for (int c = 0; c < kMaxCaptures; ++c)
        {
            KAI_Log("[FRUSTUM-BLOCK] Capture=%d Resource=%p SrcData=%p", c + 1, gCaptures[c].resource, gCaptures[c].srcData);
            for (UINT offset = 0; offset <= 0x00C0; offset += 0x10)
            {
                float raw[4]{};
                float n[3]{};
                float len = 0.0f;
                if (!ReadNormalizedFloat4(gCaptures[c], offset, raw, n, len))
                {
                    KAI_Log("[FRUSTUM-BLOCK] Capture=%d Offset=0x%04X invalid-float4", c + 1, offset);
                    continue;
                }

                KAI_Log("[FRUSTUM-BLOCK] Capture=%d Offset=0x%04X Raw=(%.6f %.6f %.6f %.6f) N=(%.6f %.6f %.6f) Len=%.6f",
                    c + 1,
                    offset,
                    raw[0],
                    raw[1],
                    raw[2],
                    raw[3],
                    n[0],
                    n[1],
                    n[2],
                    len);
            }
        }

        LogPackedBlockRelation("row00_matches_row40_normal", 0x0000, 0x0040, false);
        LogPackedBlockRelation("row10_matches_row50_normal", 0x0010, 0x0050, false);
        LogPackedBlockRelation("row20_matches_row30_normal", 0x0020, 0x0030, false);
        LogPackedBlockRelation("row30_opposes_row60", 0x0030, 0x0060, true);
        LogPackedBlockRelation("row90_matches_row40_normal", 0x0090, 0x0040, false);
        LogPackedBlockRelation("rowA0_matches_row50_normal", 0x00A0, 0x0050, false);
        LogPackedBlockRelation("rowB0_matches_rowC0_normal", 0x00B0, 0x00C0, false);

        KAI_Log("[FRUSTUM-BLOCK] Hypothesis: this is a packed camera/frustum block. Strong rows to trace next are 0x0020/0x0030/0x0060 plus basis-like rows 0x0040/0x0050 and position-like row 0x0080.");
    }

    void LogMatrixSummary(const Capture& capture, const char* label)
    {
        KAI_Log("[MATRIX-SUMMARY] %s first 4x4 blocks that look finite", label);

        int logged = 0;
        for (UINT offset = 0; offset + 64 <= kCameraUploadSize && logged < 8; offset += 16)
        {
            float m[16]{};
            memcpy(m, capture.bytes + offset, sizeof(m));

            bool finite = true;
            float maxAbs = 0.0f;
            for (float v : m)
            {
                finite = finite && IsFiniteFloat(v);
                maxAbs = std::max(maxAbs, fabsf(v));
            }

            if (!finite || maxAbs < 0.0001f || maxAbs > 1000000.0f)
                continue;

            KAI_Log("[MATRIX-SUMMARY] offset=0x%04X row0=(%.6f %.6f %.6f %.6f) row3=(%.6f %.6f %.6f %.6f)",
                offset,
                m[0],
                m[1],
                m[2],
                m[3],
                m[12],
                m[13],
                m[14],
                m[15]);
            ++logged;
        }
    }

    struct CpuD0UploadMatch
    {
        UINT d0Offset = 0;
        UINT uploadOffset = 0;
        float score = 0.0f;
        float d0[4]{};
        float upload[4]{};
    };

    void InsertCpuD0UploadMatch(CpuD0UploadMatch best[kTopCpuD0UploadMatches], int& count, const CpuD0UploadMatch& item)
    {
        int insertAt = count;
        for (int i = 0; i < count; ++i)
        {
            if (item.score < best[i].score)
            {
                insertAt = i;
                break;
            }
        }

        if (insertAt >= kTopCpuD0UploadMatches)
            return;

        if (count < kTopCpuD0UploadMatches)
            ++count;

        for (int i = count - 1; i > insertAt; --i)
            best[i] = best[i - 1];

        best[insertAt] = item;
    }

    void LogLatestCpuD0CorrelationForCapture(const Capture& capture, const char* label)
    {
        if (!capture.cpuD0Valid)
        {
            KAI_Log("[CPU-D0-UPLOAD-CORRELATION] %s skipped Reason=NoPairedCpuD0Snapshot", label);
            return;
        }

        LARGE_INTEGER freq{};
        QueryPerformanceFrequency(&freq);
        const double ageMs = freq.QuadPart > 0
            ? (static_cast<double>(capture.qpc.QuadPart - capture.cpuD0Qpc.QuadPart) * 1000.0) / static_cast<double>(freq.QuadPart)
            : -1.0;

        KAI_Log("[CPU-D0-SNAPSHOT] %s Source=PairedAtUpload Call=%ld Thread=%lu Dst=%p Src=%p OwnerBase=%p OwnerValid=%s UploadMinusD0Ms=%.3f",
            label,
            static_cast<long>(capture.cpuD0CallIndex),
            static_cast<unsigned long>(capture.cpuD0ThreadId),
            capture.cpuD0Dst,
            capture.cpuD0Src,
            capture.cpuD0OwnerBase,
            capture.cpuD0OwnerValid ? "YES" : "NO",
            ageMs);
        LogCpuD0BlockRows("CPU-D0-SNAPSHOT", capture.cpuD0Bytes, sizeof(capture.cpuD0Bytes));
        if (capture.cpuD0OwnerValid)
        {
            LogCpuD0OwnerRows("CPU-D0-OWNER-SNAPSHOT", capture.cpuD0OwnerBytes, sizeof(capture.cpuD0OwnerBytes));
            LogCpuD0OwnerPointerLikeValues("CPU-D0-OWNER-SNAPSHOT-PTR", capture.cpuD0OwnerBytes, sizeof(capture.cpuD0OwnerBytes));
        }

        CpuD0UploadMatch best[kTopCpuD0UploadMatches]{};
        int count = 0;

        for (UINT d0Offset = 0; d0Offset + 16 <= kCpuD0BlockCopySize; d0Offset += 0x10)
        {
            float d0[4]{};
            if (!ReadFloat4FromBlock(capture.cpuD0Bytes, sizeof(capture.cpuD0Bytes), d0Offset, d0))
                continue;

            for (UINT uploadOffset = 0; uploadOffset <= 0x00C0; uploadOffset += 0x10)
            {
                float upload[4]{};
                if (!ReadFloat4(capture, uploadOffset, upload))
                    continue;

                float score = 0.0f;
                for (int lane = 0; lane < 4; ++lane)
                    score += fabsf(d0[lane] - upload[lane]);

                CpuD0UploadMatch item{};
                item.d0Offset = d0Offset;
                item.uploadOffset = uploadOffset;
                item.score = score;
                memcpy(item.d0, d0, sizeof(item.d0));
                memcpy(item.upload, upload, sizeof(item.upload));
                InsertCpuD0UploadMatch(best, count, item);
            }
        }

        KAI_Log("[CPU-D0-UPLOAD-CORRELATION] %s top row matches=%d", label, count);
        for (int i = 0; i < count; ++i)
        {
            KAI_Log("[CPU-D0-UPLOAD-CORRELATION] rank=%02d D0=0x%04X Upload=0x%04X Score=%.6f D0=(%.6f %.6f %.6f %.6f) Upload=(%.6f %.6f %.6f %.6f)",
                i + 1,
                best[i].d0Offset,
                best[i].uploadOffset,
                best[i].score,
                best[i].d0[0],
                best[i].d0[1],
                best[i].d0[2],
                best[i].d0[3],
                best[i].upload[0],
                best[i].upload[1],
                best[i].upload[2],
                best[i].upload[3]);
        }
    }

    void InsertDescendingChangeScore(ChangeScore* best, int maxCount, int& count, const ChangeScore& item)
    {
        int insertAt = count;
        for (int i = 0; i < count; ++i)
        {
            if (item.score > best[i].score)
            {
                insertAt = i;
                break;
            }
        }

        if (insertAt >= maxCount)
            return;

        if (count < maxCount)
            ++count;

        for (int i = count - 1; i > insertAt; --i)
            best[i] = best[i - 1];

        best[insertAt] = item;
    }

    void LogCpuD0OwnerYawComparison()
    {
        if (gCaptureCount < kMaxCaptures)
            return;

        bool allOwnerValid = true;
        bool sameOwnerBase = true;
        bool sameD0Src = true;
        for (int c = 0; c < kMaxCaptures; ++c)
        {
            allOwnerValid = allOwnerValid && gCaptures[c].cpuD0OwnerValid;
            sameOwnerBase = sameOwnerBase && (gCaptures[c].cpuD0OwnerBase == gCaptures[0].cpuD0OwnerBase);
            sameD0Src = sameD0Src && (gCaptures[c].cpuD0Src == gCaptures[0].cpuD0Src);
        }

        KAI_Log("[CPU-D0-OWNER-YAW] OwnerValid=%s SameOwnerBase=%s OwnerBase=%p SameD0Src=%s D0Src=%p D0OwnerOffset=0x%llX",
            allOwnerValid ? "YES" : "NO",
            sameOwnerBase ? "YES" : "NO",
            gCaptures[0].cpuD0OwnerBase,
            sameD0Src ? "YES" : "NO",
            gCaptures[0].cpuD0Src,
            static_cast<unsigned long long>(kCpuD0SourceOwnerBackOffset));

        if (!allOwnerValid)
            return;

        ChangeScore best[kTopCpuD0OwnerChangedRegions]{};
        int count = 0;

        for (UINT offset = 0; offset + 16 <= kCpuD0SourceOwnerReadSize; offset += 0x10)
        {
            float score = 0.0f;
            bool finite = true;

            for (int c = 1; c < kMaxCaptures; ++c)
            {
                float a[4]{};
                float b[4]{};
                finite = finite && ReadOwnerFloat4(gCaptures[c - 1], offset, a);
                finite = finite && ReadOwnerFloat4(gCaptures[c], offset, b);
                if (!finite)
                    break;

                for (int lane = 0; lane < 4; ++lane)
                    score += fabsf(b[lane] - a[lane]);
            }

            if (!finite || score <= 0.00001f)
                continue;

            InsertDescendingChangeScore(best, kTopCpuD0OwnerChangedRegions, count, ChangeScore{ offset, score });
        }

        KAI_Log("[CPU-D0-OWNER-YAW] Top changed owner float4 regions. d0Relative=0 is the first row of the exact copied/uploaded 0xD0 block.");
        for (int i = 0; i < count; ++i)
        {
            float v0[4]{};
            float v1[4]{};
            float v2[4]{};
            float v3[4]{};
            ReadOwnerFloat4(gCaptures[0], best[i].offset, v0);
            ReadOwnerFloat4(gCaptures[1], best[i].offset, v1);
            ReadOwnerFloat4(gCaptures[2], best[i].offset, v2);
            ReadOwnerFloat4(gCaptures[3], best[i].offset, v3);

            const long long relativeToD0 = static_cast<long long>(best[i].offset) -
                static_cast<long long>(kCpuD0SourceOwnerBackOffset);
            KAI_Log("[CPU-D0-OWNER-YAW] rank=%02d ownerOffset=0x%04X d0Relative=%+lld score=%.6f c1=(%.5f %.5f %.5f %.5f) c2=(%.5f %.5f %.5f %.5f) c3=(%.5f %.5f %.5f %.5f) c4=(%.5f %.5f %.5f %.5f)",
                i + 1,
                best[i].offset,
                relativeToD0,
                best[i].score,
                v0[0],
                v0[1],
                v0[2],
                v0[3],
                v1[0],
                v1[1],
                v1[2],
                v1[3],
                v2[0],
                v2[1],
                v2[2],
                v2[3],
                v3[0],
                v3[1],
                v3[2],
                v3[3]);
        }

        KAI_Log("[CPU-D0-OWNER-YAW] Layout hint: owner 0x00B0..0x017F is the exact 0xD0 block copied to the selected upload; owner rows before 0x00B0 are likely CPU-side view/projection inputs or sibling matrices.");
    }

    void LogPackedBlockYawComparison()
    {
        if (gCaptureCount < kMaxCaptures)
            return;

        bool allOwnerValid = true;
        bool sameOwnerBase = true;
        for (int c = 0; c < kMaxCaptures; ++c)
        {
            allOwnerValid = allOwnerValid && gCaptures[c].cpuD0OwnerValid;
            sameOwnerBase = sameOwnerBase && (gCaptures[c].cpuD0OwnerBase == gCaptures[0].cpuD0OwnerBase);
        }

        KAI_Log("[PACKED-BLOCK-YAW] OwnerValid=%s SameOwnerBase=%s. Rows are ranked inside each mapped packed-copy branch only.",
            allOwnerValid ? "YES" : "NO",
            sameOwnerBase ? "YES" : "NO");

        if (!allOwnerValid)
            return;

        static constexpr PackedBlockInfo kBlocks[] = {
            { "kind2_exact_upload_d0", 0x00B0, 0x00D0, 2, 0x21F1CE },
            { "kind3_sibling", 0x0180, 0x00C0, 3, 0x21F213 },
            { "kind4_small", 0x0240, 0x0030, 4, 0x21F258 },
            { "kind5_small", 0x0270, 0x0020, 5, 0x21F29C },
            { "kind6_small", 0x0290, 0x0010, 6, 0x21F2E0 },
            { "kind9_small_candidate", 0x02A0, 0x0050, 9, 0x21F326 },
            { "kind10_small", 0x02F0, 0x0040, 10, 0x21F36C },
            { "kind11_small", 0x0330, 0x0040, 11, 0x21F3B2 },
            { "kind12_small", 0x0370, 0x0040, 12, 0x21F3F8 },
            { "kind0_tail", 0x03F0, 0x0020, 0, 0x21F44E },
        };

        for (const PackedBlockInfo& block : kBlocks)
        {
            ChangeScore best[kTopPackedBlockChangedRegions]{};
            int count = 0;
            float totalScore = 0.0f;
            int finiteRows = 0;

            for (UINT rel = 0; rel + 0x10 <= block.size; rel += 0x10)
            {
                const UINT ownerOffset = block.ownerOffset + rel;
                if (ownerOffset + 0x10 > kCpuD0SourceOwnerReadSize)
                    continue;

                float score = 0.0f;
                bool finite = true;
                for (int c = 1; c < kMaxCaptures; ++c)
                {
                    float a[4]{};
                    float b[4]{};
                    finite = finite && ReadOwnerFloat4(gCaptures[c - 1], ownerOffset, a);
                    finite = finite && ReadOwnerFloat4(gCaptures[c], ownerOffset, b);
                    if (!finite)
                        break;

                    for (int lane = 0; lane < 4; ++lane)
                        score += fabsf(b[lane] - a[lane]);
                }

                if (!finite)
                    continue;

                ++finiteRows;
                totalScore += score;
                if (score <= 0.00001f)
                    continue;

                InsertDescendingChangeScore(best, kTopPackedBlockChangedRegions, count, ChangeScore{ ownerOffset, score });
            }

            KAI_Log("[PACKED-BLOCK-YAW] Block=%s ReturnOffset=0x%llX OwnerRange=0x%04X..0x%04X Size=0x%X SubmitKind=%d FiniteRows=%d TotalScore=%.6f TopRows=%d",
                block.label,
                static_cast<unsigned long long>(block.retOffset),
                block.ownerOffset,
                block.ownerOffset + block.size - 1,
                block.size,
                block.submitKind,
                finiteRows,
                totalScore,
                count);

            for (int i = 0; i < count; ++i)
            {
                float v0[4]{};
                float v1[4]{};
                float v2[4]{};
                float v3[4]{};
                ReadOwnerFloat4(gCaptures[0], best[i].offset, v0);
                ReadOwnerFloat4(gCaptures[1], best[i].offset, v1);
                ReadOwnerFloat4(gCaptures[2], best[i].offset, v2);
                ReadOwnerFloat4(gCaptures[3], best[i].offset, v3);

                const long long blockRelative = static_cast<long long>(best[i].offset) -
                    static_cast<long long>(block.ownerOffset);
                const long long d0Relative = static_cast<long long>(best[i].offset) -
                    static_cast<long long>(kCpuD0SourceOwnerBackOffset);

                KAI_Log("[PACKED-BLOCK-YAW] Block=%s rank=%02d ownerOffset=0x%04X blockRelative=+0x%03llX d0Relative=%+lld score=%.6f c1=(%.5f %.5f %.5f %.5f) c2=(%.5f %.5f %.5f %.5f) c3=(%.5f %.5f %.5f %.5f) c4=(%.5f %.5f %.5f %.5f)",
                    block.label,
                    i + 1,
                    best[i].offset,
                    static_cast<unsigned long long>(blockRelative),
                    d0Relative,
                    best[i].score,
                    v0[0], v0[1], v0[2], v0[3],
                    v1[0], v1[1], v1[2], v1[3],
                    v2[0], v2[1], v2[2], v2[3],
                    v3[0], v3[1], v3[2], v3[3]);
            }
        }
    }

    bool BuildOwnerYawDeltaSignature(UINT ownerOffset, float signature[12], float& magnitude)
    {
        magnitude = 0.0f;
        if (ownerOffset + 0x10 > kCpuD0SourceOwnerReadSize)
            return false;

        int out = 0;
        for (int c = 1; c < kMaxCaptures; ++c)
        {
            float a[4]{};
            float b[4]{};
            if (!ReadOwnerFloat4(gCaptures[c - 1], ownerOffset, a) ||
                !ReadOwnerFloat4(gCaptures[c], ownerOffset, b))
            {
                return false;
            }

            for (int lane = 0; lane < 4; ++lane)
            {
                const float delta = b[lane] - a[lane];
                signature[out++] = delta;
                magnitude += delta * delta;
            }
        }

        magnitude = sqrtf(magnitude);
        return magnitude > 0.00001f;
    }

    void InsertPackedBlockCorrelation(PackedBlockCorrelation* best, int& count, const PackedBlockCorrelation& item)
    {
        int insertAt = count;
        for (int i = 0; i < count; ++i)
        {
            if (item.absCosine > best[i].absCosine)
            {
                insertAt = i;
                break;
            }
        }

        if (insertAt >= kTopPackedBlockCorrelations)
            return;

        if (count < kTopPackedBlockCorrelations)
            ++count;

        for (int i = count - 1; i > insertAt; --i)
            best[i] = best[i - 1];

        best[insertAt] = item;
    }

    void LogPackedBlockCorrelationComparison()
    {
        if (gCaptureCount < kMaxCaptures)
            return;

        bool allOwnerValid = true;
        bool sameOwnerBase = true;
        for (int c = 0; c < kMaxCaptures; ++c)
        {
            allOwnerValid = allOwnerValid && gCaptures[c].cpuD0OwnerValid;
            sameOwnerBase = sameOwnerBase && (gCaptures[c].cpuD0OwnerBase == gCaptures[0].cpuD0OwnerBase);
        }

        KAI_Log("[PACKED-BLOCK-CORRELATION] OwnerValid=%s SameOwnerBase=%s. Base block is kind2 exact upload; cosine compares 12-float yaw-delta signatures.",
            allOwnerValid ? "YES" : "NO",
            sameOwnerBase ? "YES" : "NO");

        if (!allOwnerValid)
            return;

        static constexpr PackedBlockInfo kBase = { "kind2_exact_upload_d0", 0x00B0, 0x00D0, 2, 0x21F1CE };
        static constexpr PackedBlockInfo kOthers[] = {
            { "kind3_sibling", 0x0180, 0x00C0, 3, 0x21F213 },
            { "kind4_small", 0x0240, 0x0030, 4, 0x21F258 },
            { "kind5_small", 0x0270, 0x0020, 5, 0x21F29C },
            { "kind6_small", 0x0290, 0x0010, 6, 0x21F2E0 },
            { "kind9_small_candidate", 0x02A0, 0x0050, 9, 0x21F326 },
            { "kind10_small", 0x02F0, 0x0040, 10, 0x21F36C },
            { "kind11_small", 0x0330, 0x0040, 11, 0x21F3B2 },
            { "kind12_small", 0x0370, 0x0040, 12, 0x21F3F8 },
            { "kind0_tail", 0x03F0, 0x0020, 0, 0x21F44E },
        };

        for (const PackedBlockInfo& other : kOthers)
        {
            PackedBlockCorrelation best[kTopPackedBlockCorrelations]{};
            int count = 0;

            for (UINT baseRel = 0; baseRel + 0x10 <= kBase.size; baseRel += 0x10)
            {
                const UINT baseOffset = kBase.ownerOffset + baseRel;
                float baseSig[12]{};
                float baseMag = 0.0f;
                if (!BuildOwnerYawDeltaSignature(baseOffset, baseSig, baseMag))
                    continue;

                for (UINT otherRel = 0; otherRel + 0x10 <= other.size; otherRel += 0x10)
                {
                    const UINT otherOffset = other.ownerOffset + otherRel;
                    float otherSig[12]{};
                    float otherMag = 0.0f;
                    if (!BuildOwnerYawDeltaSignature(otherOffset, otherSig, otherMag))
                        continue;

                    float dot = 0.0f;
                    for (int i = 0; i < 12; ++i)
                        dot += baseSig[i] * otherSig[i];

                    const float denom = baseMag * otherMag;
                    if (denom <= 0.00001f)
                        continue;

                    const float cosine = dot / denom;
                    PackedBlockCorrelation item{};
                    item.baseOffset = baseOffset;
                    item.otherOffset = otherOffset;
                    item.cosine = cosine;
                    item.absCosine = fabsf(cosine);
                    item.baseMagnitude = baseMag;
                    item.otherMagnitude = otherMag;
                    InsertPackedBlockCorrelation(best, count, item);
                }
            }

            KAI_Log("[PACKED-BLOCK-CORRELATION] OtherBlock=%s ReturnOffset=0x%llX OwnerRange=0x%04X..0x%04X SubmitKind=%d TopPairs=%d",
                other.label,
                static_cast<unsigned long long>(other.retOffset),
                other.ownerOffset,
                other.ownerOffset + other.size - 1,
                other.submitKind,
                count);

            for (int i = 0; i < count; ++i)
            {
                const long long baseRel = static_cast<long long>(best[i].baseOffset) -
                    static_cast<long long>(kBase.ownerOffset);
                const long long otherRel = static_cast<long long>(best[i].otherOffset) -
                    static_cast<long long>(other.ownerOffset);
                KAI_Log("[PACKED-BLOCK-CORRELATION] OtherBlock=%s rank=%02d baseOwner=0x%04X baseRel=+0x%03llX otherOwner=0x%04X otherRel=+0x%03llX cosine=%.6f absCosine=%.6f baseMag=%.6f otherMag=%.6f",
                    other.label,
                    i + 1,
                    best[i].baseOffset,
                    static_cast<unsigned long long>(baseRel),
                    best[i].otherOffset,
                    static_cast<unsigned long long>(otherRel),
                    best[i].cosine,
                    best[i].absCosine,
                    best[i].baseMagnitude,
                    best[i].otherMagnitude);
            }

            int largeMotionIndex = -1;
            for (int i = 0; i < count; ++i)
            {
                if (best[i].otherMagnitude >= kPackedCorrelationLargeMotionMinMagnitude)
                {
                    largeMotionIndex = i;
                    break;
                }
            }

            if (largeMotionIndex >= 0)
            {
                const PackedBlockCorrelation& item = best[largeMotionIndex];
                const char* strength = item.absCosine >= 0.99f ? "VERY_STRONG" :
                    (item.absCosine >= 0.85f ? "STRONG" :
                    (item.absCosine >= 0.60f ? "MODERATE" : "WEAK"));
                const char* priority = strcmp(other.label, "kind3_sibling") == 0 ? "PRIMARY" :
                    (strcmp(other.label, "kind9_small_candidate") == 0 ? "SECONDARY" : "LOW");
                const char* nextAction = strcmp(priority, "PRIMARY") == 0 ? "CandidateForFutureNarrowWriteProbe" :
                    (strcmp(priority, "SECONDARY") == 0 ? "KeepAsSecondaryCrossCheck" : "KeepReadOnlyUnlessNewEvidence");
                KAI_Log("[PACKED-CANDIDATE-SUMMARY] OtherBlock=%s BestLargeMotionPair=YES Strength=%s baseOwner=0x%04X otherOwner=0x%04X cosine=%.6f absCosine=%.6f baseMag=%.6f otherMag=%.6f MinOtherMag=%.1f",
                    other.label,
                    strength,
                    item.baseOffset,
                    item.otherOffset,
                    item.cosine,
                    item.absCosine,
                    item.baseMagnitude,
                    item.otherMagnitude,
                    kPackedCorrelationLargeMotionMinMagnitude);
                KAI_Log("[PACKED-PROBE-SHORTLIST] Priority=%s OtherBlock=%s SuggestedOwnerOffset=0x%04X CorrelatedBaseOwner=0x%04X Strength=%s NextAction=%s PackedSimYawProbe=ENABLED",
                    priority,
                    other.label,
                    item.otherOffset,
                    item.baseOffset,
                    strength,
                    nextAction);
            }
            else
            {
                KAI_Log("[PACKED-CANDIDATE-SUMMARY] OtherBlock=%s BestLargeMotionPair=NO Reason=NoTopCorrelationMetOtherMagnitudeThreshold MinOtherMag=%.1f TopPairs=%d",
                    other.label,
                    kPackedCorrelationLargeMotionMinMagnitude,
                    count);
                KAI_Log("[PACKED-PROBE-SHORTLIST] Priority=REJECT OtherBlock=%s SuggestedOwnerOffset=NONE Reason=NoLargeMotionCorrelation PackedSimYawProbe=ENABLED",
                    other.label);
            }
        }
    }

    bool ComputeOwnerYawScore(UINT ownerOffset, float& score)
    {
        score = 0.0f;
        if (ownerOffset + 0x10 > kCpuD0SourceOwnerReadSize)
            return false;

        for (int c = 1; c < kMaxCaptures; ++c)
        {
            float a[4]{};
            float b[4]{};
            if (!ReadOwnerFloat4(gCaptures[c - 1], ownerOffset, a) ||
                !ReadOwnerFloat4(gCaptures[c], ownerOffset, b))
            {
                return false;
            }

            for (int lane = 0; lane < 4; ++lane)
                score += fabsf(b[lane] - a[lane]);
        }

        return true;
    }

    void LogPackedCandidateRowDetail()
    {
        if (gCaptureCount < kMaxCaptures)
            return;

        bool allOwnerValid = true;
        bool sameOwnerBase = true;
        for (int c = 0; c < kMaxCaptures; ++c)
        {
            allOwnerValid = allOwnerValid && gCaptures[c].cpuD0OwnerValid;
            sameOwnerBase = sameOwnerBase && (gCaptures[c].cpuD0OwnerBase == gCaptures[0].cpuD0OwnerBase);
        }

        KAI_Log("[PACKED-CANDIDATE-ROW] OwnerValid=%s SameOwnerBase=%s. Detailed row families for exact upload, primary sibling, and secondary candidate blocks.",
            allOwnerValid ? "YES" : "NO",
            sameOwnerBase ? "YES" : "NO");

        if (!allOwnerValid)
            return;

        static constexpr PackedBlockInfo kBase = { "kind2_exact_upload_d0", 0x00B0, 0x00D0, 2, 0x21F1CE };
        static constexpr PackedBlockInfo kBlocks[] = {
            { "kind2_exact_upload_d0", 0x00B0, 0x00D0, 2, 0x21F1CE },
            { "kind3_sibling_primary", 0x0180, 0x00C0, 3, 0x21F213 },
            { "kind9_small_secondary", 0x02A0, 0x0050, 9, 0x21F326 },
        };

        for (const PackedBlockInfo& block : kBlocks)
        {
            struct ProbeReadinessRow
            {
                UINT ownerOffset = 0;
                UINT blockRel = 0;
                UINT bestBaseOwner = 0;
                float absCosine = 0.0f;
                float deltaMag = 0.0f;
            };

            int primaryRows = 0;
            int secondaryRows = 0;
            ProbeReadinessRow readinessRows[kTopProbeReadinessRows]{};
            int readinessRowsUsed = 0;
            auto rememberReadinessRow = [&](UINT ownerOffset, UINT blockRel, UINT bestBaseOwner, float absCosine, float deltaMag)
            {
                ProbeReadinessRow row{};
                row.ownerOffset = ownerOffset;
                row.blockRel = blockRel;
                row.bestBaseOwner = bestBaseOwner;
                row.absCosine = absCosine;
                row.deltaMag = deltaMag;

                const int maxRows = kTopProbeReadinessRows;
                int insertAt = readinessRowsUsed;
                for (int i = 0; i < readinessRowsUsed; ++i)
                {
                    if (deltaMag > readinessRows[i].deltaMag)
                    {
                        insertAt = i;
                        break;
                    }
                }

                if (insertAt >= maxRows)
                    return;

                if (readinessRowsUsed < maxRows)
                    ++readinessRowsUsed;

                for (int i = readinessRowsUsed - 1; i > insertAt; --i)
                    readinessRows[i] = readinessRows[i - 1];

                readinessRows[insertAt] = row;
            };

            KAI_Log("[PACKED-CANDIDATE-ROW] Block=%s OwnerRange=0x%04X..0x%04X SubmitKind=%d Rows=%u",
                block.label,
                block.ownerOffset,
                block.ownerOffset + block.size - 1,
                block.submitKind,
                block.size / 0x10);

            for (UINT rel = 0; rel + 0x10 <= block.size; rel += 0x10)
            {
                const UINT ownerOffset = block.ownerOffset + rel;
                float rowScore = 0.0f;
                if (!ComputeOwnerYawScore(ownerOffset, rowScore))
                    continue;

                float rowSig[12]{};
                float rowMag = 0.0f;
                const bool rowHasMotion = BuildOwnerYawDeltaSignature(ownerOffset, rowSig, rowMag);

                UINT bestBaseOwner = ownerOffset;
                float bestCosine = 1.0f;
                float bestAbsCosine = 1.0f;
                float bestBaseMag = rowMag;

                if (block.ownerOffset != kBase.ownerOffset)
                {
                    bestBaseOwner = 0;
                    bestCosine = 0.0f;
                    bestAbsCosine = 0.0f;
                    bestBaseMag = 0.0f;

                    if (rowHasMotion)
                    {
                        for (UINT baseRel = 0; baseRel + 0x10 <= kBase.size; baseRel += 0x10)
                        {
                            const UINT baseOffset = kBase.ownerOffset + baseRel;
                            float baseSig[12]{};
                            float baseMag = 0.0f;
                            if (!BuildOwnerYawDeltaSignature(baseOffset, baseSig, baseMag))
                                continue;

                            float dot = 0.0f;
                            for (int i = 0; i < 12; ++i)
                                dot += rowSig[i] * baseSig[i];

                            const float denom = rowMag * baseMag;
                            if (denom <= 0.00001f)
                                continue;

                            const float cosine = dot / denom;
                            const float absCosine = fabsf(cosine);
                            if (absCosine > bestAbsCosine)
                            {
                                bestAbsCosine = absCosine;
                                bestCosine = cosine;
                                bestBaseOwner = baseOffset;
                                bestBaseMag = baseMag;
                            }
                        }
                    }
                }

                const char* motionClass = rowMag >= 1000.0f ? "LARGE" :
                    (rowMag >= kPackedCorrelationLargeMotionMinMagnitude ? "MEDIUM" :
                    (rowMag > 0.00001f ? "TINY" : "STATIC"));
                const char* probeClass = "READ_ONLY";
                if (strcmp(block.label, "kind3_sibling_primary") == 0 &&
                    rowMag >= kPackedCorrelationLargeMotionMinMagnitude &&
                    bestAbsCosine >= 0.99f)
                {
                    probeClass = "PRIMARY_ROW_FAMILY";
                }
                else if (strcmp(block.label, "kind9_small_secondary") == 0 &&
                    rowMag >= kPackedCorrelationLargeMotionMinMagnitude &&
                    bestAbsCosine >= 0.60f)
                {
                    probeClass = "SECONDARY_ROW_FAMILY";
                }

                KAI_Log("[PACKED-CANDIDATE-ROW] Block=%s ownerOffset=0x%04X blockRel=+0x%03X yawScore=%.6f deltaMag=%.6f motion=%s bestBaseOwner=%s0x%04X cosine=%.6f absCosine=%.6f bestBaseMag=%.6f ProbeClass=%s PackedSimYawProbe=ENABLED",
                    block.label,
                    ownerOffset,
                    rel,
                    rowScore,
                    rowMag,
                    motionClass,
                    bestBaseOwner ? "" : "NONE/",
                    bestBaseOwner,
                    bestCosine,
                    bestAbsCosine,
                    bestBaseMag,
                    probeClass);

                if (strcmp(probeClass, "PRIMARY_ROW_FAMILY") == 0)
                {
                    ++primaryRows;
                    rememberReadinessRow(ownerOffset, rel, bestBaseOwner, bestAbsCosine, rowMag);
                    KAI_Log("[PACKED-PROBE-PLAN] Priority=PRIMARY Block=%s OwnerOffset=0x%04X BlockRel=+0x%03X BestBaseOwner=0x%04X AbsCosine=%.6f DeltaMag=%.6f Guidance=FutureExplicitProbeCandidate PackedSimYawProbe=ENABLED",
                        block.label,
                        ownerOffset,
                        rel,
                        bestBaseOwner,
                        bestAbsCosine,
                        rowMag);
                }
                else if (strcmp(probeClass, "SECONDARY_ROW_FAMILY") == 0)
                {
                    ++secondaryRows;
                    rememberReadinessRow(ownerOffset, rel, bestBaseOwner, bestAbsCosine, rowMag);
                    KAI_Log("[PACKED-PROBE-PLAN] Priority=SECONDARY Block=%s OwnerOffset=0x%04X BlockRel=+0x%03X BestBaseOwner=0x%04X AbsCosine=%.6f DeltaMag=%.6f Guidance=CrossCheckOnly PackedSimYawProbe=ENABLED",
                        block.label,
                        ownerOffset,
                        rel,
                        bestBaseOwner,
                        bestAbsCosine,
                        rowMag);
                }
            }

            KAI_Log("[PACKED-PROBE-PLAN] Block=%s Summary PrimaryRows=%d SecondaryRows=%d PackedSimYawProbe=ENABLED",
                block.label,
                primaryRows,
                secondaryRows);

            if (primaryRows > 0)
            {
                KAI_Log("[PACKED-PROBE-READINESS] ReadyForExplicitProbe=YES PrimaryBlock=%s OwnerRange=0x%04X..0x%04X PrimaryRows=%d SuggestedFirstPass=single-row-family-only RestoreRequired=YES PackedSimYawProbe=ENABLED",
                    block.label,
                    block.ownerOffset,
                    block.ownerOffset + block.size - 1,
                    primaryRows);
                for (int i = 0; i < readinessRowsUsed; ++i)
                {
                    KAI_Log("[PACKED-PROBE-READINESS] Priority=PRIMARY Rank=%02d Block=%s OwnerOffset=0x%04X BlockRel=+0x%03X BestBaseOwner=0x%04X AbsCosine=%.6f DeltaMag=%.6f PackedSimYawProbe=ENABLED",
                        i + 1,
                        block.label,
                        readinessRows[i].ownerOffset,
                        readinessRows[i].blockRel,
                        readinessRows[i].bestBaseOwner,
                        readinessRows[i].absCosine,
                        readinessRows[i].deltaMag);
                }
            }
            else if (secondaryRows > 0)
            {
                KAI_Log("[PACKED-PROBE-READINESS] ReadyForExplicitProbe=SECONDARY_ONLY SecondaryBlock=%s OwnerRange=0x%04X..0x%04X SecondaryRows=%d Guidance=CrossCheckAfterPrimary PackedSimYawProbe=ENABLED",
                    block.label,
                    block.ownerOffset,
                    block.ownerOffset + block.size - 1,
                    secondaryRows);
                for (int i = 0; i < readinessRowsUsed; ++i)
                {
                    KAI_Log("[PACKED-PROBE-READINESS] Priority=SECONDARY Rank=%02d Block=%s OwnerOffset=0x%04X BlockRel=+0x%03X BestBaseOwner=0x%04X AbsCosine=%.6f DeltaMag=%.6f PackedSimYawProbe=ENABLED",
                        i + 1,
                        block.label,
                        readinessRows[i].ownerOffset,
                        readinessRows[i].blockRel,
                        readinessRows[i].bestBaseOwner,
                        readinessRows[i].absCosine,
                        readinessRows[i].deltaMag);
                }
            }
        }
    }

    void LogCpuD0OwnerFocusedRowsAcrossCaptures()
    {
        if (gCaptureCount < kMaxCaptures)
            return;

        static constexpr UINT kFocusOffsets[] = {
            0x0030, 0x0040, 0x0050, 0x0060,
            0x0070, 0x0080, 0x0090, 0x00A0,
            0x00B0, 0x00D0, 0x00F0, 0x0130,
            0x0140, 0x0160, 0x0180, 0x01B0,
            0x01E0, 0x0200, 0x0220, 0x0230,
            0x0240, 0x0270, 0x0280,
            0x0290, 0x02A0, 0x02C0, 0x02F0,
            0x0300, 0x0330, 0x0340, 0x0370,
            0x0380, 0x03F0
        };

        KAI_Log("[CPU-D0-OWNER-FOCUS] Focused owner rows across yaw. Owner+0x00B0 is upload row 0x0000; Owner+0x0130 is upload row 0x0080.");

        for (UINT offset : kFocusOffsets)
        {
            if (offset + 16 > kCpuD0SourceOwnerReadSize)
                continue;

            float v[kMaxCaptures][4]{};
            bool finite = true;
            for (int c = 0; c < kMaxCaptures; ++c)
            {
                finite = finite && ReadOwnerFloat4(gCaptures[c], offset, v[c]);
                if (!finite)
                    break;
            }

            if (!finite)
                continue;

            float score = 0.0f;
            for (int c = 1; c < kMaxCaptures; ++c)
            {
                for (int lane = 0; lane < 4; ++lane)
                    score += fabsf(v[c][lane] - v[c - 1][lane]);
            }

            float maxAbs = 0.0f;
            for (int c = 0; c < kMaxCaptures; ++c)
            {
                for (float lane : v[c])
                    maxAbs = std::max(maxAbs, fabsf(lane));
            }

            if (maxAbs < 0.00001f)
                continue;

            const long long relativeToD0 = static_cast<long long>(offset) -
                static_cast<long long>(kCpuD0SourceOwnerBackOffset);
            KAI_Log("[CPU-D0-OWNER-FOCUS] ownerOffset=0x%04X d0Relative=%+lld score=%.6f c1=(%.5f %.5f %.5f %.5f) c2=(%.5f %.5f %.5f %.5f) c3=(%.5f %.5f %.5f %.5f) c4=(%.5f %.5f %.5f %.5f)",
                offset,
                relativeToD0,
                score,
                v[0][0], v[0][1], v[0][2], v[0][3],
                v[1][0], v[1][1], v[1][2], v[1][3],
                v[2][0], v[2][1], v[2][2], v[2][3],
                v[3][0], v[3][1], v[3][2], v[3][3]);
        }
    }

    void AnalyzeLatestCapture()
    {
        if (gCaptureCount <= 0)
        {
            KAI_Log("[ANALYZE] No captures are available yet. Automatic yaw capture has not stored a sample.");
            return;
        }

        char label[64]{};
        snprintf(label, sizeof(label), "capture %d/%d", gCaptureCount, kMaxCaptures);
        LogMatrixSummary(gCaptures[gCaptureCount - 1], label);
        LogPlaneScan(gCaptures[gCaptureCount - 1], label);
        LogCpuCameraUploadCorrelationForCapture(gCaptures[gCaptureCount - 1], label);
        LogLatestCpuD0CorrelationForCapture(gCaptures[gCaptureCount - 1], label);
    }

    void AnalyzeYawComparison()
    {
        if (gCaptureCount < kMaxCaptures)
            return;

        ChangeScore best[kTopChangedRegions]{};
        int count = 0;

        for (UINT offset = 0; offset + 16 <= kCameraUploadSize; offset += 16)
        {
            float score = 0.0f;
            bool finite = true;

            for (int c = 1; c < kMaxCaptures; ++c)
            {
                float a[4]{};
                float b[4]{};
                finite = finite && ReadFloat4(gCaptures[c - 1], offset, a);
                finite = finite && ReadFloat4(gCaptures[c], offset, b);
                if (!finite)
                    break;

                for (int lane = 0; lane < 4; ++lane)
                    score += fabsf(b[lane] - a[lane]);
            }

            if (!finite || score <= 0.00001f)
                continue;

            ChangeScore item{ offset, score };
            int insertAt = count;
            for (int i = 0; i < count; ++i)
            {
                if (item.score > best[i].score)
                {
                    insertAt = i;
                    break;
                }
            }

            if (insertAt >= kTopChangedRegions)
                continue;

            if (count < kTopChangedRegions)
                ++count;

            for (int i = count - 1; i > insertAt; --i)
                best[i] = best[i - 1];

            best[insertAt] = item;
        }

        KAI_Log("[YAW-COMPARISON] Four captures are complete. Top changed float4 regions:");
        for (int i = 0; i < count; ++i)
        {
            float v0[4]{};
            float v1[4]{};
            float v2[4]{};
            float v3[4]{};
            ReadFloat4(gCaptures[0], best[i].offset, v0);
            ReadFloat4(gCaptures[1], best[i].offset, v1);
            ReadFloat4(gCaptures[2], best[i].offset, v2);
            ReadFloat4(gCaptures[3], best[i].offset, v3);

            KAI_Log("[YAW-COMPARISON] rank=%02d offset=0x%04X score=%.6f c1=(%.5f %.5f %.5f %.5f) c2=(%.5f %.5f %.5f %.5f) c3=(%.5f %.5f %.5f %.5f) c4=(%.5f %.5f %.5f %.5f)",
                i + 1,
                best[i].offset,
                best[i].score,
                v0[0],
                v0[1],
                v0[2],
                v0[3],
                v1[0],
                v1[1],
                v1[2],
                v1[3],
                v2[0],
                v2[1],
                v2[2],
                v2[3],
                v3[0],
                v3[1],
                v3[2],
                v3[3]);
        }

        if (kEnableVerbosePostCaptureFrustumDump)
        {
            AnalyzeFrustumPlaneArrays();
            LogFocusedFrustumDetails();
        }
        else
        {
            KAI_Log("[FRUSTUM-DETAIL] Skipped verbose post-capture dump in low-stutter build. Known packed block rows: 0x0020/0x0030/0x0060, basis rows 0x0040/0x0050, position-like row 0x0080.");
        }

        LogCpuD0OwnerYawComparison();
        LogPackedBlockYawComparison();
        LogPackedBlockCorrelationComparison();
        LogPackedCandidateRowDetail();
        LogCpuD0OwnerFocusedRowsAcrossCaptures();
        LogUploadSourceSummary();
        LogCpuCameraUploadCorrelationForCapture(gCaptures[kMaxCaptures - 1], "capture 4/4 final correlation");

        if (kEnableVerbosePostCaptureFrustumDump)
        {
            LogPackedFrustumBlock();
            LogPlaneScan(gCaptures[kMaxCaptures - 1], "capture 4/4 after yaw comparison");
        }
        else
        {
            KAI_Log("[FRUSTUM-BLOCK] Verbose row dump skipped in low-stutter build. Previous runs identified the packed frustum block at upload offsets 0x0000..0x00C0.");
        }

        if (kEnablePostCaptureHardwareTrace)
        {
            RequestHwWriteWatchFromCaptures();
        }
        else
        {
            KAI_Log("[HW-WRITE-SKIP] Post-capture hardware tracing disabled to avoid stutter. Known chain: scratch +0x5442DE -> upstream +0x5445A4 -> producer +0x1F85E0 -> matrix-source lead +0x213759.");
        }
    }

    void StorePendingCaptureOnControlThread()
    {
        Capture local{};
        memcpy(&local, &gPendingCapture, sizeof(local));

        if (gCaptureCount < kMaxCaptures)
        {
            gCaptures[gCaptureCount] = local;
            ++gCaptureCount;
        }
        else
        {
            for (int i = 1; i < kMaxCaptures; ++i)
                gCaptures[i - 1] = gCaptures[i];
            gCaptures[kMaxCaptures - 1] = local;
        }

        InterlockedExchange(&gCaptureState, 0);

        KAI_Log("[CAPTURE %d/%d] Camera upload captured source=%s thread=%lu return=%p resource=%p srcData=%p samples=%d score=%.6f changedFloat4s=%u",
            gCaptureCount,
            kMaxCaptures,
            local.source,
            static_cast<unsigned long>(local.threadId),
            local.returnAddress,
            local.resource,
            local.srcData,
            local.sourceSamples,
            local.candidateScore,
            local.changedFloat4s);
        LogCallsite(local.returnAddress);
        ScanForCpuCameraSourceCandidates();
        AnalyzeLatestCapture();

        if (gCaptureCount == kMaxCaptures)
        {
            AnalyzeYawComparison();
            ScanForPackedPivotSourceCandidates();
        }
    }

    void ClearCaptureSequence()
    {
        if (InterlockedCompareExchange(&gHwWatchAllThreadsArmed, 1, 1) == 1 && gHwWatchAllThreadsBase)
            SetAllOtherThreadHardwareWatchpoints(gHwWatchAllThreadsBase, false);

        if (InterlockedCompareExchange(&gHwWatchInstalled, 1, 1) == 1 && gHwWatchThreadId)
            SetThreadHardwareWatchpoints(gHwWatchThreadId, gHwWatchBase, false);

        InterlockedExchange(&gHwWatchAllThreadsInstallRequested, 0);
        InterlockedExchange(&gHwWatchAllThreadsArmed, 0);
        InterlockedExchange(&gHwWatchInstallRequested, 0);
        InterlockedExchange(&gHwWatchInstalled, 0);
        InterlockedExchange(&gHwWatchDone, 0);
        InterlockedExchange(&gHwWatchStage, 0);
        gHwWatchThreadId = 0;
        gHwWatchBase = 0;
        gHwWatchUpstreamBase = 0;
        gHwWatchProducerBase = 0;
        gHwWatchMatrixSourceBase = 0;
        gHwWatchAllThreadsBase = 0;
        InterlockedExchange(&gHwProducerIgnoredHits, 0);
        InterlockedExchange(&gSourceGuardArmed, 0);
        InterlockedExchange(&gSourceGuardDone, 0);
        InterlockedExchange(&gSourceGuardNeedsRearm, 0);
        InterlockedExchange(&gSourceGuardIgnoredReads, 0);
        RestoreSourceGuardPage();
        gSourceGuardPage = 0;
        gSourceGuardTargetStart = 0;
        gSourceGuardTargetEnd = 0;
        gSourceGuardTargetSize = 0;
        gSourceGuardOldProtect = 0;
        InterlockedExchange(&gFrustumProbeWrites, 0);
        InterlockedExchange(&gFrustumProbeLastMode, 0);
        InterlockedExchange(&gPackedSimYawProbeWrites, 0);
        InterlockedExchange(&gPackedSimYawOwnerSourceWrites, 0);
        InterlockedExchange(&gPackedSimYawOwnerSourceRestores, 0);
        InterlockedExchange(&gPackedSimYawProbeLastPhase, -1);
        InterlockedExchange(&gPackedSimYawDirtyForces, 0);
        InterlockedExchange(&gPackedPivotSourceProbeWrites, 0);
        InterlockedExchange(&gPackedPivotSourceProbeSkips, 0);
        InterlockedExchange(&gPackedPivotSourcePostCensusTimingArmed, 0);
        gPackedSimYawProbeStartMs = 0;
        InterlockedExchange(&gPackedSimYawPivotValid, 0);
        memset(gPackedSimYawPivot, 0, sizeof(gPackedSimYawPivot));
        EnterCriticalSection(&gCpuD0Lock);
        RestorePackedSimYawOwnerRowsLocked(0);
        memset(gPackedSimYawOwnerMutations, 0, sizeof(gPackedSimYawOwnerMutations));
        ResetPackedPivotSourceProjectionCandidatesLocked();
        LeaveCriticalSection(&gCpuD0Lock);
        InterlockedExchange(&gCpuCameraProducerCalls, 0);
        InterlockedExchange(&gCpuCameraProducerLogs, 0);
        InterlockedExchange(&gCpuD0BlockCopyCalls, 0);
        InterlockedExchange(&gCpuD0BlockCopyLogs, 0);
        InterlockedExchange(&gCpuPackedCopyLogs, 0);
        InterlockedExchange(&gCpuPackedBranchMapLogs, 0);
        if (InterlockedCompareExchange(&gCpuCameraCallsiteBpArmed, 1, 1) == 1)
            RestoreCpuCameraCallsiteBreakpoint();
        if (InterlockedCompareExchange(&gCpuCameraReturnBpArmed, 1, 1) == 1)
            RestoreCpuCameraReturnBreakpoint();
        InterlockedExchange(&gCpuCameraCallsiteBpArmed, 0);
        InterlockedExchange(&gCpuCameraCallsiteBpDone, 1);
        InterlockedExchange(&gCpuCameraCallsiteBpHits, 0);
        InterlockedExchange(&gCpuCameraReturnBpArmed, 0);
        gCpuCameraPendingSample = 0;
        gCpuCameraPendingSrc = 0;
        gCpuCameraPendingDst = 0;
        gCpuCameraPendingR8 = 0;
        gCpuCameraPendingR10 = 0;
        InterlockedExchange(&gCpuCameraReturnSampleWrite, 0);
        InterlockedExchange(&gCpuCameraReturnSampleCount, 0);
        memset(gCpuCameraReturnSamples, 0, sizeof(gCpuCameraReturnSamples));
        EnterCriticalSection(&gDrawSurveyLock);
        InterlockedExchange(&gDeferredDrawSurveySamples, 0);
        gDeferredDrawSurveyLastSummaryAt = 0;
        memset(gDeferredDrawCallsites, 0, sizeof(gDeferredDrawCallsites));
        gDeferredDrawCallsiteCount = 0;
        memset(gDeferredDrawStacks, 0, sizeof(gDeferredDrawStacks));
        gDeferredDrawStackCount = 0;
        InterlockedExchange(&gDrawCommandSubmitSamples, 0);
        gDrawCommandSubmitLastSummaryAt = 0;
        memset(gDrawCommandSubmitEntries, 0, sizeof(gDrawCommandSubmitEntries));
        gDrawCommandSubmitEntryCount = 0;
        LeaveCriticalSection(&gDrawSurveyLock);
        gCpuCameraCallsiteNextArmAt = GetTickCount() + 250;

        memset(gCaptures, 0, sizeof(gCaptures));
        gCaptureCount = 0;
        InterlockedExchange(&gCaptureState, 0);

        EnterCriticalSection(&gMapLock);
        memset(gMappedCameraBuffers, 0, sizeof(gMappedCameraBuffers));
        LeaveCriticalSection(&gMapLock);

        EnterCriticalSection(&gCpuD0Lock);
        memset(&gLatestCpuD0Block, 0, sizeof(gLatestCpuD0Block));
        memset(gCpuPackedBranchMap, 0, sizeof(gCpuPackedBranchMap));
        gCpuPackedBranchMapCount = 0;
        LeaveCriticalSection(&gCpuD0Lock);

        ResetCandidateUploads();

        KAI_Log("[F6] Cleared capture sequence. Automatic yaw capture will restart.");
    }

    bool InstallD3D11Hooks()
    {
        D3D_FEATURE_LEVEL requestedLevels[] =
        {
            D3D_FEATURE_LEVEL_11_1,
            D3D_FEATURE_LEVEL_11_0,
            D3D_FEATURE_LEVEL_10_1,
            D3D_FEATURE_LEVEL_10_0
        };

        D3D_FEATURE_LEVEL createdLevel{};
        ID3D11Device* device = nullptr;
        ID3D11DeviceContext* context = nullptr;

        HRESULT hr = D3D11CreateDevice(
            nullptr,
            D3D_DRIVER_TYPE_HARDWARE,
            nullptr,
            0,
            requestedLevels,
            ARRAYSIZE(requestedLevels),
            D3D11_SDK_VERSION,
            &device,
            &createdLevel,
            &context);

        if (FAILED(hr))
        {
            hr = D3D11CreateDevice(
                nullptr,
                D3D_DRIVER_TYPE_WARP,
                nullptr,
                0,
                requestedLevels,
                ARRAYSIZE(requestedLevels),
                D3D11_SDK_VERSION,
                &device,
                &createdLevel,
                &context);
        }

        if (FAILED(hr) || !context)
        {
            KAI_Log("[ERROR] D3D11CreateDevice failed hr=0x%08X", static_cast<unsigned>(hr));
            if (context)
                context->Release();
            if (device)
                device->Release();
            return false;
        }

        void** contextVtable = *reinterpret_cast<void***>(context);
        void** deviceVtable = *reinterpret_cast<void***>(device);
        void* mapTarget = contextVtable[14];
        void* unmapTarget = contextVtable[15];
        void* updateSubresourceTarget = contextVtable[48];
        void* createDeferredContextTarget = deviceVtable[27];

        if (MH_Initialize() != MH_OK)
        {
            KAI_Log("[ERROR] MH_Initialize failed");
            context->Release();
            device->Release();
            return false;
        }

        const bool producerHookOk = InstallCpuCameraProducerHook();
        if (!producerHookOk)
            KAI_Log("[CPU-CAMERA-HOOK] Continuing without producer hook; D3D capture hooks will still run.");

        const bool d0BlockCopyHookOk = InstallCpuD0BlockCopyHook();
        if (!d0BlockCopyHookOk)
            KAI_Log("[CPU-D0-COPY-HOOK] Continuing without D0 block copy hook; D3D capture hooks will still run.");

        const bool drawCommandSubmitHookOk = InstallDrawCommandSubmitHook();
        if (!drawCommandSubmitHookOk)
            KAI_Log("[DRAW-COMMAND-SUBMIT-HOOK] Continuing without command-submit survey; D3D capture hooks will still run.");

        bool ok = true;
        ok = ok && (MH_CreateHook(updateSubresourceTarget, HookUpdateSubresource, reinterpret_cast<void**>(&gOriginalUpdateSubresource)) == MH_OK);
        ok = ok && (MH_CreateHook(mapTarget, HookMap, reinterpret_cast<void**>(&gOriginalMap)) == MH_OK);
        ok = ok && (MH_CreateHook(unmapTarget, HookUnmap, reinterpret_cast<void**>(&gOriginalUnmap)) == MH_OK);
        ok = ok && (MH_CreateHook(createDeferredContextTarget, HookCreateDeferredContext, reinterpret_cast<void**>(&gOriginalCreateDeferredContext)) == MH_OK);
        ok = ok && (MH_EnableHook(updateSubresourceTarget) == MH_OK);
        ok = ok && (MH_EnableHook(mapTarget) == MH_OK);
        ok = ok && (MH_EnableHook(unmapTarget) == MH_OK);
        ok = ok && (MH_EnableHook(createDeferredContextTarget) == MH_OK);

        KAI_Log("[HOOKS] D3D11 hooks %s UpdateSubresource=%p Map=%p Unmap=%p CreateDeferredContext=%p",
            ok ? "installed" : "failed",
            updateSubresourceTarget,
            mapTarget,
            unmapTarget,
            createDeferredContextTarget);

        ID3D11DeviceContext* probeDeferredContext = nullptr;
        if (gOriginalCreateDeferredContext &&
            SUCCEEDED(gOriginalCreateDeferredContext(device, 0, &probeDeferredContext)) &&
            probeDeferredContext)
        {
            KAI_Log("[HOOKS] ProbeDeferredContext Context=%p", probeDeferredContext);
            InstallDeferredContextHooks(probeDeferredContext);
            probeDeferredContext->Release();
        }
        else
        {
            KAI_Log("[HOOKS] ProbeDeferredContext unavailable.");
        }

        context->Release();
        device->Release();
        return ok;
    }

    DWORD WINAPI ControlThreadProc(void*)
    {
        KAI_Log("[BUILD] %s", kBuildId);
        KAI_Log("[INFO] F3 is disabled. Automatic yaw capture starts in %lu ms, then records %d samples about %lu ms apart. Keep controller/game yaw still for this build; simulated headset yaw is generated by the packed write probe. F5 optionally forces one sample. F6 clears/restarts. F4 analyzes latest. F10 exits.",
            static_cast<unsigned long>(kAutoStartDelayMs),
            kMaxCaptures,
            static_cast<unsigned long>(kAutoCaptureIntervalMs));
        KAI_Log("[INFO] Final D3D frustum-upload mutation is disabled. Packed simulated-yaw write probe is %s; owner-source mutation is %s. This build rotates owner kind2 rows before the packed copy and rotates copied temp packets for visible confirmation only.",
            kEnablePackedSimulatedYawWriteProbe ? "ENABLED" : "disabled",
            kEnablePackedSimulatedYawOwnerSourceWriteProbe ? "ENABLED" : "disabled");
        if (kEnablePackedSimulatedYawWriteProbe)
        {
            KAI_Log("[INFO] [PACKED-SIM-YAW-PROBE] Warmup=%lu ms, then cycles four %lu ms visible-only phases. Each phase keeps the same in-place visible yaw, sweeps from 0 to %.2f degrees over %lu ms, then holds.",
                static_cast<unsigned long>(kPackedSimYawWarmupMs),
                static_cast<unsigned long>(kPackedSimYawPhaseMs),
                kPackedSimYawTargetDegrees,
                static_cast<unsigned long>(kPackedSimYawSweepMs));
            KAI_Log("[INFO] [PACKED-SIM-YAW-PROBE] The probe preserves the camera-position pivot from owner kind2 row 0x%03X to avoid orbit/arc motion. Watch whether culling follows the simulated headset yaw while the game camera remains still.",
                kPackedKind2PivotRowOffset);
            KAI_Log("[INFO] [PACKED-SIM-YAW-PROBE] Safety boundary: owner+0x%04llX kind2 and its copied temp packet are always rotated for visible control. Kind1/kind3/kind9 candidate mutation and dirty-flag forcing are disabled.",
                static_cast<unsigned long long>(kPackedKind2OwnerOffset));
        }
        KAI_Log("[INFO] [PACKED-PIVOT-CENSUS] Read-only census is %s. After capture 4 it searches writable private memory near the packed owner for duplicate camera-position pivots and logs surrounding float4 rows.",
            kEnablePackedPivotSourceCensus ? "enabled" : "disabled");
        KAI_Log("[INFO] [PACKED-PIVOT-SOURCE-PROBE] Projection-style candidate yaw write probe is %s. Candidate projection mutation is disabled after BT showed no culling improvement.",
            kEnablePackedPivotSourceProjectionWriteProbe ? "enabled" : "disabled");
        KAI_Log("[INFO] [FRUSTUM-ROW-CENSUS] Read-only scan is enabled after the pivot census. It searches writable private memory for copies of kind2 frustum rows 0x090..0x0C0 and logs nearby row context.");
        KAI_Log("[INFO] [DEFERRED-DRAW-SURVEY] Read-only sampled draw stack survey is %s. It hooks deferred Draw*/DrawIndexed* callsites with sample stride %ld, captures up to %d game frames per sample, and logs compact summaries every %lu ms.",
            kEnableDeferredDrawCallsiteSurvey ? "enabled" : "disabled",
            static_cast<long>(kDeferredDrawSurveySampleStride),
            kDeferredDrawGameFramesToKeep,
            static_cast<unsigned long>(kDeferredDrawSurveySummaryMs));
        KAI_Log("[INFO] [DRAW-COMMAND-SUBMIT] Read-only command-submit survey is %s. It samples Persona5Royal.exe+0x%llX every %ld calls and buckets first command callbacks by simulated-yaw phase.",
            kEnableDrawCommandSubmitSurvey ? "enabled" : "disabled",
            static_cast<unsigned long long>(kDrawCommandSubmitOffset),
            static_cast<long>(kDrawCommandSubmitSampleStride));
        KAI_Log("[INFO] All-thread matrix-source watch is disabled after the crash-prone +0x213759 probe. Keeping read-only capture and source breadcrumbs only.");
        KAI_Log("[INFO] Low-stutter mode: post-capture hardware tracing and verbose frustum row dumps are disabled. Known leads are preserved in skip breadcrumbs.");
        KAI_Log("[INFO] Narrow CPU 0xD0 block copy hook is %s. It filters to return +0x%llX and size 0x%llX only.",
            kEnableCpuD0BlockCopyHook ? "enabled" : "disabled",
            static_cast<unsigned long long>(kCpuD0BlockCopyReturnOffset),
            static_cast<unsigned long long>(kCpuD0BlockCopySize));
        KAI_Log("[INFO] CPU 0xD0 owner snapshot is passive: it reads Src-0x%llX for 0x%llX bytes when the exact copy caller fires.",
            static_cast<unsigned long long>(kCpuD0SourceOwnerBackOffset),
            static_cast<unsigned long long>(kCpuD0SourceOwnerReadSize));
        KAI_Log("[INFO] [CPU-PACKED-COPY] logs sibling packed-block copies from return range +0x%llX..+0x%llX, including source offsets relative to the inferred owner.",
            static_cast<unsigned long long>(kCpuPackedCopyReturnMinOffset),
            static_cast<unsigned long long>(kCpuPackedCopyReturnMaxOffset));
        KAI_Log("[INFO] [PACKED-BRANCH-MAP] logs each first-seen owner-backed packed branch with owner offset, size, known submit kind, flag word/bit, submit helper, and finite float4 row count. AX confirmed owner+0x03F0 as kind 0 from flag word owner+0x0624 bit 0x1.");
        KAI_Log("[INFO] [CPU-PACKED-COPY-SRC/DST] row dumps are size-bounded to the actual copy size, including small 0x10/0x20/0x30 branches if their flags are active.");
        KAI_Log("[INFO] After four captures this build ranks owner-buffer yaw changes with [CPU-D0-OWNER-YAW]; d0Relative=0 is the start of the exact copied/uploaded block.");
        KAI_Log("[INFO] [PACKED-BLOCK-YAW] ranks yaw-changing rows independently inside each mapped packed branch, keeping read-only diagnostics focused on branch-level camera/frustum candidates.");
        KAI_Log("[INFO] [PACKED-BLOCK-CORRELATION] compares yaw-delta signatures from the exact upload block against sibling packed branches to find rows moving with the same camera/frustum signal.");
        KAI_Log("[INFO] [PACKED-CANDIDATE-SUMMARY] filters correlation results by large-motion magnitude so tiny static/config rows do not outrank real camera/frustum candidates.");
        KAI_Log("[INFO] [PACKED-PROBE-SHORTLIST] preserves the historical packed-branch ranking. Runtime mutation is limited to owner-kind2 visible control plus the runtime-derived Phase B pivot-source projection probe.");
        KAI_Log("[INFO] [PACKED-CANDIDATE-ROW] logs every finite row in kind2/kind3/kind9 with yaw score, delta magnitude, and best exact-upload correlation to identify stable row families before any probe.");
        KAI_Log("[INFO] [PACKED-PROBE-PLAN] summarizes historical row-family candidates; kind1/kind3/kind9 candidate mutation is disabled in this build.");
        KAI_Log("[INFO] [PACKED-PROBE-READINESS] gives a compact read-only go/no-go summary and suggested first-pass owner rows for a future explicitly requested probe.");
        KAI_Log("[INFO] [CPU-D0-OWNER-FOCUS] logs selected owner rows. Owner+0x00B0 is upload row 0x0000; Owner+0x0130 is upload row 0x0080.");
        if (kEnableCpuCameraCallsiteOneShot)
        {
            KAI_Log("[INFO] CPU camera callsite sampler is enabled for up to %ld one-shot samples. Passive memory scan is disabled after repeated zero-match runs.",
                static_cast<long>(kMaxCpuCameraCallsiteSamples));
        }
        else
        {
            KAI_Log("[INFO] CPU camera callsite sampler is disabled after confirming +0x1F73AC -> +0x5445A8 and after the capture-2 crash.");
            KAI_Log("[INFO] CPU destination hardware watch is disabled. This build should not arm debug registers or INT3 CPU camera breakpoints.");
        }
        LogKnownLeadDisassembly();

        InitializeCriticalSection(&gMapLock);
        InitializeCriticalSection(&gCandidateLock);
        InitializeCriticalSection(&gCpuD0Lock);
        InitializeCriticalSection(&gDrawSurveyLock);
        gSourceGuardVeh = AddVectoredExceptionHandler(1, SourceGuardVeh);
        KAI_Log("[SOURCE-GUARD-VEH] %s Handle=%p",
            gSourceGuardVeh ? "Installed" : "Failed",
            gSourceGuardVeh);
        if (gSourceGuardVeh)
            ArmCpuCameraCallsiteBreakpoint();

        const bool hooksInstalled = InstallD3D11Hooks();
        DWORD nextAutoArmAt = GetTickCount() + kAutoStartDelayMs;
        DWORD autoArmedAt = 0;
        bool autoWaitingForCapture = false;
        bool autoSequenceComplete = !hooksInstalled;
        if (!hooksInstalled)
            KAI_Log("[AUTO] Disabled because hook installation failed.");

        while (InterlockedCompareExchange(&gRunning, 1, 1) == 1)
        {
            const DWORD loopNow = GetTickCount();
            if (kEnableCpuCameraCallsiteOneShot &&
                gSourceGuardVeh &&
                InterlockedCompareExchange(&gCpuCameraCallsiteBpDone, 1, 1) == 1 &&
                InterlockedCompareExchange(&gCpuCameraCallsiteBpArmed, 0, 0) == 0 &&
                InterlockedCompareExchange(&gCpuCameraReturnBpArmed, 0, 0) == 0 &&
                InterlockedCompareExchange(&gCpuCameraCallsiteBpHits, 0, 0) < kMaxCpuCameraCallsiteSamples &&
                loopNow >= gCpuCameraCallsiteNextArmAt)
            {
                ArmCpuCameraCallsiteBreakpoint();
            }

            if (kEnableAllThreadMatrixSourceWatch &&
                InterlockedCompareExchange(&gHwWatchAllThreadsInstallRequested, 0, 0) == 1 &&
                InterlockedCompareExchange(&gHwWatchDone, 0, 0) == 0 &&
                gHwWatchAllThreadsBase)
            {
                if (InterlockedCompareExchange(&gHwWatchAllThreadsInstallRequested, 0, 1) == 1)
                {
                    SetAllOtherThreadHardwareWatchpoints(gHwWatchAllThreadsBase, true);
                    InterlockedExchange(&gHwWatchAllThreadsArmed, 1);
                }
            }

            if (kEnableAllThreadMatrixSourceWatch &&
                InterlockedCompareExchange(&gHwWatchAllThreadsArmed, 1, 1) == 1 &&
                InterlockedCompareExchange(&gHwWatchDone, 1, 1) == 1 &&
                gHwWatchAllThreadsBase)
            {
                SetAllOtherThreadHardwareWatchpoints(gHwWatchAllThreadsBase, false);
                InterlockedExchange(&gHwWatchAllThreadsArmed, 0);
                InterlockedExchange(&gHwWatchAllThreadsInstallRequested, 0);
                gHwWatchAllThreadsBase = 0;
            }

            if (InterlockedCompareExchange(&gSourceGuardNeedsRearm, 0, 0) == 1 &&
                InterlockedCompareExchange(&gSourceGuardDone, 0, 0) == 0 &&
                InterlockedCompareExchange(&gSourceGuardArmed, 0, 0) == 0 &&
                gSourceGuardTargetStart &&
                gSourceGuardTargetSize)
            {
                if (InterlockedCompareExchange(&gSourceGuardNeedsRearm, 0, 1) == 1)
                {
                    ArmSourceGuardForAddress(
                        reinterpret_cast<void*>(gSourceGuardTargetStart),
                        gSourceGuardTargetSize,
                        "AfterReadFault");
                }
            }

            if (gCaptureState == 2)
            {
                StorePendingCaptureOnControlThread();
                autoWaitingForCapture = false;

                if (gCaptureCount >= kMaxCaptures)
                {
                    if (!autoSequenceComplete)
                        KAI_Log("[AUTO] Four automatic yaw captures are complete.");
                    autoSequenceComplete = true;
                }
                else if (!autoSequenceComplete)
                {
                    nextAutoArmAt = GetTickCount() + kAutoCaptureIntervalMs;
                }
            }

            if ((GetAsyncKeyState(VK_F3) & 1) != 0)
            {
                KAI_Log("[F3] Disabled in this build. Automatic yaw capture is used instead.");
            }

            if ((GetAsyncKeyState(VK_F5) & 1) != 0)
            {
                LONG state = InterlockedCompareExchange(&gCaptureState, 1, 0);
                if (state == 0)
                {
                    ResetCandidateUploads();
                    autoWaitingForCapture = true;
                    autoArmedAt = GetTickCount();
                    KAI_Log("[F5] Manually armed one-shot capture. Automatic capture is still available.");
                }
                else
                {
                    KAI_Log("[F5] Capture is already armed or pending state=%ld", state);
                }
            }

            if ((GetAsyncKeyState(VK_F6) & 1) != 0)
            {
                ClearCaptureSequence();
                autoWaitingForCapture = false;
                autoSequenceComplete = !hooksInstalled;
                nextAutoArmAt = GetTickCount() + kAutoRetryDelayMs;
            }

            if ((GetAsyncKeyState(VK_F4) & 1) != 0)
            {
                KAI_Log("[F4] Re-running analysis on latest stored capture.");
                AnalyzeLatestCapture();
            }

            if ((GetAsyncKeyState(VK_F10) & 1) != 0)
            {
                KAI_Log("[F10] Shutdown requested.");
                InterlockedExchange(&gRunning, 0);
                break;
            }

            if (!autoSequenceComplete && gCaptureCount < kMaxCaptures)
            {
                const DWORD now = GetTickCount();
                const LONG state = InterlockedCompareExchange(&gCaptureState, 0, 0);

                if (autoWaitingForCapture && state == 1 && now - autoArmedAt >= kAutoArmTimeoutMs)
                {
                    if (InterlockedCompareExchange(&gCaptureState, 0, 1) == 1)
                    {
                        const bool finalized = FinalizeCandidateWindowOnControlThread();
                        autoWaitingForCapture = false;
                        if (!finalized)
                        {
                            nextAutoArmAt = now + kAutoRetryDelayMs;
                            KAI_Log("[AUTO] No ranked capture stored for %d/%d. Retrying in %lu ms.",
                                gCaptureCount + 1,
                                kMaxCaptures,
                                static_cast<unsigned long>(kAutoRetryDelayMs));
                        }
                    }
                }
                else if (state == 0 && now >= nextAutoArmAt)
                {
                    if (InterlockedCompareExchange(&gCaptureState, 1, 0) == 0)
                    {
                        ResetCandidateUploads();
                        autoWaitingForCapture = true;
                        autoArmedAt = now;
                        KAI_Log("[AUTO] Collecting candidates for capture %d/%d. Keep controller yaw still; simulated headset yaw probe is driving the test.",
                            gCaptureCount + 1,
                            kMaxCaptures);
                    }
                }
            }

            Sleep(15);
        }

        MH_DisableHook(MH_ALL_HOOKS);
        MH_Uninitialize();
        if (InterlockedCompareExchange(&gHwWatchAllThreadsArmed, 1, 1) == 1 && gHwWatchAllThreadsBase)
            SetAllOtherThreadHardwareWatchpoints(gHwWatchAllThreadsBase, false);
        if (InterlockedCompareExchange(&gHwWatchInstalled, 1, 1) == 1 && gHwWatchThreadId)
            SetThreadHardwareWatchpoints(gHwWatchThreadId, gHwWatchBase, false);
        if (InterlockedCompareExchange(&gCpuCameraCallsiteBpArmed, 1, 1) == 1)
            RestoreCpuCameraCallsiteBreakpoint();
        if (InterlockedCompareExchange(&gCpuCameraReturnBpArmed, 1, 1) == 1)
            RestoreCpuCameraReturnBreakpoint();
        InterlockedExchange(&gCpuCameraCallsiteBpArmed, 0);
        InterlockedExchange(&gCpuCameraCallsiteBpDone, 1);
        InterlockedExchange(&gCpuCameraReturnBpArmed, 0);
        InterlockedExchange(&gHwWatchAllThreadsInstallRequested, 0);
        InterlockedExchange(&gHwWatchAllThreadsArmed, 0);
        InterlockedExchange(&gHwWatchInstallRequested, 0);
        InterlockedExchange(&gHwWatchInstalled, 0);
        InterlockedExchange(&gHwWatchStage, 0);
        gHwWatchAllThreadsBase = 0;
        InterlockedExchange(&gSourceGuardArmed, 0);
        RestoreSourceGuardPage();
        if (gSourceGuardVeh)
        {
            RemoveVectoredExceptionHandler(gSourceGuardVeh);
            gSourceGuardVeh = nullptr;
        }
        EnterCriticalSection(&gCpuD0Lock);
        RestorePackedSimYawOwnerRowsLocked(0);
        memset(gPackedSimYawOwnerMutations, 0, sizeof(gPackedSimYawOwnerMutations));
        ResetPackedPivotSourceProjectionCandidatesLocked();
        LeaveCriticalSection(&gCpuD0Lock);
        EnterCriticalSection(&gDrawSurveyLock);
        if (gDeferredDrawCallsiteCount > 0)
            LogDeferredDrawSurveySummaryLocked("shutdown");
        if (gDrawCommandSubmitEntryCount > 0)
            LogDrawCommandSubmitSummaryLocked("shutdown");
        LeaveCriticalSection(&gDrawSurveyLock);
        DeleteCriticalSection(&gCandidateLock);
        DeleteCriticalSection(&gMapLock);
        DeleteCriticalSection(&gCpuD0Lock);
        DeleteCriticalSection(&gDrawSurveyLock);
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
        gControlThread = CreateThread(nullptr, 0, ControlThreadProc, nullptr, 0, nullptr);
    }
    else if (reason == DLL_PROCESS_DETACH)
    {
        InterlockedExchange(&gRunning, 0);
    }

    return TRUE;
}
