#include "DX11Hooks.h"
#include "MinHook.h"
#include "DebugLog.h"
#include <d3dcompiler.h>
#include <capstone/capstone.h>
#include <cmath> 
#include <atomic> 
#include <unordered_map>
#include <unordered_set>
#include <mutex>
#include <cstring>
#include <cstdint>
#include <algorithm>
#include <vector>
#include <cstdio>
#include <intrin.h>

using namespace DirectX;

#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "capstone.lib")

// Define global tracking variables
DirectX::XMFLOAT3 g_VROffset = { 0.0f, 0.0f, 0.0f };
DirectX::XMFLOAT3 g_VROrientation = { 0.0f, 0.0f, 0.0f };

// Original function pointers
Present_t oPresent = nullptr;
Map_t oMap = nullptr;
Unmap_t oUnmap = nullptr;
UpdateSubresource_t oUpdateSubresource = nullptr;
CreateBuffer_t oCreateBuffer = nullptr;
CreateVertexShader_t oCreateVertexShader = nullptr;
CreateDeferredContext_t oCreateDeferredContext = nullptr;
SetVertexShader_t oVSSetShader = nullptr;
SetConstantBuffers_t oVSSetConstantBuffers = nullptr;
SetConstantBuffers_t oPSSetConstantBuffers = nullptr;
SetConstantBuffers_t oGSSetConstantBuffers = nullptr;
SetConstantBuffers_t oHSSetConstantBuffers = nullptr;
SetConstantBuffers_t oDSSetConstantBuffers = nullptr;
SetConstantBuffers_t oCSSetConstantBuffers = nullptr;
SetShaderResources_t oVSSetShaderResources = nullptr;
SetShaderResources_t oPSSetShaderResources = nullptr;
SetShaderResources_t oGSSetShaderResources = nullptr;
SetShaderResources_t oHSSetShaderResources = nullptr;
SetShaderResources_t oDSSetShaderResources = nullptr;
SetShaderResources_t oCSSetShaderResources = nullptr;
CopyResource_t oCopyResource = nullptr;
CopySubresourceRegion_t oCopySubresourceRegion = nullptr;
ExecuteCommandList_t oExecuteCommandList = nullptr;

UpdateSubresource_t oDeferredUpdateSubresource = nullptr;
SetVertexShader_t oDeferredVSSetShader = nullptr;
SetConstantBuffers_t oDeferredVSSetConstantBuffers = nullptr;
SetConstantBuffers_t oDeferredPSSetConstantBuffers = nullptr;
SetConstantBuffers_t oDeferredGSSetConstantBuffers = nullptr;
SetConstantBuffers_t oDeferredHSSetConstantBuffers = nullptr;
SetConstantBuffers_t oDeferredDSSetConstantBuffers = nullptr;
SetConstantBuffers_t oDeferredCSSetConstantBuffers = nullptr;
SetShaderResources_t oDeferredVSSetShaderResources = nullptr;
SetShaderResources_t oDeferredPSSetShaderResources = nullptr;
SetShaderResources_t oDeferredGSSetShaderResources = nullptr;
SetShaderResources_t oDeferredHSSetShaderResources = nullptr;
SetShaderResources_t oDeferredDSSetShaderResources = nullptr;
SetShaderResources_t oDeferredCSSetShaderResources = nullptr;
CopyResource_t oDeferredCopyResource = nullptr;
CopySubresourceRegion_t oDeferredCopySubresourceRegion = nullptr;

typedef void(WINAPI* Draw_t)(ID3D11DeviceContext* pContext, UINT VertexCount, UINT StartVertexLocation);
typedef void(WINAPI* DrawIndexed_t)(ID3D11DeviceContext* pContext, UINT IndexCount, UINT StartIndexLocation, INT BaseVertexLocation);
typedef void(WINAPI* DrawInstanced_t)(ID3D11DeviceContext* pContext, UINT VertexCountPerInstance, UINT InstanceCount, UINT StartVertexLocation, UINT StartInstanceLocation);
typedef void(WINAPI* DrawIndexedInstanced_t)(ID3D11DeviceContext* pContext, UINT IndexCountPerInstance, UINT InstanceCount, UINT StartIndexLocation, INT BaseVertexLocation, UINT StartInstanceLocation);
typedef uintptr_t(__fastcall* ParentSubmit_t)(int kind, void* source, unsigned int size);
typedef uintptr_t(__fastcall* ParentSubmitProducer_t)(void* manager, void* entry);
typedef void* (__fastcall* CopyToUpload_t)(void* dst, const void* src, size_t size);

Draw_t oDraw = nullptr;
DrawIndexed_t oDrawIndexed = nullptr;
DrawInstanced_t oDrawInstanced = nullptr;
DrawIndexedInstanced_t oDrawIndexedInstanced = nullptr;

Draw_t oDeferredDraw = nullptr;
DrawIndexed_t oDeferredDrawIndexed = nullptr;
DrawInstanced_t oDeferredDrawInstanced = nullptr;
DrawIndexedInstanced_t oDeferredDrawIndexedInstanced = nullptr;
ParentSubmit_t oParentSubmit = nullptr;
ParentSubmitProducer_t oParentSubmitProducer = nullptr;
ParentSubmitProducer_t oParentSubmitProducerSibling21F900 = nullptr;
ParentSubmitProducer_t oParentSubmitProducerSibling220CF0 = nullptr;
ParentSubmitProducer_t oParentSubmitProducerSibling2212A0 = nullptr;
ParentSubmitProducer_t oParentSubmitProducerSibling21F7C0 = nullptr;
CopyToUpload_t oCopyToUpload = nullptr;

// Global Thread-Safe Resource Registry for Map/Unmap tracking
std::unordered_map<ID3D11Resource*, D3D11_MAPPED_SUBRESOURCE> g_MappedResources;
std::mutex g_MapMutex;
std::unordered_set<ID3D11Buffer*> g_SeenConstantBuffers;
std::mutex g_SeenConstantBufferMutex;
static constexpr uint32_t kTrackedVS0 = 1u << 0;
static constexpr uint32_t kTrackedPS0 = 1u << 1;
static constexpr uint32_t kTrackedPS13 = 1u << 2;

std::unordered_map<uintptr_t, uint32_t> g_TrackedInterestingBuffers;
std::mutex g_TrackedInterestingBufferMutex;
std::unordered_map<uintptr_t, std::vector<BYTE>> g_LastConstantBufferUploads;
std::mutex g_LastConstantBufferUploadMutex;
std::unordered_set<uintptr_t> g_SurveyDumpedBuffers;
std::mutex g_SurveyDumpedBufferMutex;
std::unordered_set<uintptr_t> g_SeenDrawBindings;
std::mutex g_SeenDrawBindingMutex;
std::unordered_set<void*> g_HookedTargets;
std::mutex g_HookedTargetMutex;

struct ConstantBufferBinding {
    char stage[16];
    UINT slot;
};

enum class MatrixLayout;

struct CandidateRankStats {
    char stage[16];
    uintptr_t buffer;
    UINT slot;
    UINT size;
    UINT offset;
    int updates;
    int nonIdentity;
    int identity;
    int distinctTransforms;
    int firstFrame;
    int lastFrame;
    bool haveLastMatrix;
    MatrixLayout lastLayout;
    char lastKind[32];
    XMFLOAT4X4 lastMatrix;
};

struct CandidateNearMissSnapshot {
    CandidateRankStats stats;
    float score;
    float stability;
    float nonIdentityRatio;
    float distinctPerFrame;
    float updatesPerFrame;
    int frameSpan;
};

struct ParentSubmitBranchRankStats {
    int kind;
    uintptr_t returnOffset;
    UINT size;
    UINT offset;
    int updates;
    int nonIdentity;
    int identity;
    int distinctTransforms;
    int firstFrame;
    int lastFrame;
    bool haveLastMatrix;
    MatrixLayout lastLayout;
    char lastKind[32];
    XMFLOAT4X4 lastMatrix;
};

struct SiblingProducerWideRankStats {
    uintptr_t functionOffset;
    UINT offset;
    int regionKind;
    int updates;
    int nonIdentity;
    int identity;
    int distinctTransforms;
    int firstFrame;
    int lastFrame;
    bool haveLastMatrix;
    MatrixLayout lastLayout;
    char label[32];
    char region[16];
    char lastKind[32];
    XMFLOAT4X4 lastMatrix;
};

struct VertexShaderInfo {
    uint64_t bytecodeHash;
    bool reflected;
    bool hasCB2;
    UINT cbufferCount;
    UINT boundResourceCount;
    UINT cb2Size;
    char cb2Name[64];
};

struct DeferredContextVSState {
    ID3D11VertexShader* shader;
    ID3D11Buffer* constantBuffers[16];
};

std::unordered_map<uintptr_t, ConstantBufferBinding> g_LastConstantBufferBindings;
std::mutex g_LastConstantBufferBindingMutex;
std::unordered_map<uint64_t, CandidateRankStats> g_CandidateRankStats;
std::mutex g_CandidateRankMutex;
std::unordered_map<uint64_t, ParentSubmitBranchRankStats> g_ParentSubmitBranchRankStats;
std::mutex g_ParentSubmitBranchRankMutex;
std::unordered_map<uint64_t, SiblingProducerWideRankStats> g_SiblingProducerWideRankStats;
std::unordered_map<uint64_t, int> g_SiblingProducerWideRankLastScanFrame;
std::mutex g_SiblingProducerWideRankMutex;
std::unordered_map<uintptr_t, int> g_SiblingProducerWriteProbeLastFrame;
std::mutex g_SiblingProducerWriteProbeMutex;
std::mutex g_CopyToUploadManagerSourceWriteProbeMutex;
int g_CopyToUploadManagerSourceWriteProbeLastLoggedFrame = -1;
int g_CopyToUploadManagerSourceWriteProbeLastLoggedPhase = -1;
std::unordered_map<uintptr_t, VertexShaderInfo> g_VertexShaderInfo;
std::mutex g_VertexShaderInfoMutex;
std::unordered_map<uintptr_t, DeferredContextVSState> g_DeferredVSState;
std::mutex g_DeferredVSStateMutex;
std::unordered_set<uintptr_t> g_RuntimeCallerDisasmLogged;
std::mutex g_RuntimeCallerDisasmMutex;
std::mutex g_TargetCameraSampleMutex;
bool g_TargetCameraHaveLastSample = false;
int g_TargetCameraLastLoggedFrame = -1;
XMFLOAT4X4 g_TargetCameraLastSample = {};
std::mutex g_TargetUploadSourceMutex;
bool g_TargetUploadHaveLastSample = false;
uintptr_t g_TargetUploadLastSrcBase = 0;
uintptr_t g_TargetUploadLastSrcMatrix = 0;
XMFLOAT4X4 g_TargetUploadLastSample = {};
std::mutex g_TargetSourceGuardMutex;
PVOID g_TargetSourceVehHandle = nullptr;
uintptr_t g_TargetSourceGuardPage = 0;
uintptr_t g_TargetSourceGuardMatrix = 0;
SIZE_T g_TargetSourceGuardPageSize = 0;
DWORD g_TargetSourceGuardProtect = 0;
bool g_TargetSourceGuardArmed = false;
uintptr_t g_TargetSourceLastLoggedRip = 0;
uintptr_t g_TargetSourceLastLoggedMatrix = 0;
int g_TargetSourceLastLoggedFrame = -1;
uintptr_t g_TargetUpstreamGuardPage = 0;
uintptr_t g_TargetUpstreamGuardMatrix = 0;
SIZE_T g_TargetUpstreamGuardPageSize = 0;
DWORD g_TargetUpstreamGuardProtect = 0;
bool g_TargetUpstreamGuardArmed = false;
uintptr_t g_TargetUpstreamLastCandidateMatrix = 0;
uintptr_t g_TargetUpstreamPendingMatrix = 0;
uintptr_t g_TargetUpstreamPendingBase = 0;
uintptr_t g_TargetUpstreamPendingCopyRip = 0;

// Thread-safe diagnostic logging counters
static std::atomic<int> s_EntryPresentCount(0);
static std::atomic<int> s_EntryMapCount(0);
static std::atomic<int> s_EntryUnmapCount(0);
static std::atomic<int> s_EntryUpdateCount(0);
static std::atomic<int> s_BufferLogCount(0);
static std::atomic<int> s_MatchLogCount(0);
static std::atomic<int> s_UpdateDumpCount(0); // Track up to 10 distinct UpdateSubresource dumps
static std::atomic<int> s_MapDumpCount(0);    // Track up to 10 distinct Map dumps
static std::atomic<int> s_BufferDescLogCount(0);
static std::atomic<int> s_CandidateLogCount(0);
static std::atomic<int> s_CreateBufferLogCount(0);
static std::atomic<int> s_BoundCBLogCount(0);
static std::atomic<int> s_TrackedCBDumpLogCount(0);
static std::atomic<int> s_TrackedCBTrackLogCount(0);
static std::atomic<int> s_DrawSurveyCallCount(0);
static std::atomic<int> s_DrawBindingLogCount(0);
static std::atomic<int> s_DrawSurveyDumpCount(0);
static std::atomic<int> s_PresentFrameCount(0);
static std::atomic<int> s_ActivePresentFrameCount(0);
static std::atomic<int> s_UpdateBoxLogCount(0);
static std::atomic<HWND> s_GameWindow(nullptr);
static std::atomic<int> s_DrawSurveySampleLogCount(0);
static std::atomic<ULONGLONG> s_ScanStartTick(0);
static std::atomic<bool> s_ScanDelayLogged(false);
static std::atomic<bool> s_ScanStartedLogged(false);
static std::atomic<int> s_CreateDeferredContextLogCount(0);
static std::atomic<int> s_ExecuteCommandListLogCount(0);
static std::atomic<int> s_DeferredHookLogCount(0);
static std::atomic<int> s_DeferredDrawLogCount(0);
static std::atomic<int> s_ShaderResourceLogCount(0);
static std::atomic<int> s_CopyResourceLogCount(0);
static std::atomic<int> s_LargeMappedScanLogCount(0);
static std::atomic<int> s_LargeCopyPropagationCount(0);
static std::atomic<int> s_TargetCameraLogCount(0);
static std::atomic<int> s_TargetUploadSourceLogCount(0);
static std::atomic<int> s_TargetSourceGuardLogCount(0);
static std::atomic<int> s_TargetSourceWriteLogCount(0);
static std::atomic<int> s_TargetSourceCopyCandidateLogCount(0);
static std::atomic<int> s_TargetSourceCallerStateLogCount(0);
static std::atomic<int> s_TargetSourceParentStackLogCount(0);
static std::atomic<int> s_TargetSourceMatrixSampleLogCount(0);
static std::atomic<int> s_TargetSourceNeighborhoodLogCount(0);
static std::atomic<int> s_TargetSourceWriteProbeLogCount(0);
static std::atomic<int> s_TargetSourceReadTraceLogCount(0);
static std::atomic<int> s_TargetSourceReadTraceFaultCount(0);
static std::atomic<int> s_ParentSubmitLogCount(0);
static std::atomic<int> s_ParentSubmitDetailLogCount(0);
static std::atomic<int> s_ParentSubmitBranchLogCount(0);
static std::atomic<int> s_ParentSubmitBranchRankLogCount(0);
static std::atomic<int> s_ParentSubmitKind2WriteProbeLogCount(0);
static std::atomic<int> s_ParentSubmitProducerLogCount(0);
static std::atomic<int> s_ParentSubmitSibling21F900LogCount(0);
static std::atomic<int> s_ParentSubmitSibling220CF0LogCount(0);
static std::atomic<int> s_ParentSubmitSibling2212A0LogCount(0);
static std::atomic<int> s_ParentSubmitSibling21F7C0LogCount(0);
static std::atomic<int> s_CopyToUploadDirectLogCount(0);
static std::atomic<int> s_CopyToUploadUpstreamWriteLogCount(0);
static std::atomic<int> s_CopyToUploadManagerSourceWriteProbeLogCount(0);
static std::atomic<int> s_CopyToUploadManagerSourceWriteProbeFirstFrame(0);
static std::atomic<uintptr_t> s_CopyToUploadKnownUpstreamBase(0);
static std::atomic<int> s_SiblingProducerWideRankLogCount(0);
static std::atomic<int> s_SiblingProducerWriteProbeLogCount(0);
static std::atomic<int> s_RejectedVisibleProbeLogCount(0);
static std::atomic<int> s_TargetUpstreamGuardLogCount(0);
static std::atomic<int> s_TargetUpstreamAccessTraceLogCount(0);
static std::atomic<int> s_TargetUpstreamWriteLogCount(0);
static std::atomic<int> s_TargetLeadWriteLogCount(0);
static std::atomic<int> s_CandidateRankLogCount(0);
static std::atomic<int> s_CandidateNearMissLogCount(0);
static std::atomic<int> s_CandidateNearMissTick(0);
static std::atomic<int> s_CreateVertexShaderLogCount(0);
static std::atomic<int> s_VSSetShaderLogCount(0);
static std::atomic<int> s_DeferredDrawStateLogCount(0);
static std::atomic<bool> s_CameraWriterDisasmLogged(false);

// Keep this pass diagnostic-only. Flip after the log identifies a stable camera buffer/offset.
static constexpr bool kEnableMatrixModification = false;
static constexpr bool kEnableTargetLeadDiagnostics = false;
static constexpr bool kEnableTargetLeadWriteProbe = false;
static constexpr bool kEnableTargetUpstreamGuard = false;
static constexpr bool kEnableTargetUpstreamOneShotAccessTrace = false;
static constexpr bool kEnableTargetSourceWriteProbe = false;
static constexpr bool kEnableTargetSourceReadTrace = true;
static constexpr bool kRejectTargetLeadAfterNoVisibleMotion = true;
static constexpr bool kTraceRejectedTargetLeadSourceChain = true;
static constexpr bool kEnableParentSubmitHook = true;
static constexpr bool kEnableParentSubmitProducerHook = true;
static constexpr bool kEnableParentSubmitSiblingProducerHooks = true;
static constexpr bool kEnableCopyToUploadDirectHook = true;
static constexpr bool kEnableParentSubmitKind2WriteProbe = false;
static constexpr bool kEnableSiblingProducerWriteProbe = false;
static constexpr bool kEnableCopyToUploadManagerSourceWriteProbe = true;
static constexpr float kTargetLeadWriteProbeOffset = 500.0f;
static constexpr int kTargetLeadWriteProbeFlipFrames = 30;
static constexpr float kTargetSourceWriteProbeOffset = 500.0f;
static constexpr int kTargetSourceWriteProbeFlipFrames = 30;
static constexpr float kParentSubmitKind2WriteProbeOffset = 2000.0f;
static constexpr int kParentSubmitKind2WriteProbeFlipFrames = 5;
static constexpr float kSiblingProducerWriteProbeOffset = 1200.0f;
static constexpr int kSiblingProducerWriteProbeFlipFrames = 30;
static constexpr float kCopyToUploadManagerSourceWriteProbeOffset = 1200.0f;
static constexpr int kCopyToUploadManagerSourceWriteProbeFlipFrames = 30;
static constexpr int kCopyToUploadManagerSourceWriteProbePhaseFrames = 180;
static constexpr int kMaxBufferDescLogs = 24;
static constexpr int kMaxCandidateLogs = 24;
static constexpr int kMaxCreateBufferLogs = 48;
static constexpr int kMaxBoundCBLogs = 48;
static constexpr int kMaxTrackedCBDumpsPerBuffer = 4;
static constexpr int kMaxTrackedCBDumpRegisters = 96;
static constexpr int kMaxDrawSurveyFrames = 90;
static constexpr int kMaxDrawSurveysPerFrame = 8;
static constexpr int kMaxDrawBindingLogs = 32;
static constexpr int kMaxDrawSurveyDumps = 8;
static constexpr int kMaxDrawSurveyRegisters = 96;
static constexpr int kMaxUpdateBoxLogs = 24;
static constexpr int kMaxDrawSurveySampleLogs = 24;
static constexpr ULONGLONG kPostInjectionScanDelayMs = 3000;
static constexpr int kMaxDeferredContextLogs = 32;
static constexpr int kMaxExecuteCommandListLogs = 24;
static constexpr int kMaxDeferredHookLogs = 32;
static constexpr int kMaxDeferredDrawLogs = 16;
static constexpr int kMaxShaderResourceLogs = 48;
static constexpr int kMaxCopyResourceLogs = 32;
static constexpr int kMaxLargeMappedScanLogs = 12;
static constexpr int kMaxLargeCopyPropagations = 12;
static constexpr int kMaxTargetCameraLogs = 24;
static constexpr int kMaxTargetUploadSourceLogs = 16;
static constexpr int kMaxTargetSourceGuardLogs = 24;
static constexpr int kMaxTargetSourceWriteLogs = 16;
static constexpr int kMaxTargetSourceCopyCandidateLogs = 16;
static constexpr int kMaxTargetSourceCallerStateLogs = 16;
static constexpr int kMaxTargetSourceParentStackLogs = 8;
static constexpr int kTargetSourceParentStackScanBytes = 0x180;
static constexpr int kMaxTargetSourceMatrixSampleLogs = 16;
static constexpr int kMaxTargetSourceNeighborhoodLogs = 8;
static constexpr int kMaxTargetSourceNeighborhoodCandidatesPerLog = 24;
static constexpr int kMaxTargetSourceWriteProbeLogs = 48;
static constexpr int kMaxTargetSourceReadTraceLogs = 24;
static constexpr int kMaxTargetSourceReadTraceFaults = 96;
static constexpr int kMaxParentSubmitLogs = 32;
static constexpr int kMaxParentSubmitDetailLogs = 6;
static constexpr int kMaxParentSubmitBranchLogs = 24;
static constexpr int kMaxParentSubmitBranchRankLogs = 24;
static constexpr int kMaxParentSubmitKind2WriteProbeLogs = 64;
static constexpr int kMaxParentSubmitProducerLogs = 16;
static constexpr int kMaxParentSubmitSiblingProducerLogs = 12;
static constexpr int kMaxCopyToUploadDirectLogs = 24;
static constexpr int kMaxCopyToUploadUpstreamWriteLogs = 24;
static constexpr int kMaxCopyToUploadManagerSourceWriteProbeLogs = 64;
static constexpr int kMaxSiblingProducerWideRankLogs = 24;
static constexpr int kMaxSiblingProducerWriteProbeLogs = 64;
static constexpr UINT kSiblingProducerWideRankScanBytes = 0x800;
static constexpr int kMaxRejectedVisibleProbeLogs = 4;
static constexpr int kMaxTargetUpstreamGuardLogs = 24;
static constexpr int kMaxTargetUpstreamAccessTraceLogs = 12;
static constexpr int kMaxTargetUpstreamWriteLogs = 48;
static constexpr int kMaxTargetLeadWriteLogs = 48;
static constexpr int kMaxCandidateRankLogs = 80;
static constexpr int kMaxCandidateNearMissSummaries = 12;
static constexpr int kCandidateNearMissSummaryIntervalUploads = 64;
static constexpr int kCandidateNearMissTopCount = 6;
static constexpr int kMaxCreateVertexShaderLogs = 48;
static constexpr int kMaxVSSetShaderLogs = 40;
static constexpr int kMaxDeferredDrawStateLogs = 24;
static constexpr UINT kMaxCachedBufferBytes = 262144;
static constexpr UINT kMaxMatrixScanBytes = 262144;
static constexpr UINT kMaxLargeMappedBufferBytes = 16u * 1024u * 1024u;
static constexpr UINT kMaxLargeMappedBufferScanBytes = 16u * 1024u * 1024u;

enum class MatrixLayout {
    RowMajor,
    ColumnMajor
};

bool IsValidViewMatrix(const XMFLOAT4X4& mat);
bool IsIdentityMatrix(const XMFLOAT4X4& m);
bool TryClassifyMatrix(const XMFLOAT4X4& raw, MatrixLayout& layout, const char*& kind, XMFLOAT4X4& normalized);
void ScanBufferForMatrixCandidates(const char* source, ID3D11Resource* resource, const void* data, const D3D11_BUFFER_DESC& desc, UINT maxScanBytes = kMaxMatrixScanBytes);
bool TryGetCachedBufferUpload(ID3D11Buffer* buffer, std::vector<BYTE>& upload);
void DumpSurveyConstantBufferRegisters(const char* label, ID3D11Buffer* buffer, const void* data, const D3D11_BUFFER_DESC& desc);
void InspectLargeMappedBufferUpload(ID3D11Buffer* buffer, const void* data, const D3D11_BUFFER_DESC& desc);
void LogTargetCameraBufferUpdate(ID3D11Buffer* buffer, const void* data, const D3D11_BUFFER_DESC& desc, const D3D11_BOX* dstBox);
void LogTargetLeadUploadSource(ID3D11Buffer* buffer, const void* srcData, const D3D11_BUFFER_DESC& desc, const D3D11_BOX* dstBox, UINT srcRowPitch, UINT srcDepthPitch);
bool IsTargetLeadFullUpload(ID3D11Buffer* buffer, const void* srcData, const D3D11_BUFFER_DESC& desc, const D3D11_BOX* dstBox);
void TemporarilyDisarmTargetSourceGuard(uintptr_t matrixAddress);
void ArmTargetSourceGuardAfterUpload(uintptr_t matrixAddress);
void ArmTargetUpstreamGuardLocked(uintptr_t matrixAddress, uintptr_t sourceBase, uintptr_t copyRip);
LONG CALLBACK TargetSourceGuardVeh(PEXCEPTION_POINTERS exceptionInfo);
bool RecordDeferredConstantBufferCandidateRanking(ID3D11Buffer* buffer, const void* data, const D3D11_BUFFER_DESC& desc);
bool TryApplyTargetLeadWriteProbe(ID3D11Buffer* buffer, BYTE* writableData, const D3D11_BUFFER_DESC& desc);
void RememberDeferredVSContextBindings(ID3D11DeviceContext* context, UINT startSlot, UINT numBuffers, ID3D11Buffer* const* buffers);
void RememberDeferredVSShader(ID3D11DeviceContext* context, ID3D11VertexShader* shader);
bool TryGetVertexShaderInfo(ID3D11VertexShader* shader, VertexShaderInfo& info);
float MatrixTranslationDistance(const XMFLOAT4X4& a, const XMFLOAT4X4& b);
float MatrixRotationDelta(const XMFLOAT4X4& a, const XMFLOAT4X4& b);
bool IsDistinctTransform(const XMFLOAT4X4& a, const XMFLOAT4X4& b);
HRESULT WINAPI hkCreateVertexShader(ID3D11Device* pDevice, const void* pShaderBytecode, SIZE_T BytecodeLength, ID3D11ClassLinkage* pClassLinkage, ID3D11VertexShader** ppVertexShader);
void WINAPI hkVSSetShader(ID3D11DeviceContext* pContext, ID3D11VertexShader* pVertexShader, ID3D11ClassInstance* const* ppClassInstances, UINT NumClassInstances);
void WINAPI hkDeferredVSSetShader(ID3D11DeviceContext* pContext, ID3D11VertexShader* pVertexShader, ID3D11ClassInstance* const* ppClassInstances, UINT NumClassInstances);
void WINAPI hkDeferredUpdateSubresource(ID3D11DeviceContext* pContext, ID3D11Resource* pDstResource, UINT DstSubresource, const D3D11_BOX* pDstBox, const void* pSrcData, UINT SrcRowPitch, UINT SrcDepthPitch);
void WINAPI hkDeferredVSSetConstantBuffers(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumBuffers, ID3D11Buffer* const* ppConstantBuffers);
void WINAPI hkDeferredPSSetConstantBuffers(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumBuffers, ID3D11Buffer* const* ppConstantBuffers);
void WINAPI hkDeferredGSSetConstantBuffers(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumBuffers, ID3D11Buffer* const* ppConstantBuffers);
void WINAPI hkDeferredHSSetConstantBuffers(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumBuffers, ID3D11Buffer* const* ppConstantBuffers);
void WINAPI hkDeferredDSSetConstantBuffers(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumBuffers, ID3D11Buffer* const* ppConstantBuffers);
void WINAPI hkDeferredCSSetConstantBuffers(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumBuffers, ID3D11Buffer* const* ppConstantBuffers);
void WINAPI hkVSSetShaderResources(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumViews, ID3D11ShaderResourceView* const* ppShaderResourceViews);
void WINAPI hkPSSetShaderResources(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumViews, ID3D11ShaderResourceView* const* ppShaderResourceViews);
void WINAPI hkGSSetShaderResources(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumViews, ID3D11ShaderResourceView* const* ppShaderResourceViews);
void WINAPI hkHSSetShaderResources(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumViews, ID3D11ShaderResourceView* const* ppShaderResourceViews);
void WINAPI hkDSSetShaderResources(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumViews, ID3D11ShaderResourceView* const* ppShaderResourceViews);
void WINAPI hkCSSetShaderResources(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumViews, ID3D11ShaderResourceView* const* ppShaderResourceViews);
void WINAPI hkDeferredVSSetShaderResources(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumViews, ID3D11ShaderResourceView* const* ppShaderResourceViews);
void WINAPI hkDeferredPSSetShaderResources(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumViews, ID3D11ShaderResourceView* const* ppShaderResourceViews);
void WINAPI hkDeferredGSSetShaderResources(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumViews, ID3D11ShaderResourceView* const* ppShaderResourceViews);
void WINAPI hkDeferredHSSetShaderResources(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumViews, ID3D11ShaderResourceView* const* ppShaderResourceViews);
void WINAPI hkDeferredDSSetShaderResources(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumViews, ID3D11ShaderResourceView* const* ppShaderResourceViews);
void WINAPI hkDeferredCSSetShaderResources(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumViews, ID3D11ShaderResourceView* const* ppShaderResourceViews);
void WINAPI hkCopyResource(ID3D11DeviceContext* pContext, ID3D11Resource* pDstResource, ID3D11Resource* pSrcResource);
void WINAPI hkCopySubresourceRegion(ID3D11DeviceContext* pContext, ID3D11Resource* pDstResource, UINT DstSubresource, UINT DstX, UINT DstY, UINT DstZ, ID3D11Resource* pSrcResource, UINT SrcSubresource, const D3D11_BOX* pSrcBox);
void WINAPI hkDeferredCopyResource(ID3D11DeviceContext* pContext, ID3D11Resource* pDstResource, ID3D11Resource* pSrcResource);
void WINAPI hkDeferredCopySubresourceRegion(ID3D11DeviceContext* pContext, ID3D11Resource* pDstResource, UINT DstSubresource, UINT DstX, UINT DstY, UINT DstZ, ID3D11Resource* pSrcResource, UINT SrcSubresource, const D3D11_BOX* pSrcBox);
void WINAPI hkDeferredDraw(ID3D11DeviceContext* pContext, UINT VertexCount, UINT StartVertexLocation);
void WINAPI hkDeferredDrawIndexed(ID3D11DeviceContext* pContext, UINT IndexCount, UINT StartIndexLocation, INT BaseVertexLocation);
void WINAPI hkDeferredDrawInstanced(ID3D11DeviceContext* pContext, UINT VertexCountPerInstance, UINT InstanceCount, UINT StartVertexLocation, UINT StartInstanceLocation);
void WINAPI hkDeferredDrawIndexedInstanced(ID3D11DeviceContext* pContext, UINT IndexCountPerInstance, UINT InstanceCount, UINT StartIndexLocation, INT BaseVertexLocation, UINT StartInstanceLocation);
void LogKnownCameraWriterDisassembly();
void LogRuntimeCallerDisassembly(const char* label, uintptr_t returnAddress);

const char* UsageName(D3D11_USAGE usage) {
    switch (usage) {
    case D3D11_USAGE_DEFAULT: return "DEFAULT";
    case D3D11_USAGE_IMMUTABLE: return "IMMUTABLE";
    case D3D11_USAGE_DYNAMIC: return "DYNAMIC";
    case D3D11_USAGE_STAGING: return "STAGING";
    default: return "UNKNOWN";
    }
}


// ------------------------------------------------------------------
// Camera Scanner Implementation
// ------------------------------------------------------------------
void CameraScanner::SetState(ScanState newState) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (newState == ScanState::CAPTURE_BASELINE) {
        m_candidates.clear();
        KAI_Log("[Scanner] Pool cleared. Capturing new baseline...");
    }
    m_state = newState;
}

ScanState CameraScanner::GetState() {
    return m_state;
}

void CameraScanner::ProcessMatrix(uintptr_t resourceAddress, UINT offset, const DirectX::XMFLOAT4X4& currentMatrix) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_state != ScanState::CAPTURE_BASELINE) return;

    uint64_t key = (static_cast<uint64_t>(resourceAddress) << 32) | offset;

    if (m_candidates.find(key) == m_candidates.end()) {
        ScannerCandidate candidate;
        candidate.baselineMatrix = currentMatrix;
        candidate.baselineTranslation[0] = currentMatrix._41;
        candidate.baselineTranslation[1] = currentMatrix._42;
        candidate.baselineTranslation[2] = currentMatrix._43;
        candidate.isActive = true;

        m_candidates[key] = candidate;
    }
}

void CameraScanner::FilterCandidates(int movementAxis, float expectedDirection) {
    std::lock_guard<std::mutex> lock(m_mutex);
    int survived = 0;
    int eliminated = 0;

    for (auto& pair : m_candidates) {
        if (!pair.second.isActive) continue;

        uintptr_t address = (pair.first >> 32) + (pair.first & 0xFFFFFFFF);
        DirectX::XMFLOAT4X4 currentMatrix;

        if (!TryReadMemoryBytes(address, &currentMatrix, sizeof(currentMatrix))) {
            pair.second.isActive = false;
            eliminated++;
            continue;
        }

        float currentTranslation[3] = { currentMatrix._41, currentMatrix._42, currentMatrix._43 };
        float delta = currentTranslation[movementAxis] - pair.second.baselineTranslation[movementAxis];

        if ((expectedDirection > 0 && delta < 0.01f) ||
            (expectedDirection < 0 && delta > -0.01f) ||
            fabsf(delta) > 50.0f) {

            pair.second.isActive = false;
            eliminated++;
        }
        else {
            survived++;
            pair.second.baselineTranslation[0] = currentTranslation[0];
            pair.second.baselineTranslation[1] = currentTranslation[1];
            pair.second.baselineTranslation[2] = currentTranslation[2];
        }
    }
    KAI_Log("[Scanner] Filter applied. Eliminated: %d, Survived: %d", eliminated, survived);
}

void CameraScanner::DumpSurvivingCandidates() {
    std::lock_guard<std::mutex> lock(m_mutex);
    KAI_Log("[Scanner] --- SURVIVING CANDIDATES ---");
    for (const auto& pair : m_candidates) {
        if (pair.second.isActive) {
            uintptr_t buffer = pair.first >> 32;
            UINT offset = pair.first & 0xFFFFFFFF;
            KAI_Log("[Scanner] Surviving Matrix at Buffer: %p, Offset: 0x%X", reinterpret_cast<void*>(buffer), offset);
        }
    }
    KAI_Log("[Scanner] ------------------------------");
}

uintptr_t CameraScanner::GetBestCandidateAddress() {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& pair : m_candidates) {
        if (pair.second.isActive) {
            uintptr_t buffer = pair.first >> 32;
            UINT offset = pair.first & 0xFFFFFFFF;
            return buffer + offset;
        }
    }
    return 0;
}

const char* LayoutName(MatrixLayout layout) {
    return layout == MatrixLayout::ColumnMajor ? "ColumnMajor" : "RowMajor";
}

void ArmPostInjectionScanDelay() {
    s_ScanStartTick.store(GetTickCount64() + kPostInjectionScanDelayMs);
    s_ScanDelayLogged.store(false);
    s_ScanStartedLogged.store(false);
}

bool IsScanDelayElapsed() {
    ULONGLONG startTick = s_ScanStartTick.load();
    if (startTick == 0) {
        ArmPostInjectionScanDelay();
        startTick = s_ScanStartTick.load();
    }

    const ULONGLONG now = GetTickCount64();
    if (now < startTick) {
        bool expected = false;
        if (s_ScanDelayLogged.compare_exchange_strong(expected, true)) {
            KAI_Log("[VR Mod] Scan delay armed for %llu ms after injection/hook initialization.",
                kPostInjectionScanDelayMs);
        }
        return false;
    }

    bool expected = false;
    if (s_ScanStartedLogged.compare_exchange_strong(expected, true)) {
        KAI_Log("[VR Mod] Scan delay elapsed. Starting camera-buffer diagnostics.");
    }
    return true;
}

bool CreateTrackedHook(void* target, LPVOID detour, LPVOID* original, bool enableNow) {
    if (!target || !detour || !original) {
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(g_HookedTargetMutex);
        if (g_HookedTargets.find(target) != g_HookedTargets.end()) {
            return true;
        }
    }

    MH_STATUS status = MH_CreateHook(target, detour, original);
    if (status != MH_OK && status != MH_ERROR_ALREADY_CREATED) {
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(g_HookedTargetMutex);
        g_HookedTargets.insert(target);
    }

    if (enableNow && MH_EnableHook(target) != MH_OK) {
        return false;
    }

    return true;
}

SIZE_T GetSystemPageSize() {
    static SIZE_T pageSize = 0;
    if (pageSize == 0) {
        SYSTEM_INFO info = {};
        GetSystemInfo(&info);
        pageSize = info.dwPageSize ? info.dwPageSize : 4096;
    }
    return pageSize;
}

uintptr_t PageBaseForAddress(uintptr_t address) {
    const SIZE_T pageSize = GetSystemPageSize();
    return address & ~(static_cast<uintptr_t>(pageSize) - 1);
}

bool IsGuardablePageProtection(DWORD protect) {
    const DWORD baseProtect = protect & 0xFF;
    return baseProtect != PAGE_NOACCESS && baseProtect != PAGE_EXECUTE;
}

bool IsWritablePageProtection(DWORD protect) {
    const DWORD baseProtect = protect & 0xFF;
    return baseProtect == PAGE_READWRITE ||
        baseProtect == PAGE_WRITECOPY ||
        baseProtect == PAGE_EXECUTE_READWRITE ||
        baseProtect == PAGE_EXECUTE_WRITECOPY;
}

bool IsReadablePageProtection(DWORD protect) {
    if (protect & PAGE_GUARD) {
        return false;
    }

    const DWORD baseProtect = protect & 0xFF;
    return baseProtect == PAGE_READONLY ||
        baseProtect == PAGE_READWRITE ||
        baseProtect == PAGE_WRITECOPY ||
        baseProtect == PAGE_EXECUTE_READ ||
        baseProtect == PAGE_EXECUTE_READWRITE ||
        baseProtect == PAGE_EXECUTE_WRITECOPY;
}

bool IsExecutablePageProtection(DWORD protect) {
    if (protect & PAGE_GUARD) {
        return false;
    }

    const DWORD baseProtect = protect & 0xFF;
    return baseProtect == PAGE_EXECUTE ||
        baseProtect == PAGE_EXECUTE_READ ||
        baseProtect == PAGE_EXECUTE_READWRITE ||
        baseProtect == PAGE_EXECUTE_WRITECOPY;
}

void FormatBytes(const BYTE* data, size_t size, char* out, size_t outSize) {
    if (!out || outSize == 0) {
        return;
    }

    out[0] = '\0';
    if (!data || size == 0) {
        return;
    }

    for (size_t i = 0; i < size; ++i) {
        char byteText[4] = {};
        sprintf_s(byteText, "%02X", data[i]);
        if (i > 0) {
            strcat_s(out, outSize, " ");
        }
        strcat_s(out, outSize, byteText);
    }
}

void LogInstructionBytesFallback(const char* label, uintptr_t address, const BYTE* code, size_t codeSize) {
    char bytesText[3 * 24 + 1] = {};
    FormatBytes(code, (std::min)(codeSize, static_cast<size_t>(24)), bytesText, sizeof(bytesText));
    KAI_Log("[VR Mod] CameraWriterBytes[%s]: Address=%p Bytes=%s",
        label ? label : "Unknown",
        reinterpret_cast<void*>(address),
        bytesText);
}

void LogDisassemblyBlock(csh capstoneHandle, const char* label, uintptr_t moduleBase, uintptr_t offset, size_t codeSize, size_t maxInstructions = 12) {
    const uintptr_t address = moduleBase + offset;
    MEMORY_BASIC_INFORMATION mbi = {};
    if (!VirtualQuery(reinterpret_cast<void*>(address), &mbi, sizeof(mbi)) ||
        mbi.State != MEM_COMMIT ||
        !IsReadablePageProtection(mbi.Protect)) {
        KAI_Log("[VR Mod] CameraWriterDisasmFailed[%s]: Address=%p Offset=0x%llX State=0x%X Protect=0x%X",
            label,
            reinterpret_cast<void*>(address),
            static_cast<unsigned long long>(offset),
            mbi.State,
            mbi.Protect);
        return;
    }

    const BYTE* code = reinterpret_cast<const BYTE*>(address);
    cs_insn* instructions = nullptr;
    const size_t count = cs_disasm(capstoneHandle, code, codeSize, address, maxInstructions, &instructions);
    if (count == 0 || !instructions) {
        LogInstructionBytesFallback(label, address, code, codeSize);
        return;
    }

    for (size_t i = 0; i < count; ++i) {
        char bytesText[64] = {};
        FormatBytes(instructions[i].bytes, instructions[i].size, bytesText, sizeof(bytesText));
        KAI_Log("[VR Mod] CameraWriterDisasm[%s] #%llu: Address=%p Offset=0x%llX Bytes=%s Instruction=%s %s",
            label,
            static_cast<unsigned long long>(i + 1),
            reinterpret_cast<void*>(static_cast<uintptr_t>(instructions[i].address)),
            static_cast<unsigned long long>(static_cast<uintptr_t>(instructions[i].address) - moduleBase),
            bytesText,
            instructions[i].mnemonic,
            instructions[i].op_str);
    }

    cs_free(instructions, count);
}

bool TryReadPointerValue(uintptr_t address, uintptr_t& value) {
    value = 0;
    if (!address) {
        return false;
    }

    MEMORY_BASIC_INFORMATION mbi = {};
    if (!VirtualQuery(reinterpret_cast<void*>(address), &mbi, sizeof(mbi)) ||
        mbi.State != MEM_COMMIT ||
        !IsReadablePageProtection(mbi.Protect)) {
        return false;
    }

    const uintptr_t regionStart = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
    const uintptr_t regionEnd = regionStart + mbi.RegionSize;
    if (address < regionStart || address + sizeof(uintptr_t) > regionEnd) {
        return false;
    }

    value = *reinterpret_cast<const uintptr_t*>(address);
    return true;
}

bool TryReadMemoryBytes(uintptr_t address, void* out, size_t size) {
    if (!address || !out || size == 0) {
        return false;
    }

    MEMORY_BASIC_INFORMATION mbi = {};
    if (!VirtualQuery(reinterpret_cast<void*>(address), &mbi, sizeof(mbi)) ||
        mbi.State != MEM_COMMIT ||
        !IsReadablePageProtection(mbi.Protect)) {
        return false;
    }

    const uintptr_t regionStart = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
    const uintptr_t regionEnd = regionStart + mbi.RegionSize;
    if (address < regionStart || address + size > regionEnd) {
        return false;
    }

    memcpy(out, reinterpret_cast<const void*>(address), size);
    return true;
}

bool TryWriteMemoryBytes(uintptr_t address, const void* data, size_t size) {
    if (!address || !data || size == 0) {
        return false;
    }

    MEMORY_BASIC_INFORMATION mbi = {};
    if (!VirtualQuery(reinterpret_cast<void*>(address), &mbi, sizeof(mbi)) ||
        mbi.State != MEM_COMMIT ||
        !IsWritablePageProtection(mbi.Protect)) {
        return false;
    }

    const uintptr_t regionStart = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
    const uintptr_t regionEnd = regionStart + mbi.RegionSize;
    if (address < regionStart || address + size > regionEnd) {
        return false;
    }

    memcpy(reinterpret_cast<void*>(address), data, size);
    return true;
}

bool TryDecodeRelativeCallTarget(uintptr_t callSite, uintptr_t& callTarget) {
    callTarget = 0;
    BYTE callBytes[5] = {};
    if (!TryReadMemoryBytes(callSite, callBytes, sizeof(callBytes)) || callBytes[0] != 0xE8) {
        return false;
    }

    int32_t relativeOffset = 0;
    memcpy(&relativeOffset, &callBytes[1], sizeof(relativeOffset));
    callTarget = callSite + sizeof(callBytes) + static_cast<intptr_t>(relativeOffset);
    return true;
}

void LogTargetSourceMatrixSnapshot(int sampleIndex, const char* reason, uintptr_t upstreamMatrix, uintptr_t upstreamBase, int activeFrame) {
    XMFLOAT4X4 upstreamRaw = {};
    if (!TryReadMemoryBytes(upstreamMatrix, &upstreamRaw, sizeof(upstreamRaw))) {
        return;
    }

    MatrixLayout upstreamLayout = MatrixLayout::RowMajor;
    const char* upstreamKind = nullptr;
    XMFLOAT4X4 upstreamNormalized = {};
    if (!TryClassifyMatrix(upstreamRaw, upstreamLayout, upstreamKind, upstreamNormalized) ||
        IsIdentityMatrix(upstreamNormalized)) {
        return;
    }

    KAI_Log("[VR Mod] TargetSourceCopySourceMatrix #%d: Reason=%s ActiveFrame=%d SrcMatrix=%p SrcBase=%p Layout=%s Kind=%s",
        sampleIndex,
        reason ? reason : "Unknown",
        activeFrame,
        reinterpret_cast<void*>(upstreamMatrix),
        reinterpret_cast<void*>(upstreamBase),
        LayoutName(upstreamLayout),
        upstreamKind);
    KAI_Log("  UpstreamR0: [%.4f, %.4f, %.4f, %.4f]", upstreamNormalized._11, upstreamNormalized._12, upstreamNormalized._13, upstreamNormalized._14);
    KAI_Log("  UpstreamR1: [%.4f, %.4f, %.4f, %.4f]", upstreamNormalized._21, upstreamNormalized._22, upstreamNormalized._23, upstreamNormalized._24);
    KAI_Log("  UpstreamR2: [%.4f, %.4f, %.4f, %.4f]", upstreamNormalized._31, upstreamNormalized._32, upstreamNormalized._33, upstreamNormalized._34);
    KAI_Log("  UpstreamR3: [%.4f, %.4f, %.4f, %.4f]", upstreamNormalized._41, upstreamNormalized._42, upstreamNormalized._43, upstreamNormalized._44);
}

void LogTargetSourceNeighborhoodMatrices(const char* reason, uintptr_t upstreamMatrix, uintptr_t upstreamBase, int activeFrame) {
    if (!upstreamMatrix) {
        return;
    }

    const int snapshotIndex = s_TargetSourceNeighborhoodLogCount.fetch_add(1);
    if (snapshotIndex >= kMaxTargetSourceNeighborhoodLogs) {
        return;
    }

    static constexpr uintptr_t kNeighborhoodBytesBeforeBase = 0x200;
    static constexpr uintptr_t kNeighborhoodBytesAfterBase = 0x1000;
    static constexpr uintptr_t kNeighborhoodBytesBeforeMatrix = 0x200;
    static constexpr uintptr_t kNeighborhoodBytesAfterMatrix = 0x600;

    uintptr_t scanStart = upstreamMatrix > kNeighborhoodBytesBeforeMatrix
        ? upstreamMatrix - kNeighborhoodBytesBeforeMatrix
        : upstreamMatrix;
    uintptr_t scanEnd = upstreamMatrix + kNeighborhoodBytesAfterMatrix;
    if (upstreamBase) {
        scanStart = upstreamBase > kNeighborhoodBytesBeforeBase
            ? upstreamBase - kNeighborhoodBytesBeforeBase
            : upstreamBase;
        scanEnd = upstreamBase + kNeighborhoodBytesAfterBase;
    }

    int logged = 0;
    for (uintptr_t address = scanStart; address + sizeof(XMFLOAT4X4) <= scanEnd; address += 0x10) {
        XMFLOAT4X4 raw = {};
        if (!TryReadMemoryBytes(address, &raw, sizeof(raw))) {
            continue;
        }

        MatrixLayout layout = MatrixLayout::RowMajor;
        const char* kind = nullptr;
        XMFLOAT4X4 normalized = {};
        if (!TryClassifyMatrix(raw, layout, kind, normalized) || IsIdentityMatrix(normalized)) {
            continue;
        }

        if (logged == 0) {
            KAI_Log("[VR Mod] TargetSourceNeighborhoodScan #%d: Reason=%s ActiveFrame=%d SrcBase=%p SrcMatrix=%p ScanStart=%p ScanEnd=%p",
                snapshotIndex + 1,
                reason ? reason : "Unknown",
                activeFrame,
                reinterpret_cast<void*>(upstreamBase),
                reinterpret_cast<void*>(upstreamMatrix),
                reinterpret_cast<void*>(scanStart),
                reinterpret_cast<void*>(scanEnd));
        }

        const intptr_t deltaFromBase = upstreamBase
            ? (address >= upstreamBase
                ? static_cast<intptr_t>(address - upstreamBase)
                : -static_cast<intptr_t>(upstreamBase - address))
            : 0;
        const intptr_t deltaFromFocus = address >= upstreamMatrix
            ? static_cast<intptr_t>(address - upstreamMatrix)
            : -static_cast<intptr_t>(upstreamMatrix - address);
        KAI_Log("[VR Mod] TargetSourceNeighborhood #%d.%d: Address=%p OffsetFromBase=%s0x%llX DeltaFromFocus=%s0x%llX Layout=%s Kind=%s T=[%.2f, %.2f, %.2f]",
            snapshotIndex + 1,
            logged + 1,
            reinterpret_cast<void*>(address),
            deltaFromBase < 0 ? "-" : "",
            static_cast<unsigned long long>(deltaFromBase < 0 ? -deltaFromBase : deltaFromBase),
            deltaFromFocus < 0 ? "-" : "",
            static_cast<unsigned long long>(deltaFromFocus < 0 ? -deltaFromFocus : deltaFromFocus),
            LayoutName(layout),
            kind,
            normalized._41,
            normalized._42,
            normalized._43);

        ++logged;
        if (logged >= kMaxTargetSourceNeighborhoodCandidatesPerLog) {
            break;
        }
    }

    if (logged == 0) {
        KAI_Log("[VR Mod] TargetSourceNeighborhoodScan #%d: Reason=%s ActiveFrame=%d SrcBase=%p SrcMatrix=%p ScanStart=%p ScanEnd=%p Candidates=0",
            snapshotIndex + 1,
            reason ? reason : "Unknown",
            activeFrame,
            reinterpret_cast<void*>(upstreamBase),
            reinterpret_cast<void*>(upstreamMatrix),
            reinterpret_cast<void*>(scanStart),
            reinterpret_cast<void*>(scanEnd));
    }
}

void LogTargetSourceParentStack(uintptr_t helperRsp, uintptr_t callerRsp, uintptr_t upstreamBase, uintptr_t upstreamMatrix, int activeFrame) {
    if (!callerRsp) {
        return;
    }

    const int snapshotIndex = s_TargetSourceParentStackLogCount.fetch_add(1);
    if (snapshotIndex >= kMaxTargetSourceParentStackLogs) {
        return;
    }

    const uintptr_t moduleBase = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
    int loggedSlots = 0;
    KAI_Log("[VR Mod] TargetSourceParentStackScan #%d: ActiveFrame=%d HelperRSP=%p CallerRSP=%p SrcBase=%p SrcMatrix=%p ScanBytes=0x%X",
        snapshotIndex + 1,
        activeFrame,
        reinterpret_cast<void*>(helperRsp),
        reinterpret_cast<void*>(callerRsp),
        reinterpret_cast<void*>(upstreamBase),
        reinterpret_cast<void*>(upstreamMatrix),
        kTargetSourceParentStackScanBytes);

    for (uintptr_t offset = 0; offset < kTargetSourceParentStackScanBytes; offset += sizeof(uintptr_t)) {
        uintptr_t value = 0;
        if (!TryReadPointerValue(callerRsp + offset, value) || !value) {
            continue;
        }

        MEMORY_BASIC_INFORMATION valueMbi = {};
        const bool valueMapped = VirtualQuery(reinterpret_cast<void*>(value), &valueMbi, sizeof(valueMbi)) != FALSE &&
            valueMbi.State == MEM_COMMIT;
        const bool isExecutable = valueMapped && IsExecutablePageProtection(valueMbi.Protect);
        const bool isReadable = valueMapped && IsReadablePageProtection(valueMbi.Protect);
        const bool matchesSourceBase = upstreamBase && value == upstreamBase;
        const bool matchesSourceMatrix = upstreamMatrix && value == upstreamMatrix;
        const bool nearSource = upstreamBase &&
            value >= upstreamBase &&
            value < upstreamBase + 0x2000;
        const bool inMainModuleRange = moduleBase &&
            value >= moduleBase &&
            value < moduleBase + 0x10000000;

        if (!isExecutable && !matchesSourceBase && !matchesSourceMatrix && !nearSource) {
            continue;
        }

        KAI_Log("[VR Mod] TargetSourceParentStack #%d.%d: StackOffset=0x%llX Value=%p MainOffset=0x%llX Kind=%s%s%s%s Protect=0x%X",
            snapshotIndex + 1,
            loggedSlots + 1,
            static_cast<unsigned long long>(offset),
            reinterpret_cast<void*>(value),
            inMainModuleRange ? static_cast<unsigned long long>(value - moduleBase) : 0ULL,
            isExecutable ? "Executable" : (isReadable ? "Readable" : "Mapped"),
            matchesSourceBase ? "|SrcBase" : "",
            matchesSourceMatrix ? "|SrcMatrix" : "",
            nearSource && !matchesSourceBase && !matchesSourceMatrix ? "|NearSrc" : "",
            valueMapped ? valueMbi.Protect : 0);

        if (isExecutable && inMainModuleRange) {
            LogRuntimeCallerDisassembly("ParentStackExec", value);
        }

        ++loggedSlots;
    }

    if (loggedSlots == 0) {
        KAI_Log("[VR Mod] TargetSourceParentStackScan #%d: ActiveFrame=%d CallerRSP=%p Entries=0",
            snapshotIndex + 1,
            activeFrame,
            reinterpret_cast<void*>(callerRsp));
    }
}

void TryApplyTargetSourceWriteProbe(uintptr_t upstreamMatrix, uintptr_t upstreamBase, int activeFrame) {
    if (!kEnableTargetSourceWriteProbe || !upstreamMatrix || !IsScanDelayElapsed()) {
        return;
    }

    XMFLOAT4X4 raw = {};
    if (!TryReadMemoryBytes(upstreamMatrix, &raw, sizeof(raw))) {
        return;
    }

    MatrixLayout layout = MatrixLayout::RowMajor;
    const char* kind = nullptr;
    XMFLOAT4X4 normalized = {};
    if (!TryClassifyMatrix(raw, layout, kind, normalized) || IsIdentityMatrix(normalized)) {
        return;
    }

    const int flipWindow = activeFrame / kTargetSourceWriteProbeFlipFrames;
    const float appliedOffset = (flipWindow % 2) == 0 ? kTargetSourceWriteProbeOffset : -kTargetSourceWriteProbeOffset;
    normalized._41 += appliedOffset;

    XMFLOAT4X4 modifiedRaw = normalized;
    if (layout == MatrixLayout::ColumnMajor) {
        XMMATRIX modified = XMLoadFloat4x4(&normalized);
        XMStoreFloat4x4(&modifiedRaw, XMMatrixTranspose(modified));
    }

    const bool wrote = TryWriteMemoryBytes(upstreamMatrix, &modifiedRaw, sizeof(modifiedRaw));
    int currentCount = s_TargetSourceWriteProbeLogCount.fetch_add(1);
    if (currentCount < kMaxTargetSourceWriteProbeLogs) {
        KAI_Log("[VR Mod] TargetSourceWriteProbe #%d: SrcMatrix=%p SrcBase=%p Layout=%s Kind=%s AppliedDelta=[%.2f, 0.00, 0.00] ActiveFrame=%d Result=%s",
            currentCount + 1,
            reinterpret_cast<void*>(upstreamMatrix),
            reinterpret_cast<void*>(upstreamBase),
            LayoutName(layout),
            kind,
            appliedOffset,
            activeFrame,
            wrote ? "WROTE" : "WRITE_BLOCKED");
    }
}

void LogParentSubmitProducerMatrix(const char* label, uintptr_t address, uintptr_t owner, int activeFrame) {
    XMFLOAT4X4 raw = {};
    if (!TryReadMemoryBytes(address, &raw, sizeof(raw))) {
        KAI_Log("[VR Mod] ParentSubmitProducerMatrix[%s]: Owner=%p Address=%p ActiveFrame=%d Read=NO",
            label ? label : "Unknown",
            reinterpret_cast<void*>(owner),
            reinterpret_cast<void*>(address),
            activeFrame);
        return;
    }

    MatrixLayout layout = MatrixLayout::RowMajor;
    const char* kind = nullptr;
    XMFLOAT4X4 normalized = {};
    const bool matrixLike = TryClassifyMatrix(raw, layout, kind, normalized) && !IsIdentityMatrix(normalized);
    KAI_Log("[VR Mod] ParentSubmitProducerMatrix[%s]: Owner=%p Address=%p OffsetFromOwner=0x%llX ActiveFrame=%d MatrixLike=%s Layout=%s Kind=%s",
        label ? label : "Unknown",
        reinterpret_cast<void*>(owner),
        reinterpret_cast<void*>(address),
        owner && address >= owner ? static_cast<unsigned long long>(address - owner) : 0ULL,
        activeFrame,
        matrixLike ? "YES" : "NO",
        matrixLike ? LayoutName(layout) : "None",
        matrixLike && kind ? kind : "None");

    if (matrixLike) {
        KAI_Log("  ParentSubmitProducer%sR0: [%.4f, %.4f, %.4f, %.4f]", label ? label : "Unknown", normalized._11, normalized._12, normalized._13, normalized._14);
        KAI_Log("  ParentSubmitProducer%sR1: [%.4f, %.4f, %.4f, %.4f]", label ? label : "Unknown", normalized._21, normalized._22, normalized._23, normalized._24);
        KAI_Log("  ParentSubmitProducer%sR2: [%.4f, %.4f, %.4f, %.4f]", label ? label : "Unknown", normalized._31, normalized._32, normalized._33, normalized._34);
        KAI_Log("  ParentSubmitProducer%sR3: [%.4f, %.4f, %.4f, %.4f]", label ? label : "Unknown", normalized._41, normalized._42, normalized._43, normalized._44);
    }
}

void LogParentSubmitProducerRegion(const char* prefix, uintptr_t baseAddress, int activeFrame) {
    if (!baseAddress) {
        return;
    }

    char label[64] = {};
    sprintf_s(label, "%s_80_0", prefix ? prefix : "Unknown");
    LogParentSubmitProducerMatrix(label, baseAddress + 0x30, baseAddress, activeFrame);
    sprintf_s(label, "%s_80_40", prefix ? prefix : "Unknown");
    LogParentSubmitProducerMatrix(label, baseAddress + 0x70, baseAddress, activeFrame);
    sprintf_s(label, "%s_D0_0", prefix ? prefix : "Unknown");
    LogParentSubmitProducerMatrix(label, baseAddress + 0xB0, baseAddress, activeFrame);
    sprintf_s(label, "%s_D0_40", prefix ? prefix : "Unknown");
    LogParentSubmitProducerMatrix(label, baseAddress + 0xF0, baseAddress, activeFrame);
    sprintf_s(label, "%s_D0_80", prefix ? prefix : "Unknown");
    LogParentSubmitProducerMatrix(label, baseAddress + 0x130, baseAddress, activeFrame);
    sprintf_s(label, "%s_Bit8_180", prefix ? prefix : "Unknown");
    LogParentSubmitProducerMatrix(label, baseAddress + 0x180, baseAddress, activeFrame);
    sprintf_s(label, "%s_Bit8_1C0", prefix ? prefix : "Unknown");
    LogParentSubmitProducerMatrix(label, baseAddress + 0x1C0, baseAddress, activeFrame);
    sprintf_s(label, "%s_Bit8_200", prefix ? prefix : "Unknown");
    LogParentSubmitProducerMatrix(label, baseAddress + 0x200, baseAddress, activeFrame);
    sprintf_s(label, "%s_Bit9_2A0", prefix ? prefix : "Unknown");
    LogParentSubmitProducerMatrix(label, baseAddress + 0x2A0, baseAddress, activeFrame);
    sprintf_s(label, "%s_Bit10_2F0", prefix ? prefix : "Unknown");
    LogParentSubmitProducerMatrix(label, baseAddress + 0x2F0, baseAddress, activeFrame);
    sprintf_s(label, "%s_Bit11_330", prefix ? prefix : "Unknown");
    LogParentSubmitProducerMatrix(label, baseAddress + 0x330, baseAddress, activeFrame);
    sprintf_s(label, "%s_Bit12_370", prefix ? prefix : "Unknown");
    LogParentSubmitProducerMatrix(label, baseAddress + 0x370, baseAddress, activeFrame);
}

bool ShouldLogParentSubmitBranchRankSnapshot(const ParentSubmitBranchRankStats& stats) {
    if (!stats.haveLastMatrix || stats.nonIdentity <= 0) {
        return false;
    }

    if (stats.updates <= 4) {
        return true;
    }

    const bool quietEnough = stats.distinctTransforms <= 4 ||
        (stats.updates >= 16 && stats.distinctTransforms * 4 <= stats.updates) ||
        (stats.updates >= 64 && stats.distinctTransforms * 3 <= stats.updates);
    if (!quietEnough) {
        return false;
    }

    return stats.updates == 8 ||
        stats.updates == 16 ||
        stats.updates == 32 ||
        stats.updates == 64 ||
        stats.updates == 128 ||
        (stats.updates % 256) == 0;
}

void RecordParentSubmitBranchRanking(int kind, UINT size, uintptr_t returnOffset, uintptr_t sourceAddress, int activeFrame) {
    if (!sourceAddress || size < sizeof(XMFLOAT4X4)) {
        return;
    }

    static constexpr UINT kMatrixRegisterStride = 16;
    const UINT scanBytes = (std::min)(size, static_cast<UINT>(0x100));
    for (UINT offset = 0; offset + sizeof(XMFLOAT4X4) <= scanBytes; offset += kMatrixRegisterStride) {
        XMFLOAT4X4 raw = {};
        if (!TryReadMemoryBytes(sourceAddress + offset, &raw, sizeof(raw))) {
            continue;
        }

        MatrixLayout layout = MatrixLayout::RowMajor;
        const char* matrixKind = nullptr;
        XMFLOAT4X4 normalized = {};
        if (!TryClassifyMatrix(raw, layout, matrixKind, normalized)) {
            continue;
        }

        const bool isIdentity = IsIdentityMatrix(normalized);
        const uint64_t key =
            ((static_cast<uint64_t>(kind) & 0xFFULL) << 56) |
            ((static_cast<uint64_t>(size) & 0xFFFFULL) << 40) |
            ((static_cast<uint64_t>(offset / kMatrixRegisterStride) & 0xFFULL) << 32) |
            (static_cast<uint64_t>(returnOffset) & 0xFFFFFFFFULL);

        ParentSubmitBranchRankStats snapshot = {};
        bool shouldLog = false;
        {
            std::lock_guard<std::mutex> lock(g_ParentSubmitBranchRankMutex);
            ParentSubmitBranchRankStats& stats = g_ParentSubmitBranchRankStats[key];
            if (stats.updates == 0) {
                stats.kind = kind;
                stats.returnOffset = returnOffset;
                stats.size = size;
                stats.offset = offset;
                stats.firstFrame = activeFrame;
                stats.distinctTransforms = 0;
            }

            stats.updates++;
            stats.lastFrame = activeFrame;
            if (isIdentity) {
                stats.identity++;
            }
            else {
                stats.nonIdentity++;
                if (!stats.haveLastMatrix || IsDistinctTransform(stats.lastMatrix, normalized)) {
                    stats.distinctTransforms++;
                }
                stats.lastMatrix = normalized;
                stats.lastLayout = layout;
                strncpy_s(stats.lastKind, matrixKind ? matrixKind : "Unknown", _TRUNCATE);
                stats.haveLastMatrix = true;
            }

            shouldLog = ShouldLogParentSubmitBranchRankSnapshot(stats);
            snapshot = stats;
        }

        if (!shouldLog) {
            continue;
        }

        const int logIndex = s_ParentSubmitBranchRankLogCount.fetch_add(1);
        if (logIndex >= kMaxParentSubmitBranchRankLogs) {
            return;
        }

        const int frameSpan = (std::max)(snapshot.lastFrame - snapshot.firstFrame + 1, 1);
        const float distinctPerFrame = static_cast<float>(snapshot.distinctTransforms) / static_cast<float>(frameSpan);
        const float updatesPerFrame = static_cast<float>(snapshot.updates) / static_cast<float>(frameSpan);
        KAI_Log("[VR Mod] ParentSubmitBranchRank #%d: Kind=%d ReturnOffset=0x%llX Size=%u Offset=0x%X Updates=%d NonIdentity=%d Identity=%d Distinct=%d Frames=%d-%d DistinctPerFrame=%.2f UpdatesPerFrame=%.2f LastLayout=%s LastKind=%s LastT=[%.2f, %.2f, %.2f]",
            logIndex + 1,
            snapshot.kind,
            static_cast<unsigned long long>(snapshot.returnOffset),
            snapshot.size,
            snapshot.offset,
            snapshot.updates,
            snapshot.nonIdentity,
            snapshot.identity,
            snapshot.distinctTransforms,
            snapshot.firstFrame,
            snapshot.lastFrame,
            distinctPerFrame,
            updatesPerFrame,
            snapshot.haveLastMatrix ? LayoutName(snapshot.lastLayout) : "None",
            snapshot.haveLastMatrix ? snapshot.lastKind : "None",
            snapshot.lastMatrix._41,
            snapshot.lastMatrix._42,
            snapshot.lastMatrix._43);
    }
}

bool ShouldLogSiblingProducerWideRankSnapshot(const SiblingProducerWideRankStats& stats) {
    if (!stats.haveLastMatrix || stats.nonIdentity <= 0) {
        return false;
    }

    if (stats.updates <= 4) {
        return true;
    }

    const bool quietEnough = stats.distinctTransforms <= 4 ||
        (stats.updates >= 16 && stats.distinctTransforms * 4 <= stats.updates) ||
        (stats.updates >= 64 && stats.distinctTransforms * 3 <= stats.updates);
    if (!quietEnough) {
        return false;
    }

    return stats.updates == 8 ||
        stats.updates == 16 ||
        stats.updates == 32 ||
        stats.updates == 64 ||
        stats.updates == 128 ||
        (stats.updates % 256) == 0;
}

void RecordSiblingProducerWideRanking(const char* label, uintptr_t functionOffset, const char* region, uintptr_t baseAddress, int activeFrame) {
    if (!baseAddress || activeFrame <= 0) {
        return;
    }

    const int regionKind = (region && strcmp(region, "Entry") == 0) ? 1 : 0;
    const uint64_t scanKey =
        ((static_cast<uint64_t>(functionOffset) & 0xFFFFFFULL) << 8) |
        (static_cast<uint64_t>(regionKind) & 0xFFULL);
    {
        std::lock_guard<std::mutex> lock(g_SiblingProducerWideRankMutex);
        auto it = g_SiblingProducerWideRankLastScanFrame.find(scanKey);
        if (it != g_SiblingProducerWideRankLastScanFrame.end() && it->second == activeFrame) {
            return;
        }
        g_SiblingProducerWideRankLastScanFrame[scanKey] = activeFrame;
    }

    static constexpr UINT kMatrixRegisterStride = 16;
    for (UINT offset = 0; offset + sizeof(XMFLOAT4X4) <= kSiblingProducerWideRankScanBytes; offset += kMatrixRegisterStride) {
        XMFLOAT4X4 raw = {};
        if (!TryReadMemoryBytes(baseAddress + offset, &raw, sizeof(raw))) {
            continue;
        }

        MatrixLayout layout = MatrixLayout::RowMajor;
        const char* matrixKind = nullptr;
        XMFLOAT4X4 normalized = {};
        if (!TryClassifyMatrix(raw, layout, matrixKind, normalized)) {
            continue;
        }

        const bool isIdentity = IsIdentityMatrix(normalized);
        const uint64_t key =
            ((static_cast<uint64_t>(functionOffset) & 0xFFFFFFULL) << 40) |
            ((static_cast<uint64_t>(regionKind) & 0xFFULL) << 32) |
            (static_cast<uint64_t>(offset / kMatrixRegisterStride) & 0xFFFFFFFFULL);

        SiblingProducerWideRankStats snapshot = {};
        bool shouldLog = false;
        {
            std::lock_guard<std::mutex> lock(g_SiblingProducerWideRankMutex);
            SiblingProducerWideRankStats& stats = g_SiblingProducerWideRankStats[key];
            if (stats.updates == 0) {
                stats.functionOffset = functionOffset;
                stats.offset = offset;
                stats.regionKind = regionKind;
                stats.firstFrame = activeFrame;
                strncpy_s(stats.label, label ? label : "Unknown", _TRUNCATE);
                strncpy_s(stats.region, region ? region : "Unknown", _TRUNCATE);
            }

            stats.updates++;
            stats.lastFrame = activeFrame;
            if (isIdentity) {
                stats.identity++;
            }
            else {
                stats.nonIdentity++;
                if (!stats.haveLastMatrix || IsDistinctTransform(stats.lastMatrix, normalized)) {
                    stats.distinctTransforms++;
                }
                stats.lastMatrix = normalized;
                stats.lastLayout = layout;
                strncpy_s(stats.lastKind, matrixKind ? matrixKind : "Unknown", _TRUNCATE);
                stats.haveLastMatrix = true;
            }

            shouldLog = ShouldLogSiblingProducerWideRankSnapshot(stats);
            snapshot = stats;
        }

        if (!shouldLog) {
            continue;
        }

        const int logIndex = s_SiblingProducerWideRankLogCount.fetch_add(1);
        if (logIndex >= kMaxSiblingProducerWideRankLogs) {
            return;
        }

        const int frameSpan = (std::max)(snapshot.lastFrame - snapshot.firstFrame + 1, 1);
        const float distinctPerFrame = static_cast<float>(snapshot.distinctTransforms) / static_cast<float>(frameSpan);
        const float updatesPerFrame = static_cast<float>(snapshot.updates) / static_cast<float>(frameSpan);
        KAI_Log("[VR Mod] SiblingProducerWideRank #%d: Label=%s FunctionOffset=0x%llX Region=%s Base=%p Offset=0x%X Updates=%d NonIdentity=%d Identity=%d Distinct=%d Frames=%d-%d DistinctPerFrame=%.2f UpdatesPerFrame=%.2f LastLayout=%s LastKind=%s LastT=[%.2f, %.2f, %.2f]",
            logIndex + 1,
            snapshot.label,
            static_cast<unsigned long long>(snapshot.functionOffset),
            snapshot.region,
            reinterpret_cast<void*>(baseAddress),
            snapshot.offset,
            snapshot.updates,
            snapshot.nonIdentity,
            snapshot.identity,
            snapshot.distinctTransforms,
            snapshot.firstFrame,
            snapshot.lastFrame,
            distinctPerFrame,
            updatesPerFrame,
            snapshot.haveLastMatrix ? LayoutName(snapshot.lastLayout) : "None",
            snapshot.haveLastMatrix ? snapshot.lastKind : "None",
            snapshot.lastMatrix._41,
            snapshot.lastMatrix._42,
            snapshot.lastMatrix._43);
    }
}

void TryApplySiblingProducerWriteProbe(const char* label, uintptr_t functionOffset, uintptr_t managerAddress, int activeFrame) {
    if (!kEnableSiblingProducerWriteProbe ||
        !managerAddress ||
        activeFrame <= 0 ||
        !IsScanDelayElapsed()) {
        return;
    }

    if (functionOffset != 0x21F900 && functionOffset != 0x21F7C0) {
        return;
    }

    static constexpr UINT kProbeOffsets[] = { 0x580 };
    for (UINT offset : kProbeOffsets) {
        const uintptr_t matrixAddress = managerAddress + offset;
        {
            std::lock_guard<std::mutex> lock(g_SiblingProducerWriteProbeMutex);
            const auto it = g_SiblingProducerWriteProbeLastFrame.find(matrixAddress);
            if (it != g_SiblingProducerWriteProbeLastFrame.end() && it->second == activeFrame) {
                continue;
            }
            g_SiblingProducerWriteProbeLastFrame[matrixAddress] = activeFrame;
        }

        XMFLOAT4X4 raw = {};
        if (!TryReadMemoryBytes(matrixAddress, &raw, sizeof(raw))) {
            continue;
        }

        MatrixLayout layout = MatrixLayout::RowMajor;
        const char* matrixKind = nullptr;
        XMFLOAT4X4 normalized = {};
        if (!TryClassifyMatrix(raw, layout, matrixKind, normalized) || IsIdentityMatrix(normalized)) {
            continue;
        }

        const int flipWindow = activeFrame / kSiblingProducerWriteProbeFlipFrames;
        const float appliedOffset = (flipWindow % 2) == 0 ? kSiblingProducerWriteProbeOffset : -kSiblingProducerWriteProbeOffset;
        float deltaX = 0.0f;
        const float deltaY = 0.0f;
        deltaX = appliedOffset;
        normalized._41 += appliedOffset;

        XMFLOAT4X4 modifiedRaw = normalized;
        if (layout == MatrixLayout::ColumnMajor) {
            XMMATRIX modified = XMLoadFloat4x4(&normalized);
            XMStoreFloat4x4(&modifiedRaw, XMMatrixTranspose(modified));
        }

        const bool wrote = TryWriteMemoryBytes(matrixAddress, &modifiedRaw, sizeof(modifiedRaw));
        const int currentCount = s_SiblingProducerWriteProbeLogCount.fetch_add(1);
        if (currentCount < kMaxSiblingProducerWriteProbeLogs) {
            KAI_Log("[VR Mod] SiblingProducerWriteProbe #%d: Label=%s FunctionOffset=0x%llX Manager=%p Matrix=%p Offset=0x%X Layout=%s Kind=%s AppliedDelta=[%.2f, %.2f, 0.00] ActiveFrame=%d Result=%s",
                currentCount + 1,
                label ? label : "Unknown",
                static_cast<unsigned long long>(functionOffset),
                reinterpret_cast<void*>(managerAddress),
                reinterpret_cast<void*>(matrixAddress),
                offset,
                LayoutName(layout),
                matrixKind ? matrixKind : "Unknown",
                deltaX,
                deltaY,
                activeFrame,
                wrote ? "WROTE" : "WRITE_BLOCKED");
        }
    }
}

void TryApplyParentSubmitKind2WriteProbe(int kind, UINT size, uintptr_t returnOffset, uintptr_t sourceAddress, int activeFrame) {
    static constexpr uintptr_t kTargetReturnOffset = 0x21F1E1;
    static constexpr UINT kTargetSize = 0xD0;
    static constexpr UINT kTargetMatrixOffset = 0x40;

    if (!kEnableParentSubmitKind2WriteProbe ||
        kind != 2 ||
        size != kTargetSize ||
        returnOffset != kTargetReturnOffset ||
        !sourceAddress ||
        size < kTargetMatrixOffset + sizeof(XMFLOAT4X4) ||
        !IsScanDelayElapsed()) {
        return;
    }

    const uintptr_t matrixAddress = sourceAddress + kTargetMatrixOffset;
    XMFLOAT4X4 raw = {};
    if (!TryReadMemoryBytes(matrixAddress, &raw, sizeof(raw))) {
        return;
    }

    MatrixLayout layout = MatrixLayout::RowMajor;
    const char* matrixKind = nullptr;
    XMFLOAT4X4 normalized = {};
    if (!TryClassifyMatrix(raw, layout, matrixKind, normalized) || IsIdentityMatrix(normalized)) {
        return;
    }

    const int flipWindow = activeFrame / kParentSubmitKind2WriteProbeFlipFrames;
    const float appliedOffset = (flipWindow % 2) == 0 ? kParentSubmitKind2WriteProbeOffset : -kParentSubmitKind2WriteProbeOffset;
    normalized._41 += appliedOffset;

    XMFLOAT4X4 modifiedRaw = normalized;
    if (layout == MatrixLayout::ColumnMajor) {
        XMMATRIX modified = XMLoadFloat4x4(&normalized);
        XMStoreFloat4x4(&modifiedRaw, XMMatrixTranspose(modified));
    }

    const bool wrote = TryWriteMemoryBytes(matrixAddress, &modifiedRaw, sizeof(modifiedRaw));
    const int currentCount = s_ParentSubmitKind2WriteProbeLogCount.fetch_add(1);
    if (currentCount < kMaxParentSubmitKind2WriteProbeLogs) {
        KAI_Log("[VR Mod] ParentSubmitKind2WriteProbe #%d: Source=%p Matrix=%p ReturnOffset=0x%llX Offset=0x%X Layout=%s Kind=%s AppliedDelta=[%.2f, 0.00, 0.00] ActiveFrame=%d Result=%s",
            currentCount + 1,
            reinterpret_cast<void*>(sourceAddress),
            reinterpret_cast<void*>(matrixAddress),
            static_cast<unsigned long long>(returnOffset),
            kTargetMatrixOffset,
            LayoutName(layout),
            matrixKind ? matrixKind : "Unknown",
            appliedOffset,
            activeFrame,
            wrote ? "WROTE" : "WRITE_BLOCKED");
    }
}

struct TemporaryMatrixWrite {
    uintptr_t address;
    XMFLOAT4X4 originalRaw;
    bool wrote;
};

int TryApplyCopyToUploadManagerSourceWriteProbe(uintptr_t sourceAddress, size_t size, uintptr_t returnOffset, int activeFrame, TemporaryMatrixWrite* writes, int writeCapacity) {
    static constexpr uintptr_t kTargetReturnOffset = 0x21F18A;
    static constexpr size_t kTargetSize = 0x80;

    if (!kEnableCopyToUploadManagerSourceWriteProbe ||
        !sourceAddress ||
        !writes ||
        writeCapacity <= 0 ||
        returnOffset != kTargetReturnOffset ||
        size != kTargetSize ||
        activeFrame <= 0 ||
        !IsScanDelayElapsed()) {
        return 0;
    }

    int firstFrame = s_CopyToUploadManagerSourceWriteProbeFirstFrame.load();
    if (firstFrame <= 0) {
        int expected = 0;
        s_CopyToUploadManagerSourceWriteProbeFirstFrame.compare_exchange_strong(expected, activeFrame);
        firstFrame = s_CopyToUploadManagerSourceWriteProbeFirstFrame.load();
    }

    const int relativeFrame = (std::max)(activeFrame - firstFrame, 0);
    const int phase = (relativeFrame / kCopyToUploadManagerSourceWriteProbePhaseFrames) % 2;
    const UINT offset = phase == 0 ? 0x0 : 0x40;
    if (offset + sizeof(XMFLOAT4X4) > size) {
        return 0;
    }

    const uintptr_t matrixAddress = sourceAddress + offset;
    XMFLOAT4X4 raw = {};
    if (!TryReadMemoryBytes(matrixAddress, &raw, sizeof(raw))) {
        return 0;
    }

    MatrixLayout layout = MatrixLayout::RowMajor;
    const char* matrixKind = nullptr;
    XMFLOAT4X4 normalized = {};
    if (!TryClassifyMatrix(raw, layout, matrixKind, normalized) || IsIdentityMatrix(normalized)) {
        return 0;
    }

    const int flipWindow = relativeFrame / kCopyToUploadManagerSourceWriteProbeFlipFrames;
    const float signedOffset = (flipWindow % 2) == 0
        ? kCopyToUploadManagerSourceWriteProbeOffset
        : -kCopyToUploadManagerSourceWriteProbeOffset;
    const float deltaX = phase == 0 ? signedOffset : 0.0f;
    const float deltaY = phase == 1 ? signedOffset : 0.0f;
    normalized._41 += deltaX;
    normalized._42 += deltaY;

    XMFLOAT4X4 modifiedRaw = normalized;
    if (layout == MatrixLayout::ColumnMajor) {
        XMMATRIX modified = XMLoadFloat4x4(&normalized);
        XMStoreFloat4x4(&modifiedRaw, XMMatrixTranspose(modified));
    }

    const bool wrote = TryWriteMemoryBytes(matrixAddress, &modifiedRaw, sizeof(modifiedRaw));
    if (wrote) {
        writes[0].address = matrixAddress;
        writes[0].originalRaw = raw;
        writes[0].wrote = true;
    }

    const bool shouldLog =
        g_CopyToUploadManagerSourceWriteProbeLastLoggedFrame != activeFrame &&
        (g_CopyToUploadManagerSourceWriteProbeLastLoggedPhase != phase ||
            relativeFrame < 2 ||
            (relativeFrame % 60) == 0);
    if (shouldLog) {
        g_CopyToUploadManagerSourceWriteProbeLastLoggedFrame = activeFrame;
        g_CopyToUploadManagerSourceWriteProbeLastLoggedPhase = phase;

        const int currentCount = s_CopyToUploadManagerSourceWriteProbeLogCount.fetch_add(1);
        if (currentCount < kMaxCopyToUploadManagerSourceWriteProbeLogs) {
            KAI_Log("[VR Mod] CopyToUploadManagerSourceWriteProbe #%d: Source=%p Matrix=%p ReturnOffset=0x%llX Phase=%s PhaseFrame=%d Offset=0x%X Layout=%s Kind=%s AppliedDelta=[%.2f, %.2f, 0.00] ActiveFrame=%d Result=%s",
                currentCount + 1,
                reinterpret_cast<void*>(sourceAddress),
                reinterpret_cast<void*>(matrixAddress),
                static_cast<unsigned long long>(returnOffset),
                phase == 0 ? "Manager30_X" : "Manager70_Y",
                relativeFrame,
                offset,
                LayoutName(layout),
                matrixKind ? matrixKind : "Unknown",
                deltaX,
                deltaY,
                activeFrame,
                wrote ? "WROTE" : "WRITE_BLOCKED");
        }
    }

    return wrote ? 1 : 0;
}

void RestoreTemporaryMatrixWrites(const TemporaryMatrixWrite* writes, int writeCount) {
    if (!writes || writeCount <= 0) {
        return;
    }

    for (int i = writeCount - 1; i >= 0; --i) {
        if (writes[i].wrote && writes[i].address) {
            TryWriteMemoryBytes(writes[i].address, &writes[i].originalRaw, sizeof(writes[i].originalRaw));
        }
    }
}

uintptr_t LogAndCallParentSubmitSiblingProducer(
    const char* label,
    uintptr_t functionOffset,
    ParentSubmitProducer_t original,
    std::atomic<int>& logCounter,
    uintptr_t callerReturnAddress,
    void* manager,
    void* entry) {
    const int activeFrame = s_ActivePresentFrameCount.load();
    const bool shouldLog = IsScanDelayElapsed() && (manager || entry);
    int currentCount = -1;
    if (shouldLog) {
        currentCount = logCounter.fetch_add(1);
    }

    if (shouldLog && currentCount >= 0 && currentCount < kMaxParentSubmitSiblingProducerLogs) {
        const uintptr_t moduleBase = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
        const uintptr_t returnAddress = callerReturnAddress;
        const uintptr_t managerAddress = reinterpret_cast<uintptr_t>(manager);
        const uintptr_t entryAddress = reinterpret_cast<uintptr_t>(entry);
        uint32_t managerFlags = 0;
        uint32_t managerSubmitted80Count = 0;
        uint32_t managerSubmittedD0Count = 0;
        uint32_t entryFlags = 0;
        uint32_t entrySubmitted80Count = 0;
        uint32_t entrySubmittedD0Count = 0;
        if (managerAddress) {
            TryReadMemoryBytes(managerAddress + 0x3B4, &managerFlags, sizeof(managerFlags));
            TryReadMemoryBytes(managerAddress + 0x3BC, &managerSubmitted80Count, sizeof(managerSubmitted80Count));
            TryReadMemoryBytes(managerAddress + 0x3C0, &managerSubmittedD0Count, sizeof(managerSubmittedD0Count));
        }
        if (entryAddress) {
            TryReadMemoryBytes(entryAddress + 0x3B4, &entryFlags, sizeof(entryFlags));
            TryReadMemoryBytes(entryAddress + 0x3BC, &entrySubmitted80Count, sizeof(entrySubmitted80Count));
            TryReadMemoryBytes(entryAddress + 0x3C0, &entrySubmittedD0Count, sizeof(entrySubmittedD0Count));
        }

        KAI_Log("[VR Mod] ParentSubmitSiblingProducer[%s] #%d: FunctionOffset=0x%llX Manager=%p Entry=%p ActiveFrame=%d Return=%p ReturnOffset=0x%llX ManagerFlags3B4=0x%08X ManagerCount80_3BC=%u ManagerCountD0_3C0=%u EntryFlags3B4=0x%08X EntryCount80_3BC=%u EntryCountD0_3C0=%u",
            label ? label : "Unknown",
            currentCount + 1,
            static_cast<unsigned long long>(functionOffset),
            manager,
            entry,
            activeFrame,
            reinterpret_cast<void*>(returnAddress),
            moduleBase && returnAddress >= moduleBase ? static_cast<unsigned long long>(returnAddress - moduleBase) : 0ULL,
            managerFlags,
            managerSubmitted80Count,
            managerSubmittedD0Count,
            entryFlags,
            entrySubmitted80Count,
            entrySubmittedD0Count);

        if (currentCount == 0) {
            char disasmLabel[96] = {};
            sprintf_s(disasmLabel, "ParentSubmitSiblingProducerCaller_%s", label ? label : "Unknown");
            LogRuntimeCallerDisassembly(disasmLabel, returnAddress);
        }

    }

    if (shouldLog) {
        RecordSiblingProducerWideRanking(label, functionOffset, "Manager", reinterpret_cast<uintptr_t>(manager), activeFrame);
        RecordSiblingProducerWideRanking(label, functionOffset, "Entry", reinterpret_cast<uintptr_t>(entry), activeFrame);
        TryApplySiblingProducerWriteProbe(label, functionOffset, reinterpret_cast<uintptr_t>(manager), activeFrame);
    }

    return original ? original(manager, entry) : 0;
}

uintptr_t __fastcall hkParentSubmitProducerSibling21F900(void* manager, void* entry) {
    const uintptr_t returnAddress = reinterpret_cast<uintptr_t>(_ReturnAddress());
    return LogAndCallParentSubmitSiblingProducer(
        "Sibling21F900",
        0x21F900,
        oParentSubmitProducerSibling21F900,
        s_ParentSubmitSibling21F900LogCount,
        returnAddress,
        manager,
        entry);
}

uintptr_t __fastcall hkParentSubmitProducerSibling220CF0(void* manager, void* entry) {
    const uintptr_t returnAddress = reinterpret_cast<uintptr_t>(_ReturnAddress());
    return LogAndCallParentSubmitSiblingProducer(
        "Sibling220CF0",
        0x220CF0,
        oParentSubmitProducerSibling220CF0,
        s_ParentSubmitSibling220CF0LogCount,
        returnAddress,
        manager,
        entry);
}

uintptr_t __fastcall hkParentSubmitProducerSibling2212A0(void* manager, void* entry) {
    const uintptr_t returnAddress = reinterpret_cast<uintptr_t>(_ReturnAddress());
    return LogAndCallParentSubmitSiblingProducer(
        "Sibling2212A0",
        0x2212A0,
        oParentSubmitProducerSibling2212A0,
        s_ParentSubmitSibling2212A0LogCount,
        returnAddress,
        manager,
        entry);
}

uintptr_t __fastcall hkParentSubmitProducerSibling21F7C0(void* manager, void* entry) {
    const uintptr_t returnAddress = reinterpret_cast<uintptr_t>(_ReturnAddress());
    return LogAndCallParentSubmitSiblingProducer(
        "Sibling21F7C0",
        0x21F7C0,
        oParentSubmitProducerSibling21F7C0,
        s_ParentSubmitSibling21F7C0LogCount,
        returnAddress,
        manager,
        entry);
}

uintptr_t __fastcall hkParentSubmitProducer(void* manager, void* entry) {
    const int activeFrame = s_ActivePresentFrameCount.load();
    const bool shouldLog = IsScanDelayElapsed() && (manager || entry);
    int currentCount = -1;
    if (shouldLog) {
        currentCount = s_ParentSubmitProducerLogCount.fetch_add(1);
    }

    if (shouldLog && currentCount >= 0 && currentCount < kMaxParentSubmitProducerLogs) {
        const uintptr_t moduleBase = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
        const uintptr_t returnAddress = reinterpret_cast<uintptr_t>(_ReturnAddress());
        const uintptr_t managerAddress = reinterpret_cast<uintptr_t>(manager);
        const uintptr_t entryAddress = reinterpret_cast<uintptr_t>(entry);
        uint32_t managerFlags = 0;
        uint32_t managerSubmitted80Count = 0;
        uint32_t managerSubmittedD0Count = 0;
        uint32_t entryFlags = 0;
        uint32_t entrySubmitted80Count = 0;
        uint32_t entrySubmittedD0Count = 0;
        if (managerAddress) {
            TryReadMemoryBytes(managerAddress + 0x3B4, &managerFlags, sizeof(managerFlags));
            TryReadMemoryBytes(managerAddress + 0x3BC, &managerSubmitted80Count, sizeof(managerSubmitted80Count));
            TryReadMemoryBytes(managerAddress + 0x3C0, &managerSubmittedD0Count, sizeof(managerSubmittedD0Count));
        }
        if (entryAddress) {
            TryReadMemoryBytes(entryAddress + 0x3B4, &entryFlags, sizeof(entryFlags));
            TryReadMemoryBytes(entryAddress + 0x3BC, &entrySubmitted80Count, sizeof(entrySubmitted80Count));
            TryReadMemoryBytes(entryAddress + 0x3C0, &entrySubmittedD0Count, sizeof(entrySubmittedD0Count));
        }

        KAI_Log("[VR Mod] ParentSubmitProducer #%d: Manager=%p Entry=%p ActiveFrame=%d Return=%p ReturnOffset=0x%llX ManagerFlags3B4=0x%08X ManagerCount80_3BC=%u ManagerCountD0_3C0=%u EntryFlags3B4=0x%08X EntryCount80_3BC=%u EntryCountD0_3C0=%u",
            currentCount + 1,
            manager,
            entry,
            activeFrame,
            reinterpret_cast<void*>(returnAddress),
            moduleBase && returnAddress >= moduleBase ? static_cast<unsigned long long>(returnAddress - moduleBase) : 0ULL,
            managerFlags,
            managerSubmitted80Count,
            managerSubmittedD0Count,
            entryFlags,
            entrySubmitted80Count,
            entrySubmittedD0Count);

        LogRuntimeCallerDisassembly("ParentSubmitProducerCaller", returnAddress);

        uintptr_t stackValues[12] = {};
        const uintptr_t returnAddressSlot = reinterpret_cast<uintptr_t>(_AddressOfReturnAddress());
        const bool stackRead = TryReadMemoryBytes(returnAddressSlot, stackValues, sizeof(stackValues));
        KAI_Log("[VR Mod] ParentSubmitProducerDetail #%d: Manager=%p Entry=%p ActiveFrame=%d ReturnOffset=0x%llX ReturnSlot=%p StackRead=%s",
            currentCount + 1,
            manager,
            entry,
            activeFrame,
            moduleBase && returnAddress >= moduleBase ? static_cast<unsigned long long>(returnAddress - moduleBase) : 0ULL,
            reinterpret_cast<void*>(returnAddressSlot),
            stackRead ? "YES" : "NO");
        if (stackRead) {
            for (int i = 0; i < 12; ++i) {
                KAI_Log("  ParentSubmitProducerStack[%02X]=%p", i * 8, reinterpret_cast<void*>(stackValues[i]));
            }
        }

        LogParentSubmitProducerRegion("Manager", managerAddress, activeFrame);
        LogParentSubmitProducerRegion("Entry", entryAddress, activeFrame);
    }

    const uintptr_t result = oParentSubmitProducer ? oParentSubmitProducer(manager, entry) : 0;

    if (shouldLog && currentCount >= 0 && currentCount < kMaxParentSubmitProducerLogs) {
        const uintptr_t managerAddress = reinterpret_cast<uintptr_t>(manager);
        uint32_t managerFlagsAfter = 0;
        uint32_t managerSubmitted80CountAfter = 0;
        uint32_t managerSubmittedD0CountAfter = 0;
        if (managerAddress) {
            TryReadMemoryBytes(managerAddress + 0x3B4, &managerFlagsAfter, sizeof(managerFlagsAfter));
            TryReadMemoryBytes(managerAddress + 0x3BC, &managerSubmitted80CountAfter, sizeof(managerSubmitted80CountAfter));
            TryReadMemoryBytes(managerAddress + 0x3C0, &managerSubmittedD0CountAfter, sizeof(managerSubmittedD0CountAfter));
        }
        KAI_Log("[VR Mod] ParentSubmitProducerAfter #%d: Manager=%p Entry=%p ActiveFrame=%d Result=%p ManagerFlags3B4=0x%08X ManagerCount80_3BC=%u ManagerCountD0_3C0=%u",
            currentCount + 1,
            manager,
            entry,
            activeFrame,
            reinterpret_cast<void*>(result),
            managerFlagsAfter,
            managerSubmitted80CountAfter,
            managerSubmittedD0CountAfter);
    }

    return result;
}

uintptr_t __fastcall hkParentSubmit(int kind, void* source, unsigned int size) {
    const int activeFrame = s_ActivePresentFrameCount.load();
    const bool canInspect = IsScanDelayElapsed() && source && size >= sizeof(XMFLOAT4X4);
    const uintptr_t sourceAddress = reinterpret_cast<uintptr_t>(source);
    const uintptr_t moduleBase = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
    const uintptr_t returnAddress = reinterpret_cast<uintptr_t>(_ReturnAddress());
    bool matrixAt0 = false;
    bool matrixAt40 = false;
    MatrixLayout layout0 = MatrixLayout::RowMajor;
    MatrixLayout layout40 = MatrixLayout::RowMajor;
    const char* matrixKind0 = nullptr;
    const char* matrixKind40 = nullptr;
    XMFLOAT4X4 normalized0 = {};
    XMFLOAT4X4 normalized40 = {};

    if (canInspect) {
        XMFLOAT4X4 raw = {};
        if (TryReadMemoryBytes(sourceAddress, &raw, sizeof(raw)) &&
            TryClassifyMatrix(raw, layout0, matrixKind0, normalized0) &&
            !IsIdentityMatrix(normalized0)) {
            matrixAt0 = true;
        }
    }

    if (canInspect && size >= 0x40 + sizeof(XMFLOAT4X4)) {
        XMFLOAT4X4 raw = {};
        if (TryReadMemoryBytes(sourceAddress + 0x40, &raw, sizeof(raw)) &&
            TryClassifyMatrix(raw, layout40, matrixKind40, normalized40) &&
            !IsIdentityMatrix(normalized40)) {
            matrixAt40 = true;
        }
    }

    const bool shouldLog = canInspect && (size == 0xD0 || matrixAt0 || matrixAt40);
    const bool shouldLogBranch = canInspect && (kind != 1 || size != 0x80);
    const uintptr_t returnOffset = moduleBase && returnAddress >= moduleBase ? returnAddress - moduleBase : 0;

    if (shouldLogBranch) {
        RecordParentSubmitBranchRanking(kind, size, returnOffset, sourceAddress, activeFrame);
        TryApplyParentSubmitKind2WriteProbe(kind, size, returnOffset, sourceAddress, activeFrame);

        const int branchIndex = s_ParentSubmitBranchLogCount.fetch_add(1);
        if (branchIndex >= 0 && branchIndex < kMaxParentSubmitBranchLogs) {
            KAI_Log("[VR Mod] ParentSubmitBranch #%d: Kind=%d Source=%p Size=%u ActiveFrame=%d Return=%p ReturnOffset=0x%llX MatrixAt0=%s Layout0=%s MatrixKind0=%s MatrixAt40=%s Layout40=%s MatrixKind40=%s",
                branchIndex + 1,
                kind,
                source,
                size,
                activeFrame,
                reinterpret_cast<void*>(returnAddress),
                static_cast<unsigned long long>(returnOffset),
                matrixAt0 ? "YES" : "NO",
                matrixAt0 ? LayoutName(layout0) : "None",
                matrixAt0 && matrixKind0 ? matrixKind0 : "None",
                matrixAt40 ? "YES" : "NO",
                matrixAt40 ? LayoutName(layout40) : "None",
                matrixAt40 && matrixKind40 ? matrixKind40 : "None");

            if (matrixAt0) {
                KAI_Log("  ParentSubmitBranchM0R0: [%.4f, %.4f, %.4f, %.4f]", normalized0._11, normalized0._12, normalized0._13, normalized0._14);
                KAI_Log("  ParentSubmitBranchM0R1: [%.4f, %.4f, %.4f, %.4f]", normalized0._21, normalized0._22, normalized0._23, normalized0._24);
                KAI_Log("  ParentSubmitBranchM0R2: [%.4f, %.4f, %.4f, %.4f]", normalized0._31, normalized0._32, normalized0._33, normalized0._34);
                KAI_Log("  ParentSubmitBranchM0R3: [%.4f, %.4f, %.4f, %.4f]", normalized0._41, normalized0._42, normalized0._43, normalized0._44);
            }

            if (matrixAt40) {
                KAI_Log("  ParentSubmitBranchM40R0: [%.4f, %.4f, %.4f, %.4f]", normalized40._11, normalized40._12, normalized40._13, normalized40._14);
                KAI_Log("  ParentSubmitBranchM40R1: [%.4f, %.4f, %.4f, %.4f]", normalized40._21, normalized40._22, normalized40._23, normalized40._24);
                KAI_Log("  ParentSubmitBranchM40R2: [%.4f, %.4f, %.4f, %.4f]", normalized40._31, normalized40._32, normalized40._33, normalized40._34);
                KAI_Log("  ParentSubmitBranchM40R3: [%.4f, %.4f, %.4f, %.4f]", normalized40._41, normalized40._42, normalized40._43, normalized40._44);
            }

            const UINT vectorBytes = size < 0x80 ? size : 0x80;
            for (UINT offset = 0; offset + sizeof(XMFLOAT4) <= vectorBytes; offset += sizeof(XMFLOAT4)) {
                XMFLOAT4 value = {};
                if (TryReadMemoryBytes(sourceAddress + offset, &value, sizeof(value))) {
                    KAI_Log("  ParentSubmitBranchV%02X: [%.6f, %.6f, %.6f, %.6f]",
                        offset,
                        value.x,
                        value.y,
                        value.z,
                        value.w);
                }
            }
        }
    }

    int currentCount = -1;
    if (shouldLog) {
        currentCount = s_ParentSubmitLogCount.fetch_add(1);
    }

    if (shouldLog && currentCount >= 0 && currentCount < kMaxParentSubmitLogs) {
        KAI_Log("[VR Mod] ParentSubmit #%d: Kind=%d Source=%p Size=%u ActiveFrame=%d Return=%p ReturnOffset=0x%llX MatrixAt0=%s Layout0=%s MatrixKind0=%s MatrixAt40=%s Layout40=%s MatrixKind40=%s",
            currentCount + 1,
            kind,
            source,
            size,
            activeFrame,
            reinterpret_cast<void*>(returnAddress),
            static_cast<unsigned long long>(returnOffset),
            matrixAt0 ? "YES" : "NO",
            matrixAt0 ? LayoutName(layout0) : "None",
            matrixAt0 && matrixKind0 ? matrixKind0 : "None",
            matrixAt40 ? "YES" : "NO",
            matrixAt40 ? LayoutName(layout40) : "None",
            matrixAt40 && matrixKind40 ? matrixKind40 : "None");

        if (matrixAt0) {
            KAI_Log("  ParentSubmitM0R0: [%.4f, %.4f, %.4f, %.4f]", normalized0._11, normalized0._12, normalized0._13, normalized0._14);
            KAI_Log("  ParentSubmitM0R1: [%.4f, %.4f, %.4f, %.4f]", normalized0._21, normalized0._22, normalized0._23, normalized0._24);
            KAI_Log("  ParentSubmitM0R2: [%.4f, %.4f, %.4f, %.4f]", normalized0._31, normalized0._32, normalized0._33, normalized0._34);
            KAI_Log("  ParentSubmitM0R3: [%.4f, %.4f, %.4f, %.4f]", normalized0._41, normalized0._42, normalized0._43, normalized0._44);
        }

        if (matrixAt40) {
            KAI_Log("  ParentSubmitM40R0: [%.4f, %.4f, %.4f, %.4f]", normalized40._11, normalized40._12, normalized40._13, normalized40._14);
            KAI_Log("  ParentSubmitM40R1: [%.4f, %.4f, %.4f, %.4f]", normalized40._21, normalized40._22, normalized40._23, normalized40._24);
            KAI_Log("  ParentSubmitM40R2: [%.4f, %.4f, %.4f, %.4f]", normalized40._31, normalized40._32, normalized40._33, normalized40._34);
            KAI_Log("  ParentSubmitM40R3: [%.4f, %.4f, %.4f, %.4f]", normalized40._41, normalized40._42, normalized40._43, normalized40._44);
        }

        const int detailIndex = s_ParentSubmitDetailLogCount.fetch_add(1);
        if (detailIndex < kMaxParentSubmitDetailLogs) {
            LogRuntimeCallerDisassembly("ParentSubmitCaller", returnAddress);

            uintptr_t stackValues[8] = {};
            const uintptr_t returnAddressSlot = reinterpret_cast<uintptr_t>(_AddressOfReturnAddress());
            const bool stackRead = TryReadMemoryBytes(returnAddressSlot, stackValues, sizeof(stackValues));
            KAI_Log("[VR Mod] ParentSubmitDetail #%d: Kind=%d Source=%p Size=%u ActiveFrame=%d ReturnOffset=0x%llX ReturnSlot=%p StackRead=%s",
                detailIndex + 1,
                kind,
                source,
                size,
                activeFrame,
                static_cast<unsigned long long>(returnOffset),
                reinterpret_cast<void*>(returnAddressSlot),
                stackRead ? "YES" : "NO");
            if (stackRead) {
                for (int i = 0; i < 8; ++i) {
                    KAI_Log("  ParentSubmitStack[%02X]=%p", i * 8, reinterpret_cast<void*>(stackValues[i]));
                }
            }

            const UINT vectorBytes = size < 0x80 ? size : 0x80;
            for (UINT offset = 0; offset + sizeof(XMFLOAT4) <= vectorBytes; offset += sizeof(XMFLOAT4)) {
                XMFLOAT4 value = {};
                if (TryReadMemoryBytes(sourceAddress + offset, &value, sizeof(value))) {
                    KAI_Log("  ParentSubmitV%02X: [%.6f, %.6f, %.6f, %.6f]",
                        offset,
                        value.x,
                        value.y,
                        value.z,
                        value.w);
                }
            }
        }
    }

    return oParentSubmit ? oParentSubmit(kind, source, size) : 0;
}

void* __fastcall hkCopyToUploadDirect(void* dst, const void* src, size_t size) {
    const uintptr_t moduleBase = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
    const uintptr_t returnAddress = reinterpret_cast<uintptr_t>(_ReturnAddress());
    const uintptr_t returnOffset = moduleBase && returnAddress >= moduleBase ? returnAddress - moduleBase : 0;
    const bool targetCaller = returnOffset == 0x2B56DA;
    const int activeFrameBefore = s_ActivePresentFrameCount.load();
    const uintptr_t dstAddress = reinterpret_cast<uintptr_t>(dst);
    const uintptr_t srcAddress = reinterpret_cast<uintptr_t>(src);
    const bool activeDiagnosticsReady = activeFrameBefore > 0 && IsScanDelayElapsed();
    if (activeDiagnosticsReady && targetCaller && srcAddress) {
        s_CopyToUploadKnownUpstreamBase.store(srcAddress);
    }
    const uintptr_t knownUpstreamBase = s_CopyToUploadKnownUpstreamBase.load();
    const bool upstreamWrite =
        activeDiagnosticsReady &&
        knownUpstreamBase &&
        dstAddress >= knownUpstreamBase &&
        dstAddress < knownUpstreamBase + 0x1000 &&
        !targetCaller;
    const bool diagnosticsReady = activeDiagnosticsReady && targetCaller;
    int currentCount = -1;
    TemporaryMatrixWrite managerSourceProbeWrites[2] = {};
    int managerSourceProbeWriteCount = 0;
    std::unique_lock<std::mutex> managerSourceProbeLock(g_CopyToUploadManagerSourceWriteProbeMutex, std::defer_lock);

    if (diagnosticsReady) {
        currentCount = s_CopyToUploadDirectLogCount.fetch_add(1);
        if (currentCount < kMaxCopyToUploadDirectLogs) {
            KAI_Log("[VR Mod] CopyToUploadDirect #%d: Dst=%p Src=%p Size=%llu Return=%p ReturnOffset=0x%llX ActiveFrame=%d",
                currentCount + 1,
                dst,
                src,
                static_cast<unsigned long long>(size),
                reinterpret_cast<void*>(returnAddress),
                static_cast<unsigned long long>(returnOffset),
                activeFrameBefore);
        }
    }

    if (upstreamWrite && returnOffset == 0x21F18A && size == 0x80) {
        managerSourceProbeLock = std::unique_lock<std::mutex>(g_CopyToUploadManagerSourceWriteProbeMutex, std::try_to_lock);
        if (managerSourceProbeLock.owns_lock()) {
            managerSourceProbeWriteCount = TryApplyCopyToUploadManagerSourceWriteProbe(
                srcAddress,
                size,
                returnOffset,
                activeFrameBefore,
                managerSourceProbeWrites,
                static_cast<int>(sizeof(managerSourceProbeWrites) / sizeof(managerSourceProbeWrites[0])));
        }
    }

    void* result = oCopyToUpload ? oCopyToUpload(dst, src, size) : dst;

    if (managerSourceProbeWriteCount > 0) {
        RestoreTemporaryMatrixWrites(managerSourceProbeWrites, managerSourceProbeWriteCount);
    }

    if (diagnosticsReady && currentCount >= 0 && currentCount < kMaxCopyToUploadDirectLogs) {
        const int activeFrame = s_ActivePresentFrameCount.load();
        if (srcAddress && size >= sizeof(XMFLOAT4X4)) {
            LogTargetSourceMatrixSnapshot((currentCount * 4) + 1, "CopyDirectSrc0", srcAddress, srcAddress, activeFrame);
        }
        if (srcAddress && size >= 0x40 + sizeof(XMFLOAT4X4)) {
            LogTargetSourceMatrixSnapshot((currentCount * 4) + 2, "CopyDirectSrc40", srcAddress + 0x40, srcAddress, activeFrame);
        }
        if (dstAddress && size >= sizeof(XMFLOAT4X4)) {
            LogTargetSourceMatrixSnapshot((currentCount * 4) + 3, "CopyDirectDst0", dstAddress, dstAddress, activeFrame);
        }
        if (dstAddress && size >= 0x40 + sizeof(XMFLOAT4X4)) {
            LogTargetSourceMatrixSnapshot((currentCount * 4) + 4, "CopyDirectDst40", dstAddress + 0x40, dstAddress, activeFrame);
        }

        if (srcAddress && size >= 0x40 + sizeof(XMFLOAT4X4) && kEnableTargetUpstreamOneShotAccessTrace) {
            std::lock_guard<std::mutex> lock(g_TargetSourceGuardMutex);
            if (!g_TargetUpstreamGuardArmed &&
                s_TargetUpstreamAccessTraceLogCount.load() < kMaxTargetUpstreamAccessTraceLogs) {
                ArmTargetUpstreamGuardLocked(srcAddress + 0x40, srcAddress, returnAddress);
            }
        }
    }

    if (upstreamWrite) {
        const int upstreamCount = s_CopyToUploadUpstreamWriteLogCount.fetch_add(1);
        if (upstreamCount < kMaxCopyToUploadUpstreamWriteLogs) {
            const int activeFrame = s_ActivePresentFrameCount.load();
            KAI_Log("[VR Mod] CopyToUploadUpstreamWrite #%d: Dst=%p Src=%p Size=%llu KnownBase=%p Return=%p ReturnOffset=0x%llX ActiveFrame=%d",
                upstreamCount + 1,
                dst,
                src,
                static_cast<unsigned long long>(size),
                reinterpret_cast<void*>(knownUpstreamBase),
                reinterpret_cast<void*>(returnAddress),
                static_cast<unsigned long long>(returnOffset),
                activeFrame);

            if (srcAddress && size >= sizeof(XMFLOAT4X4)) {
                LogTargetSourceMatrixSnapshot(1000 + (upstreamCount * 4) + 1, "UpstreamWriteSrc0", srcAddress, srcAddress, activeFrame);
            }
            if (srcAddress && size >= 0x40 + sizeof(XMFLOAT4X4)) {
                LogTargetSourceMatrixSnapshot(1000 + (upstreamCount * 4) + 2, "UpstreamWriteSrc40", srcAddress + 0x40, srcAddress, activeFrame);
            }
            if (dstAddress && size >= sizeof(XMFLOAT4X4)) {
                LogTargetSourceMatrixSnapshot(1000 + (upstreamCount * 4) + 3, "UpstreamWriteDst0", dstAddress, dstAddress, activeFrame);
            }
            if (dstAddress && size >= 0x40 + sizeof(XMFLOAT4X4)) {
                LogTargetSourceMatrixSnapshot(1000 + (upstreamCount * 4) + 4, "UpstreamWriteDst40", dstAddress + 0x40, dstAddress, activeFrame);
            }

            LogRuntimeCallerDisassembly("CopyToUploadUpstreamWriteCaller", returnAddress);
        }
    }

    return result;
}

void LogRuntimeCallerDisassembly(const char* label, uintptr_t returnAddress) {
    if (!returnAddress) {
        return;
    }

    {
        std::lock_guard<std::mutex> lock(g_RuntimeCallerDisasmMutex);
        if (g_RuntimeCallerDisasmLogged.find(returnAddress) != g_RuntimeCallerDisasmLogged.end()) {
            return;
        }
        g_RuntimeCallerDisasmLogged.insert(returnAddress);
    }

    const uintptr_t moduleBase = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
    const uintptr_t callSite = returnAddress >= 5 ? returnAddress - 5 : 0;
    uintptr_t callTarget = 0;
    const bool decodedCallTarget = callSite && TryDecodeRelativeCallTarget(callSite, callTarget);
    if (callSite) {
        BYTE callsiteBytes[32] = {};
        const uintptr_t callsiteBytesStart = callSite >= 16 ? callSite - 16 : callSite;
        const size_t callsiteByteCount = TryReadMemoryBytes(callsiteBytesStart, callsiteBytes, sizeof(callsiteBytes))
            ? sizeof(callsiteBytes)
            : 0;
        char callsiteBytesText[3 * 32 + 1] = {};
        FormatBytes(callsiteBytes, callsiteByteCount, callsiteBytesText, sizeof(callsiteBytesText));
        KAI_Log("[VR Mod] CameraWriterCallerCallsite[%s]: ReturnAddress=%p ReturnOffset=0x%llX CallSite=%p CallSiteOffset=0x%llX CallTarget=%p CallTargetOffset=0x%llX Decoded=%s BytesStart=%p Bytes=%s",
            label ? label : "Unknown",
            reinterpret_cast<void*>(returnAddress),
            moduleBase && returnAddress >= moduleBase ? static_cast<unsigned long long>(returnAddress - moduleBase) : 0ULL,
            reinterpret_cast<void*>(callSite),
            moduleBase && callSite >= moduleBase ? static_cast<unsigned long long>(callSite - moduleBase) : 0ULL,
            decodedCallTarget ? reinterpret_cast<void*>(callTarget) : nullptr,
            decodedCallTarget && moduleBase && callTarget >= moduleBase ? static_cast<unsigned long long>(callTarget - moduleBase) : 0ULL,
            decodedCallTarget ? "YES" : "NO",
            reinterpret_cast<void*>(callsiteBytesStart),
            callsiteBytesText);
    }

    const uintptr_t wideStartAddress = returnAddress >= 0xC0 ? returnAddress - 0xC0 : returnAddress;
    BYTE wideBytes[128] = {};
    const size_t wideByteCount = TryReadMemoryBytes(wideStartAddress, wideBytes, sizeof(wideBytes))
        ? sizeof(wideBytes)
        : 0;
    if (wideByteCount > 0) {
        char wideBytesText[3 * 128 + 1] = {};
        FormatBytes(wideBytes, wideByteCount, wideBytesText, sizeof(wideBytesText));
        KAI_Log("[VR Mod] CameraWriterCallerBytesWide[%s]: ReturnAddress=%p ReturnOffset=0x%llX Start=%p StartOffset=0x%llX Bytes=%s",
            label ? label : "Unknown",
            reinterpret_cast<void*>(returnAddress),
            moduleBase && returnAddress >= moduleBase ? static_cast<unsigned long long>(returnAddress - moduleBase) : 0ULL,
            reinterpret_cast<void*>(wideStartAddress),
            moduleBase && wideStartAddress >= moduleBase ? static_cast<unsigned long long>(wideStartAddress - moduleBase) : 0ULL,
            wideBytesText);
    }

    const uintptr_t startAddress = returnAddress >= 0x30 ? returnAddress - 0x30 : returnAddress;
    MEMORY_BASIC_INFORMATION mbi = {};
    if (!VirtualQuery(reinterpret_cast<void*>(startAddress), &mbi, sizeof(mbi)) ||
        mbi.State != MEM_COMMIT ||
        !IsReadablePageProtection(mbi.Protect)) {
        KAI_Log("[VR Mod] CameraWriterCallerDisasmFailed[%s]: ReturnAddress=%p Start=%p State=0x%X Protect=0x%X",
            label ? label : "Unknown",
            reinterpret_cast<void*>(returnAddress),
            reinterpret_cast<void*>(startAddress),
            mbi.State,
            mbi.Protect);
        return;
    }

    const uintptr_t regionStart = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
    const uintptr_t regionEnd = regionStart + mbi.RegionSize;
    const size_t readableBytes = startAddress >= regionStart && startAddress < regionEnd
        ? static_cast<size_t>((std::min)(static_cast<uintptr_t>(0x90), regionEnd - startAddress))
        : 0;
    if (readableBytes == 0) {
        KAI_Log("[VR Mod] CameraWriterCallerDisasmFailed[%s]: ReturnAddress=%p Start=%p Reason=NoReadableBytes",
            label ? label : "Unknown",
            reinterpret_cast<void*>(returnAddress),
            reinterpret_cast<void*>(startAddress));
        return;
    }

    const BYTE* code = reinterpret_cast<const BYTE*>(startAddress);
    char bytesText[3 * 0x90 + 1] = {};
    FormatBytes(code, readableBytes, bytesText, sizeof(bytesText));
    KAI_Log("[VR Mod] CameraWriterCallerBytes[%s]: ReturnAddress=%p ReturnOffset=0x%llX Start=%p Bytes=%s",
        label ? label : "Unknown",
        reinterpret_cast<void*>(returnAddress),
        moduleBase && returnAddress >= moduleBase ? static_cast<unsigned long long>(returnAddress - moduleBase) : 0ULL,
        reinterpret_cast<void*>(startAddress),
        bytesText);

    csh capstoneHandle = 0;
    const cs_err openResult = cs_open(CS_ARCH_X86, CS_MODE_64, &capstoneHandle);
    if (openResult != CS_ERR_OK) {
        KAI_Log("[VR Mod] CameraWriterCallerDisasmFailed[%s]: cs_open error=%d",
            label ? label : "Unknown",
            static_cast<int>(openResult));
        return;
    }

    cs_option(capstoneHandle, CS_OPT_DETAIL, CS_OPT_OFF);
    cs_insn* instructions = nullptr;
    const size_t count = cs_disasm(capstoneHandle, code, readableBytes, startAddress, 32, &instructions);
    if (count == 0 || !instructions) {
        cs_close(&capstoneHandle);
        return;
    }

    for (size_t i = 0; i < count; ++i) {
        char instructionBytes[64] = {};
        FormatBytes(instructions[i].bytes, instructions[i].size, instructionBytes, sizeof(instructionBytes));
        KAI_Log("[VR Mod] CameraWriterCallerDisasm[%s] #%llu: Address=%p Offset=0x%llX Bytes=%s Instruction=%s %s",
            label ? label : "Unknown",
            static_cast<unsigned long long>(i + 1),
            reinterpret_cast<void*>(static_cast<uintptr_t>(instructions[i].address)),
            moduleBase && static_cast<uintptr_t>(instructions[i].address) >= moduleBase
                ? static_cast<unsigned long long>(static_cast<uintptr_t>(instructions[i].address) - moduleBase)
                : 0ULL,
            instructionBytes,
            instructions[i].mnemonic,
            instructions[i].op_str);
    }

    cs_free(instructions, count);
    cs_close(&capstoneHandle);
}

void LogKnownCameraWriterDisassembly() {
    bool expected = false;
    if (!s_CameraWriterDisasmLogged.compare_exchange_strong(expected, true)) {
        return;
    }

    const HMODULE module = GetModuleHandleA(nullptr);
    const uintptr_t moduleBase = reinterpret_cast<uintptr_t>(module);
    if (!moduleBase) {
        KAI_Log("[VR Mod] CameraWriterDisasmFailed: Main module base unavailable.");
        return;
    }

    KAI_Log("[VR Mod] CameraWriterDisasmBase: ModuleBase=%p CopyToUploadOffset=0x5442DE CopyToUploadEntryOffset=0x5442F0 UpstreamWriterOffsets=0x5445A0,0x5445C4",
        reinterpret_cast<void*>(moduleBase));

    csh capstoneHandle = 0;
    const cs_err openResult = cs_open(CS_ARCH_X86, CS_MODE_64, &capstoneHandle);
    if (openResult != CS_ERR_OK) {
        KAI_Log("[VR Mod] CameraWriterDisasmFailed: cs_open error=%d", static_cast<int>(openResult));
        return;
    }

    cs_option(capstoneHandle, CS_OPT_DETAIL, CS_OPT_OFF);
    LogDisassemblyBlock(capstoneHandle, "CopyToUploadCallerWide", moduleBase, 0x2B561E, 0x140, 80);
    LogDisassemblyBlock(capstoneHandle, "CopySourcePrep", moduleBase, 0x5441F0, 0x160, 96);
    LogDisassemblyBlock(capstoneHandle, "CopyToUpload", moduleBase, 0x5442D0, 64);
    LogDisassemblyBlock(capstoneHandle, "CopyToUploadEntryF0", moduleBase, 0x5442F0, 64);
    LogDisassemblyBlock(capstoneHandle, "UpstreamWriterA", moduleBase, 0x544590, 64);
    LogDisassemblyBlock(capstoneHandle, "UpstreamWriterB", moduleBase, 0x5445C0, 48);
    LogDisassemblyBlock(capstoneHandle, "ParentSubmitProducerFull", moduleBase, 0x21F100, 0x420, 180);
    cs_close(&capstoneHandle);
}

bool ReapplyTargetSourceGuardLocked() {
    if (!g_TargetSourceGuardPage || !g_TargetSourceGuardPageSize || !g_TargetSourceGuardProtect) {
        return false;
    }

    DWORD oldProtect = 0;
    const BOOL ok = VirtualProtect(
        reinterpret_cast<void*>(g_TargetSourceGuardPage),
        g_TargetSourceGuardPageSize,
        g_TargetSourceGuardProtect | PAGE_GUARD,
        &oldProtect);
    g_TargetSourceGuardArmed = ok != FALSE;
    return g_TargetSourceGuardArmed;
}

bool ReapplyTargetUpstreamGuardLocked() {
    if (!g_TargetUpstreamGuardPage || !g_TargetUpstreamGuardPageSize || !g_TargetUpstreamGuardProtect) {
        return false;
    }

    DWORD oldProtect = 0;
    const BOOL ok = VirtualProtect(
        reinterpret_cast<void*>(g_TargetUpstreamGuardPage),
        g_TargetUpstreamGuardPageSize,
        g_TargetUpstreamGuardProtect | PAGE_GUARD,
        &oldProtect);
    g_TargetUpstreamGuardArmed = ok != FALSE;
    return g_TargetUpstreamGuardArmed;
}

bool EnsureTargetSourceVehLocked(const char* reason) {
    if (g_TargetSourceVehHandle) {
        return true;
    }

    g_TargetSourceVehHandle = AddVectoredExceptionHandler(1, TargetSourceGuardVeh);
    int currentCount = s_TargetSourceGuardLogCount.fetch_add(1);
    if (currentCount < kMaxTargetSourceGuardLogs) {
        KAI_Log("[VR Mod] TargetSourceGuardVEH #%d: Handle=%p Reason=%s",
            currentCount + 1,
            g_TargetSourceVehHandle,
            reason ? reason : "Unknown");
    }

    return g_TargetSourceVehHandle != nullptr;
}

void ArmTargetUpstreamGuardLocked(uintptr_t matrixAddress, uintptr_t sourceBase, uintptr_t copyRip) {
    if (!matrixAddress) {
        return;
    }

    if (!EnsureTargetSourceVehLocked("UpstreamOneShot")) {
        int currentCount = s_TargetUpstreamGuardLogCount.fetch_add(1);
        if (currentCount < kMaxTargetUpstreamGuardLogs) {
            KAI_Log("[VR Mod] TargetUpstreamGuardArmFailed #%d: Matrix=%p Base=%p CopyRIP=%p Reason=VEHInstallFailed",
                currentCount + 1,
                reinterpret_cast<void*>(matrixAddress),
                reinterpret_cast<void*>(sourceBase),
                reinterpret_cast<void*>(copyRip));
        }
        return;
    }

    MEMORY_BASIC_INFORMATION mbi = {};
    if (!VirtualQuery(reinterpret_cast<void*>(matrixAddress), &mbi, sizeof(mbi)) ||
        mbi.State != MEM_COMMIT ||
        !IsWritablePageProtection(mbi.Protect)) {
        int currentCount = s_TargetUpstreamGuardLogCount.fetch_add(1);
        if (currentCount < kMaxTargetUpstreamGuardLogs) {
            KAI_Log("[VR Mod] TargetUpstreamGuardArmFailed #%d: Matrix=%p Base=%p CopyRIP=%p State=0x%X Protect=0x%X",
                currentCount + 1,
                reinterpret_cast<void*>(matrixAddress),
                reinterpret_cast<void*>(sourceBase),
                reinterpret_cast<void*>(copyRip),
                mbi.State,
                mbi.Protect);
        }
        return;
    }

    const uintptr_t page = PageBaseForAddress(matrixAddress);
    const bool pageChanged = page != g_TargetUpstreamGuardPage || matrixAddress != g_TargetUpstreamGuardMatrix;
    g_TargetUpstreamGuardPage = page;
    g_TargetUpstreamGuardMatrix = matrixAddress;
    g_TargetUpstreamGuardPageSize = GetSystemPageSize();
    g_TargetUpstreamGuardProtect = mbi.Protect & ~PAGE_GUARD;

    if (ReapplyTargetUpstreamGuardLocked() && pageChanged) {
        int currentCount = s_TargetUpstreamGuardLogCount.fetch_add(1);
        if (currentCount < kMaxTargetUpstreamGuardLogs) {
            const char* label = (!kEnableTargetUpstreamGuard && kEnableTargetUpstreamOneShotAccessTrace)
                ? "TargetUpstreamOneShotArm"
                : "TargetUpstreamGuardArm";
            KAI_Log("[VR Mod] %s #%d: Page=%p Matrix=%p Base=%p CopyRIP=%p Protect=0x%X PageSize=%llu",
                label,
                currentCount + 1,
                reinterpret_cast<void*>(g_TargetUpstreamGuardPage),
                reinterpret_cast<void*>(g_TargetUpstreamGuardMatrix),
                reinterpret_cast<void*>(sourceBase),
                reinterpret_cast<void*>(copyRip),
                g_TargetUpstreamGuardProtect,
                static_cast<unsigned long long>(g_TargetUpstreamGuardPageSize));
        }
    }
}

void ArmPendingTargetUpstreamGuardLocked() {
    if (!g_TargetUpstreamPendingMatrix) {
        return;
    }

    const uintptr_t matrix = g_TargetUpstreamPendingMatrix;
    const uintptr_t base = g_TargetUpstreamPendingBase;
    const uintptr_t copyRip = g_TargetUpstreamPendingCopyRip;
    g_TargetUpstreamPendingMatrix = 0;
    g_TargetUpstreamPendingBase = 0;
    g_TargetUpstreamPendingCopyRip = 0;
    g_TargetUpstreamLastCandidateMatrix = matrix;

    if (!kEnableTargetUpstreamGuard && !kEnableTargetUpstreamOneShotAccessTrace) {
        int currentCount = s_TargetUpstreamGuardLogCount.fetch_add(1);
        if (currentCount < kMaxTargetUpstreamGuardLogs) {
            KAI_Log("[VR Mod] TargetUpstreamGuardSkipped #%d: Matrix=%p Base=%p CopyRIP=%p Reason=DisabledAfterCrash WriterRIPsSeen=0x1405445A0,0x1405445C4",
                currentCount + 1,
                reinterpret_cast<void*>(matrix),
                reinterpret_cast<void*>(base),
                reinterpret_cast<void*>(copyRip));
        }
        return;
    }

    if (!kEnableTargetUpstreamGuard &&
        kEnableTargetUpstreamOneShotAccessTrace &&
        s_TargetUpstreamAccessTraceLogCount.load() >= kMaxTargetUpstreamAccessTraceLogs) {
        int currentCount = s_TargetUpstreamGuardLogCount.fetch_add(1);
        if (currentCount < kMaxTargetUpstreamGuardLogs) {
            KAI_Log("[VR Mod] TargetUpstreamGuardSkipped #%d: Matrix=%p Base=%p CopyRIP=%p Reason=OneShotTraceCapReached",
                currentCount + 1,
                reinterpret_cast<void*>(matrix),
                reinterpret_cast<void*>(base),
                reinterpret_cast<void*>(copyRip));
        }
        return;
    }

    ArmTargetUpstreamGuardLocked(matrix, base, copyRip);
}

void TemporarilyDisarmTargetSourceGuard(uintptr_t matrixAddress) {
    std::lock_guard<std::mutex> lock(g_TargetSourceGuardMutex);
    if (!g_TargetSourceGuardArmed || !g_TargetSourceGuardPage) {
        return;
    }

    if (PageBaseForAddress(matrixAddress) != g_TargetSourceGuardPage) {
        return;
    }

    DWORD oldProtect = 0;
    VirtualProtect(
        reinterpret_cast<void*>(g_TargetSourceGuardPage),
        g_TargetSourceGuardPageSize,
        g_TargetSourceGuardProtect,
        &oldProtect);
    g_TargetSourceGuardArmed = false;
}

void ArmTargetSourceGuardAfterUpload(uintptr_t matrixAddress) {
    if (!matrixAddress) {
        return;
    }

    if (kEnableTargetSourceReadTrace &&
        (!IsScanDelayElapsed() || s_ActivePresentFrameCount.load() <= 0)) {
        return;
    }

    if (kEnableTargetSourceReadTrace &&
        s_TargetSourceReadTraceFaultCount.load() >= kMaxTargetSourceReadTraceFaults) {
        return;
    }

    std::lock_guard<std::mutex> lock(g_TargetSourceGuardMutex);
    if (!EnsureTargetSourceVehLocked("SourceGuard")) {
        int currentCount = s_TargetSourceGuardLogCount.fetch_add(1);
        if (currentCount < kMaxTargetSourceGuardLogs) {
            KAI_Log("[VR Mod] TargetSourceGuardArmFailed #%d: Matrix=%p Reason=VEHInstallFailed",
                currentCount + 1,
                reinterpret_cast<void*>(matrixAddress));
        }
        return;
    }

    MEMORY_BASIC_INFORMATION mbi = {};
    if (!VirtualQuery(reinterpret_cast<void*>(matrixAddress), &mbi, sizeof(mbi)) ||
        mbi.State != MEM_COMMIT ||
        !IsGuardablePageProtection(mbi.Protect)) {
        int currentCount = s_TargetSourceGuardLogCount.fetch_add(1);
        if (currentCount < kMaxTargetSourceGuardLogs) {
            KAI_Log("[VR Mod] TargetSourceGuardArmFailed #%d: Matrix=%p State=0x%X Protect=0x%X",
                currentCount + 1,
                reinterpret_cast<void*>(matrixAddress),
                mbi.State,
                mbi.Protect);
        }
        return;
    }

    const uintptr_t page = PageBaseForAddress(matrixAddress);
    const bool pageChanged = page != g_TargetSourceGuardPage || matrixAddress != g_TargetSourceGuardMatrix;
    g_TargetSourceGuardPage = page;
    g_TargetSourceGuardMatrix = matrixAddress;
    g_TargetSourceGuardPageSize = GetSystemPageSize();
    g_TargetSourceGuardProtect = mbi.Protect & ~PAGE_GUARD;

    if (ReapplyTargetSourceGuardLocked() && pageChanged) {
        int currentCount = s_TargetSourceGuardLogCount.fetch_add(1);
        if (currentCount < kMaxTargetSourceGuardLogs) {
            KAI_Log("[VR Mod] TargetSourceGuardArm #%d: Page=%p Matrix=%p Protect=0x%X PageSize=%llu",
                currentCount + 1,
                reinterpret_cast<void*>(g_TargetSourceGuardPage),
                reinterpret_cast<void*>(g_TargetSourceGuardMatrix),
                g_TargetSourceGuardProtect,
                static_cast<unsigned long long>(g_TargetSourceGuardPageSize));
        }
    }

    ArmPendingTargetUpstreamGuardLocked();
}

bool IsTargetSourceMatrixAddress(uintptr_t address) {
    const uintptr_t matrix = g_TargetSourceGuardMatrix;
    return matrix && address >= matrix && address < matrix + sizeof(XMFLOAT4X4);
}

bool IsTargetUpstreamMatrixAddress(uintptr_t address) {
    const uintptr_t matrix = g_TargetUpstreamGuardMatrix;
    return matrix && address >= matrix && address < matrix + sizeof(XMFLOAT4X4);
}

LONG CALLBACK TargetSourceGuardVeh(PEXCEPTION_POINTERS exceptionInfo) {
    if (!exceptionInfo || !exceptionInfo->ExceptionRecord || !exceptionInfo->ContextRecord) {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    const DWORD code = exceptionInfo->ExceptionRecord->ExceptionCode;
    if (code == STATUS_SINGLE_STEP) {
        std::lock_guard<std::mutex> lock(g_TargetSourceGuardMutex);
        bool handled = false;
        if (g_TargetSourceGuardPage && !g_TargetSourceGuardArmed) {
            if (!kEnableTargetSourceReadTrace ||
                s_TargetSourceReadTraceFaultCount.load() < kMaxTargetSourceReadTraceFaults) {
                ReapplyTargetSourceGuardLocked();
            }
            handled = true;
        }
        if (kEnableTargetUpstreamGuard && g_TargetUpstreamGuardPage && !g_TargetUpstreamGuardArmed) {
            ReapplyTargetUpstreamGuardLocked();
            handled = true;
        }
        return handled ? EXCEPTION_CONTINUE_EXECUTION : EXCEPTION_CONTINUE_SEARCH;
    }

    if (code != STATUS_GUARD_PAGE_VIOLATION) {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    const uintptr_t faultAddress = exceptionInfo->ExceptionRecord->NumberParameters > 1
        ? static_cast<uintptr_t>(exceptionInfo->ExceptionRecord->ExceptionInformation[1])
        : 0;
    const ULONG_PTR accessType = exceptionInfo->ExceptionRecord->NumberParameters > 0
        ? exceptionInfo->ExceptionRecord->ExceptionInformation[0]
        : 0;

    bool ownsSourcePage = false;
    bool sourceInMatrix = false;
    bool ownsUpstreamPage = false;
    bool upstreamInMatrix = false;
    bool upstreamOneShotTrace = false;
    bool shouldSingleStepSource = false;
    bool shouldSingleStepUpstream = false;
    uintptr_t sourceMatrixAddress = 0;
    uintptr_t upstreamMatrixAddress = 0;
    {
        std::lock_guard<std::mutex> lock(g_TargetSourceGuardMutex);
        const uintptr_t faultPage = PageBaseForAddress(faultAddress);
        ownsSourcePage = g_TargetSourceGuardPage && faultPage == g_TargetSourceGuardPage;
        sourceInMatrix = ownsSourcePage && IsTargetSourceMatrixAddress(faultAddress);
        sourceMatrixAddress = g_TargetSourceGuardMatrix;
        ownsUpstreamPage = g_TargetUpstreamGuardPage && faultPage == g_TargetUpstreamGuardPage;
        upstreamInMatrix = ownsUpstreamPage && IsTargetUpstreamMatrixAddress(faultAddress);
        upstreamMatrixAddress = g_TargetUpstreamGuardMatrix;
        upstreamOneShotTrace = ownsUpstreamPage && !kEnableTargetUpstreamGuard && kEnableTargetUpstreamOneShotAccessTrace;
        if (ownsSourcePage) {
            g_TargetSourceGuardArmed = false;
            if (!kEnableTargetSourceReadTrace) {
                shouldSingleStepSource = true;
            } else {
                const int sourceFaultIndex = s_TargetSourceReadTraceFaultCount.fetch_add(1);
                shouldSingleStepSource = sourceFaultIndex < kMaxTargetSourceReadTraceFaults;
            }
        }
        if (ownsUpstreamPage) {
            g_TargetUpstreamGuardArmed = false;
            if (upstreamOneShotTrace) {
                g_TargetUpstreamGuardPage = 0;
                g_TargetUpstreamGuardMatrix = 0;
                g_TargetUpstreamGuardPageSize = 0;
                g_TargetUpstreamGuardProtect = 0;
            } else {
                shouldSingleStepUpstream = true;
            }
        }
        if (shouldSingleStepSource || shouldSingleStepUpstream) {
#ifdef _M_X64
            exceptionInfo->ContextRecord->EFlags |= 0x100;
#else
            exceptionInfo->ContextRecord->EFlags |= 0x100;
#endif
        }
    }

    if (!ownsSourcePage && !ownsUpstreamPage) {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    if (accessType == 1 && sourceInMatrix) {
#ifdef _M_X64
        const CONTEXT* ctx = exceptionInfo->ContextRecord;
        const uintptr_t rip = static_cast<uintptr_t>(ctx->Rip);
        const int activeFrame = s_ActivePresentFrameCount.load();
        const uintptr_t matrixByteOffset = faultAddress >= sourceMatrixAddress ? faultAddress - sourceMatrixAddress : 0;
        uintptr_t copyReturnAddress = 0;
        TryReadPointerValue(static_cast<uintptr_t>(ctx->Rsp) + (2 * sizeof(uintptr_t)), copyReturnAddress);
        uintptr_t upstreamMatrix = 0;
        uintptr_t upstreamBase = 0;

        if (ctx->Rsi > matrixByteOffset) {
            upstreamMatrix = static_cast<uintptr_t>(ctx->Rsi) - matrixByteOffset;
        }
        if (ctx->Rax && sourceMatrixAddress >= static_cast<uintptr_t>(ctx->Rax)) {
            const uintptr_t sourceOffsetFromBase = sourceMatrixAddress - static_cast<uintptr_t>(ctx->Rax);
            if (ctx->R9) {
                const uintptr_t fromR9 = static_cast<uintptr_t>(ctx->R9) + sourceOffsetFromBase;
                if (!upstreamMatrix || fromR9 == upstreamMatrix) {
                    upstreamMatrix = fromR9;
                    upstreamBase = static_cast<uintptr_t>(ctx->R9);
                }
            }
            if (ctx->R10) {
                const uintptr_t fromR10 = static_cast<uintptr_t>(ctx->R10) + sourceOffsetFromBase;
                if (!upstreamMatrix || fromR10 == upstreamMatrix) {
                    upstreamMatrix = fromR10;
                    upstreamBase = static_cast<uintptr_t>(ctx->R10);
                }
            }
        }
        if (!upstreamBase && upstreamMatrix >= matrixByteOffset) {
            upstreamBase = upstreamMatrix - matrixByteOffset;
        }

        bool shouldLogSourceWrite = true;
        bool shouldLogCandidate = false;
        if (upstreamMatrix && upstreamMatrix != sourceMatrixAddress) {
            std::lock_guard<std::mutex> lock(g_TargetSourceGuardMutex);
            shouldLogSourceWrite =
                g_TargetSourceLastLoggedRip != rip ||
                g_TargetSourceLastLoggedFrame != activeFrame ||
                g_TargetSourceLastLoggedMatrix != sourceMatrixAddress;
            if (shouldLogSourceWrite) {
                g_TargetSourceLastLoggedRip = rip;
                g_TargetSourceLastLoggedFrame = activeFrame;
                g_TargetSourceLastLoggedMatrix = sourceMatrixAddress;
            }
            shouldLogCandidate =
                g_TargetUpstreamGuardMatrix != upstreamMatrix &&
                g_TargetUpstreamLastCandidateMatrix != upstreamMatrix &&
                g_TargetUpstreamPendingMatrix != upstreamMatrix;
            if (shouldLogCandidate) {
                g_TargetUpstreamPendingMatrix = upstreamMatrix;
                g_TargetUpstreamPendingBase = upstreamBase;
                g_TargetUpstreamPendingCopyRip = rip;
            }
        }

        if (shouldLogCandidate) {
            int candidateCount = s_TargetSourceCopyCandidateLogCount.fetch_add(1);
            if (candidateCount < kMaxTargetSourceCopyCandidateLogs) {
                const uintptr_t moduleBase = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
                KAI_Log("[VR Mod] TargetSourceCopyCandidate #%d: CopyRIP=%p CopyReturn=%p CopyReturnOffset=0x%llX DstMatrix=%p SrcMatrix=%p SrcBase=%p Fault=%p ByteOffset=0x%llX RAX=%p RSI=%p RDI=%p R9=%p R10=%p",
                    candidateCount + 1,
                    reinterpret_cast<void*>(rip),
                    reinterpret_cast<void*>(copyReturnAddress),
                    moduleBase && copyReturnAddress >= moduleBase ? static_cast<unsigned long long>(copyReturnAddress - moduleBase) : 0ULL,
                    reinterpret_cast<void*>(sourceMatrixAddress),
                    reinterpret_cast<void*>(upstreamMatrix),
                    reinterpret_cast<void*>(upstreamBase),
                    reinterpret_cast<void*>(faultAddress),
                    static_cast<unsigned long long>(matrixByteOffset),
                    reinterpret_cast<void*>(ctx->Rax),
                    reinterpret_cast<void*>(ctx->Rsi),
                    reinterpret_cast<void*>(ctx->Rdi),
                    reinterpret_cast<void*>(ctx->R9),
                    reinterpret_cast<void*>(ctx->R10));
            }

            int callerStateCount = s_TargetSourceCallerStateLogCount.fetch_add(1);
            if (callerStateCount < kMaxTargetSourceCallerStateLogs) {
                static constexpr uintptr_t kTargetMatrixUploadOffset = 0x40;
                const uintptr_t helperRsp = static_cast<uintptr_t>(ctx->Rsp);
                const uintptr_t callerRsp = helperRsp + (3 * sizeof(uintptr_t));
                uintptr_t rbx8 = 0;
                uintptr_t stack20 = 0;
                uintptr_t stack70 = 0;
                uintptr_t stack88 = 0;
                const bool haveRbx8 = TryReadPointerValue(static_cast<uintptr_t>(ctx->Rbx) + 0x8, rbx8);
                const bool haveStack20 = TryReadPointerValue(callerRsp + 0x20, stack20);
                const bool haveStack70 = TryReadPointerValue(callerRsp + 0x70, stack70);
                const bool haveStack88 = TryReadPointerValue(callerRsp + 0x88, stack88);
                const uintptr_t callSite = copyReturnAddress >= 5 ? copyReturnAddress - 5 : 0;
                uintptr_t callTarget = 0;
                const bool haveCallTarget = callSite && TryDecodeRelativeCallTarget(callSite, callTarget);
                const uintptr_t computedUploadBase = static_cast<uintptr_t>(ctx->R14) + 0x3900 + rbx8 + stack70;
                const uintptr_t expectedUploadBase = sourceMatrixAddress >= kTargetMatrixUploadOffset
                    ? sourceMatrixAddress - kTargetMatrixUploadOffset
                    : 0;

                KAI_Log("[VR Mod] TargetSourceCopyCallerState #%d: CopyReturn=%p CallSite=%p CallTarget=%p Decoded=%s HelperRSP=%p CallerRSP=%p RBX=%p RBX8=%p RBX8Valid=%s R12=%p R13=%p R14=%p R15=%p CallerStack20=%p CallerStack20Valid=%s CallerStack70=%p CallerStack70Valid=%s CallerStack88=%p CallerStack88Valid=%s ComputedUploadBase=%p ExpectedUploadBase=%p SourceBaseFromCallerStack88=%s SizeFromR13=%llu",
                    callerStateCount + 1,
                    reinterpret_cast<void*>(copyReturnAddress),
                    reinterpret_cast<void*>(callSite),
                    haveCallTarget ? reinterpret_cast<void*>(callTarget) : nullptr,
                    haveCallTarget ? "YES" : "NO",
                    reinterpret_cast<void*>(helperRsp),
                    reinterpret_cast<void*>(callerRsp),
                    reinterpret_cast<void*>(ctx->Rbx),
                    reinterpret_cast<void*>(rbx8),
                    haveRbx8 ? "YES" : "NO",
                    reinterpret_cast<void*>(ctx->R12),
                    reinterpret_cast<void*>(ctx->R13),
                    reinterpret_cast<void*>(ctx->R14),
                    reinterpret_cast<void*>(ctx->R15),
                    reinterpret_cast<void*>(stack20),
                    haveStack20 ? "YES" : "NO",
                    reinterpret_cast<void*>(stack70),
                    haveStack70 ? "YES" : "NO",
                    reinterpret_cast<void*>(stack88),
                    haveStack88 ? "YES" : "NO",
                    reinterpret_cast<void*>(computedUploadBase),
                    reinterpret_cast<void*>(expectedUploadBase),
                    haveStack88 && stack88 == upstreamBase ? "YES" : "NO",
                    static_cast<unsigned long long>(ctx->R13));

                LogTargetSourceParentStack(helperRsp, callerRsp, upstreamBase, upstreamMatrix, activeFrame);
            }
            LogRuntimeCallerDisassembly("CopyToUploadCaller", copyReturnAddress);
        }

        if (shouldLogSourceWrite) {
            int matrixSampleCount = s_TargetSourceMatrixSampleLogCount.fetch_add(1);
            if (matrixSampleCount < kMaxTargetSourceMatrixSampleLogs) {
                LogTargetSourceMatrixSnapshot(matrixSampleCount + 1, "SourceWrite", upstreamMatrix, upstreamBase, activeFrame);
            }
            LogTargetSourceNeighborhoodMatrices("SourceWrite", upstreamMatrix, upstreamBase, activeFrame);
            TryApplyTargetSourceWriteProbe(upstreamMatrix, upstreamBase, activeFrame);

            int currentCount = s_TargetSourceWriteLogCount.fetch_add(1);
            if (currentCount < kMaxTargetSourceWriteLogs) {
                KAI_Log("[VR Mod] TargetSourceWrite #%d: Fault=%p Matrix=%p RIP=%p CopyReturn=%p Thread=%lu ActiveFrame=%d RAX=%p RBX=%p RCX=%p RDX=%p RSI=%p RDI=%p R8=%p R9=%p R10=%p R11=%p",
                    currentCount + 1,
                    reinterpret_cast<void*>(faultAddress),
                    reinterpret_cast<void*>(sourceMatrixAddress),
                    reinterpret_cast<void*>(rip),
                    reinterpret_cast<void*>(copyReturnAddress),
                    GetCurrentThreadId(),
                    activeFrame,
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
            }
        }
#else
        int currentCount = s_TargetSourceWriteLogCount.fetch_add(1);
        if (currentCount < kMaxTargetSourceWriteLogs) {
            KAI_Log("[VR Mod] TargetSourceWrite #%d: Fault=%p Matrix=%p EIP=%p Thread=%lu ActiveFrame=%d",
                currentCount + 1,
                reinterpret_cast<void*>(faultAddress),
                reinterpret_cast<void*>(sourceMatrixAddress),
                reinterpret_cast<void*>(exceptionInfo->ContextRecord->Eip),
                GetCurrentThreadId(),
                s_ActivePresentFrameCount.load());
        }
#endif
    }

    if (kEnableTargetSourceReadTrace && accessType == 0 && sourceInMatrix) {
#ifdef _M_X64
        const int currentCount = s_TargetSourceReadTraceLogCount.fetch_add(1);
        if (currentCount < kMaxTargetSourceReadTraceLogs) {
            const CONTEXT* ctx = exceptionInfo->ContextRecord;
            const uintptr_t rip = static_cast<uintptr_t>(ctx->Rip);
            const uintptr_t rsp = static_cast<uintptr_t>(ctx->Rsp);
            const uintptr_t moduleBase = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
            uintptr_t stackReturn = 0;
            const bool haveStackReturn = TryReadPointerValue(rsp, stackReturn);

            KAI_Log("[VR Mod] TargetSourceReadTrace #%d: Fault=%p Matrix=%p ByteOffset=0x%llX RIP=%p RIPOffset=0x%llX StackReturn=%p StackReturnOffset=0x%llX StackReturnValid=%s Thread=%lu ActiveFrame=%d RAX=%p RBX=%p RCX=%p RDX=%p RSI=%p RDI=%p R8=%p R9=%p R10=%p R11=%p",
                currentCount + 1,
                reinterpret_cast<void*>(faultAddress),
                reinterpret_cast<void*>(sourceMatrixAddress),
                sourceMatrixAddress && faultAddress >= sourceMatrixAddress ? static_cast<unsigned long long>(faultAddress - sourceMatrixAddress) : 0ULL,
                reinterpret_cast<void*>(rip),
                moduleBase && rip >= moduleBase ? static_cast<unsigned long long>(rip - moduleBase) : 0ULL,
                haveStackReturn ? reinterpret_cast<void*>(stackReturn) : nullptr,
                haveStackReturn && moduleBase && stackReturn >= moduleBase ? static_cast<unsigned long long>(stackReturn - moduleBase) : 0ULL,
                haveStackReturn ? "YES" : "NO",
                GetCurrentThreadId(),
                s_ActivePresentFrameCount.load(),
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

            LogRuntimeCallerDisassembly("TargetSourceReadRip", rip);
            if (haveStackReturn) {
                LogRuntimeCallerDisassembly("TargetSourceReadReturn", stackReturn);
            }
        }
#else
        const int currentCount = s_TargetSourceReadTraceLogCount.fetch_add(1);
        if (currentCount < kMaxTargetSourceReadTraceLogs) {
            KAI_Log("[VR Mod] TargetSourceReadTrace #%d: Fault=%p Matrix=%p ByteOffset=0x%llX EIP=%p Thread=%lu ActiveFrame=%d",
                currentCount + 1,
                reinterpret_cast<void*>(faultAddress),
                reinterpret_cast<void*>(sourceMatrixAddress),
                sourceMatrixAddress && faultAddress >= sourceMatrixAddress ? static_cast<unsigned long long>(faultAddress - sourceMatrixAddress) : 0ULL,
                reinterpret_cast<void*>(exceptionInfo->ContextRecord->Eip),
                GetCurrentThreadId(),
                s_ActivePresentFrameCount.load());
        }
#endif
    }

    if (upstreamOneShotTrace && ownsUpstreamPage) {
        int currentCount = s_TargetUpstreamAccessTraceLogCount.fetch_add(1);
        if (currentCount < kMaxTargetUpstreamAccessTraceLogs) {
            const char* accessName = accessType == 0
                ? "READ"
                : (accessType == 1 ? "WRITE" : (accessType == 8 ? "EXEC" : "OTHER"));
#ifdef _M_X64
            const CONTEXT* ctx = exceptionInfo->ContextRecord;
            const uintptr_t rip = static_cast<uintptr_t>(ctx->Rip);
            const uintptr_t rsp = static_cast<uintptr_t>(ctx->Rsp);
            const uintptr_t moduleBase = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
            uintptr_t stackReturn = 0;
            const bool haveStackReturn = TryReadPointerValue(rsp, stackReturn);

            KAI_Log("[VR Mod] TargetUpstreamOneShotTrace #%d: Access=%s Fault=%p Matrix=%p InMatrix=%s ByteOffset=0x%llX RIP=%p RIPOffset=0x%llX StackReturn=%p StackReturnOffset=0x%llX StackReturnValid=%s Thread=%lu ActiveFrame=%d RAX=%p RBX=%p RCX=%p RDX=%p RSI=%p RDI=%p R8=%p R9=%p R10=%p R11=%p",
                currentCount + 1,
                accessName,
                reinterpret_cast<void*>(faultAddress),
                reinterpret_cast<void*>(upstreamMatrixAddress),
                upstreamInMatrix ? "YES" : "NO",
                upstreamInMatrix && upstreamMatrixAddress && faultAddress >= upstreamMatrixAddress ? static_cast<unsigned long long>(faultAddress - upstreamMatrixAddress) : 0ULL,
                reinterpret_cast<void*>(rip),
                moduleBase && rip >= moduleBase ? static_cast<unsigned long long>(rip - moduleBase) : 0ULL,
                haveStackReturn ? reinterpret_cast<void*>(stackReturn) : nullptr,
                haveStackReturn && moduleBase && stackReturn >= moduleBase ? static_cast<unsigned long long>(stackReturn - moduleBase) : 0ULL,
                haveStackReturn ? "YES" : "NO",
                GetCurrentThreadId(),
                s_ActivePresentFrameCount.load(),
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

            LogRuntimeCallerDisassembly("TargetUpstreamOneShotRip", rip);
            if (haveStackReturn) {
                LogRuntimeCallerDisassembly("TargetUpstreamOneShotReturn", stackReturn);
            }
#else
            KAI_Log("[VR Mod] TargetUpstreamOneShotTrace #%d: Access=%s Fault=%p Matrix=%p InMatrix=%s ByteOffset=0x%llX EIP=%p Thread=%lu ActiveFrame=%d",
                currentCount + 1,
                accessName,
                reinterpret_cast<void*>(faultAddress),
                reinterpret_cast<void*>(upstreamMatrixAddress),
                upstreamInMatrix ? "YES" : "NO",
                upstreamInMatrix && upstreamMatrixAddress && faultAddress >= upstreamMatrixAddress ? static_cast<unsigned long long>(faultAddress - upstreamMatrixAddress) : 0ULL,
                reinterpret_cast<void*>(exceptionInfo->ContextRecord->Eip),
                GetCurrentThreadId(),
                s_ActivePresentFrameCount.load());
#endif
        }
    }

    if (accessType == 1 && upstreamInMatrix) {
        int currentCount = s_TargetUpstreamWriteLogCount.fetch_add(1);
        if (currentCount < kMaxTargetUpstreamWriteLogs) {
#ifdef _M_X64
            KAI_Log("[VR Mod] TargetUpstreamWrite #%d: Fault=%p Matrix=%p RIP=%p Thread=%lu ActiveFrame=%d RAX=%p RBX=%p RCX=%p RDX=%p RSI=%p RDI=%p R8=%p R9=%p R10=%p R11=%p",
                currentCount + 1,
                reinterpret_cast<void*>(faultAddress),
                reinterpret_cast<void*>(upstreamMatrixAddress),
                reinterpret_cast<void*>(exceptionInfo->ContextRecord->Rip),
                GetCurrentThreadId(),
                s_ActivePresentFrameCount.load(),
                reinterpret_cast<void*>(exceptionInfo->ContextRecord->Rax),
                reinterpret_cast<void*>(exceptionInfo->ContextRecord->Rbx),
                reinterpret_cast<void*>(exceptionInfo->ContextRecord->Rcx),
                reinterpret_cast<void*>(exceptionInfo->ContextRecord->Rdx),
                reinterpret_cast<void*>(exceptionInfo->ContextRecord->Rsi),
                reinterpret_cast<void*>(exceptionInfo->ContextRecord->Rdi),
                reinterpret_cast<void*>(exceptionInfo->ContextRecord->R8),
                reinterpret_cast<void*>(exceptionInfo->ContextRecord->R9),
                reinterpret_cast<void*>(exceptionInfo->ContextRecord->R10),
                reinterpret_cast<void*>(exceptionInfo->ContextRecord->R11));
#else
            KAI_Log("[VR Mod] TargetUpstreamWrite #%d: Fault=%p Matrix=%p EIP=%p Thread=%lu ActiveFrame=%d",
                currentCount + 1,
                reinterpret_cast<void*>(faultAddress),
                reinterpret_cast<void*>(upstreamMatrixAddress),
                reinterpret_cast<void*>(exceptionInfo->ContextRecord->Eip),
                GetCurrentThreadId(),
                s_ActivePresentFrameCount.load());
#endif
        }
    }

    return EXCEPTION_CONTINUE_EXECUTION;
}

uint64_t HashShaderBytecode(const void* data, SIZE_T size) {
    const BYTE* bytes = reinterpret_cast<const BYTE*>(data);
    uint64_t hash = 1469598103934665603ULL;
    for (SIZE_T i = 0; i < size; ++i) {
        hash ^= static_cast<uint64_t>(bytes[i]);
        hash *= 1099511628211ULL;
    }
    return hash;
}

VertexShaderInfo InspectVertexShaderBytecode(const void* bytecode, SIZE_T bytecodeLength) {
    VertexShaderInfo info = {};
    if (!bytecode || bytecodeLength == 0) {
        return info;
    }

    info.bytecodeHash = HashShaderBytecode(bytecode, bytecodeLength);

    ID3D11ShaderReflection* reflection = nullptr;
    if (FAILED(D3DReflect(bytecode, bytecodeLength, __uuidof(ID3D11ShaderReflection), reinterpret_cast<void**>(&reflection))) || !reflection) {
        return info;
    }

    D3D11_SHADER_DESC shaderDesc = {};
    if (SUCCEEDED(reflection->GetDesc(&shaderDesc))) {
        info.reflected = true;
        info.cbufferCount = shaderDesc.ConstantBuffers;
        info.boundResourceCount = shaderDesc.BoundResources;

        for (UINT i = 0; i < shaderDesc.BoundResources; ++i) {
            D3D11_SHADER_INPUT_BIND_DESC bindDesc = {};
            if (FAILED(reflection->GetResourceBindingDesc(i, &bindDesc)) ||
                bindDesc.Type != D3D_SIT_CBUFFER ||
                bindDesc.BindPoint != 2) {
                continue;
            }

            info.hasCB2 = true;
            strncpy_s(info.cb2Name, bindDesc.Name ? bindDesc.Name : "unnamed", _TRUNCATE);

            ID3D11ShaderReflectionConstantBuffer* cb = reflection->GetConstantBufferByName(bindDesc.Name);
            if (cb) {
                D3D11_SHADER_BUFFER_DESC cbDesc = {};
                if (SUCCEEDED(cb->GetDesc(&cbDesc))) {
                    info.cb2Size = cbDesc.Size;
                    if (info.cb2Name[0] == '\0') {
                        strncpy_s(info.cb2Name, cbDesc.Name ? cbDesc.Name : "unnamed", _TRUNCATE);
                    }
                }
            }
            break;
        }
    }

    reflection->Release();
    return info;
}

void RememberVertexShaderInfo(ID3D11VertexShader* shader, const VertexShaderInfo& info) {
    if (!shader) {
        return;
    }

    std::lock_guard<std::mutex> lock(g_VertexShaderInfoMutex);
    g_VertexShaderInfo[reinterpret_cast<uintptr_t>(shader)] = info;
}

bool TryGetVertexShaderInfo(ID3D11VertexShader* shader, VertexShaderInfo& info) {
    if (!shader) {
        return false;
    }

    std::lock_guard<std::mutex> lock(g_VertexShaderInfoMutex);
    auto it = g_VertexShaderInfo.find(reinterpret_cast<uintptr_t>(shader));
    if (it == g_VertexShaderInfo.end()) {
        return false;
    }

    info = it->second;
    return true;
}

void LogVertexShaderBinding(const char* stage, ID3D11DeviceContext* context, ID3D11VertexShader* shader) {
    VertexShaderInfo info = {};
    const bool known = TryGetVertexShaderInfo(shader, info);
    const bool interesting = known && info.hasCB2;

    int currentCount = s_VSSetShaderLogCount.load();
    if (!interesting && currentCount >= 12) {
        return;
    }

    currentCount = s_VSSetShaderLogCount.fetch_add(1);
    if (currentCount >= kMaxVSSetShaderLogs) {
        return;
    }

    KAI_Log("[VR Mod] VSSetShader[%s] #%d: Context=%p Shader=%p Known=%s Hash=0x%016llX Reflected=%s CBuffers=%u Resources=%u HasCB2=%s CB2Name=%s CB2Size=%u",
        stage,
        currentCount + 1,
        context,
        shader,
        known ? "YES" : "NO",
        known ? static_cast<unsigned long long>(info.bytecodeHash) : 0ULL,
        (known && info.reflected) ? "YES" : "NO",
        known ? info.cbufferCount : 0,
        known ? info.boundResourceCount : 0,
        interesting ? "YES" : "NO",
        interesting ? info.cb2Name : "None",
        interesting ? info.cb2Size : 0);
}

void RememberDeferredVSShader(ID3D11DeviceContext* context, ID3D11VertexShader* shader) {
    if (!context) {
        return;
    }

    std::lock_guard<std::mutex> lock(g_DeferredVSStateMutex);
    DeferredContextVSState& state = g_DeferredVSState[reinterpret_cast<uintptr_t>(context)];
    state.shader = shader;
}

void RememberDeferredVSContextBindings(ID3D11DeviceContext* context, UINT startSlot, UINT numBuffers, ID3D11Buffer* const* buffers) {
    if (!context || !buffers) {
        return;
    }

    std::lock_guard<std::mutex> lock(g_DeferredVSStateMutex);
    DeferredContextVSState& state = g_DeferredVSState[reinterpret_cast<uintptr_t>(context)];
    const UINT endSlot = (std::min)(16u, startSlot + numBuffers);
    for (UINT slot = startSlot; slot < endSlot; ++slot) {
        state.constantBuffers[slot] = buffers[slot - startSlot];
    }
}

bool TryGetDeferredVSState(ID3D11DeviceContext* context, DeferredContextVSState& state) {
    if (!context) {
        return false;
    }

    std::lock_guard<std::mutex> lock(g_DeferredVSStateMutex);
    auto it = g_DeferredVSState.find(reinterpret_cast<uintptr_t>(context));
    if (it == g_DeferredVSState.end()) {
        return false;
    }

    state = it->second;
    return true;
}

uint32_t InterestingSlotMask(const char* stage, UINT slot) {
    if (std::strcmp(stage, "VS") == 0 && slot == 0) {
        return kTrackedVS0;
    }
    if (std::strcmp(stage, "PS") == 0 && slot == 0) {
        return kTrackedPS0;
    }
    if (std::strcmp(stage, "PS") == 0 && slot == 13) {
        return kTrackedPS13;
    }
    return 0;
}

void BuildTrackedSlotLabel(uint32_t mask, char* label, size_t labelSize) {
    if (!label || labelSize == 0) {
        return;
    }

    label[0] = '\0';
    bool hasLabel = false;
    auto append = [&](const char* text) {
        if (hasLabel) {
            strcat_s(label, labelSize, "+");
        }
        strcat_s(label, labelSize, text);
        hasLabel = true;
    };

    if (mask & kTrackedVS0) {
        append("VS0");
    }
    if (mask & kTrackedPS0) {
        append("PS0");
    }
    if (mask & kTrackedPS13) {
        append("PS13");
    }
    if (!hasLabel) {
        strcat_s(label, labelSize, "Unknown");
    }
}

bool IsFiniteMatrix(const XMFLOAT4X4& m) {
    const float* f = reinterpret_cast<const float*>(&m);
    for (int i = 0; i < 16; ++i) {
        if (!std::isfinite(f[i])) {
            return false;
        }
    }
    return true;
}

bool IsZeroMatrix(const XMFLOAT4X4& m) {
    const float* f = reinterpret_cast<const float*>(&m);
    for (int i = 0; i < 16; ++i) {
        if (fabsf(f[i]) > 0.00001f) {
            return false;
        }
    }
    return true;
}

bool IsIdentityMatrix(const XMFLOAT4X4& m) {
    return fabsf(m._11 - 1.0f) < 0.0001f && fabsf(m._22 - 1.0f) < 0.0001f &&
        fabsf(m._33 - 1.0f) < 0.0001f && fabsf(m._44 - 1.0f) < 0.0001f &&
        fabsf(m._12) < 0.0001f && fabsf(m._13) < 0.0001f && fabsf(m._14) < 0.0001f &&
        fabsf(m._21) < 0.0001f && fabsf(m._23) < 0.0001f && fabsf(m._24) < 0.0001f &&
        fabsf(m._31) < 0.0001f && fabsf(m._32) < 0.0001f && fabsf(m._34) < 0.0001f &&
        fabsf(m._41) < 0.0001f && fabsf(m._42) < 0.0001f && fabsf(m._43) < 0.0001f;
}

bool IsFiniteRegister(const float* values) {
    for (int i = 0; i < 4; ++i) {
        if (!std::isfinite(values[i]) || fabsf(values[i]) > 1000000.0f) {
            return false;
        }
    }
    return true;
}

bool IsZeroRegister(const float* values) {
    for (int i = 0; i < 4; ++i) {
        if (fabsf(values[i]) > 0.00001f) {
            return false;
        }
    }
    return true;
}

bool HasReasonableMagnitude(const XMFLOAT4X4& m) {
    const float* f = reinterpret_cast<const float*>(&m);
    for (int i = 0; i < 16; ++i) {
        if (fabsf(f[i]) > 1000000.0f) {
            return false;
        }
    }
    return true;
}

XMFLOAT4X4 NormalizeLayout(const XMFLOAT4X4& raw, MatrixLayout layout) {
    if (layout == MatrixLayout::RowMajor) {
        return raw;
    }

    XMFLOAT4X4 transposed;
    XMMATRIX m = XMLoadFloat4x4(&raw);
    XMStoreFloat4x4(&transposed, XMMatrixTranspose(m));
    return transposed;
}

bool IsLikelyProjectionMatrix(const XMFLOAT4X4& mat) {
    if (!IsFiniteMatrix(mat) || !HasReasonableMagnitude(mat)) {
        return false;
    }

    const bool rowMajorDxProjection =
        fabsf(mat._12) < 0.01f && fabsf(mat._13) < 0.01f && fabsf(mat._14) < 0.01f &&
        fabsf(mat._21) < 0.01f && fabsf(mat._23) < 0.01f && fabsf(mat._24) < 0.01f &&
        fabsf(mat._31) < 0.01f && fabsf(mat._32) < 0.01f &&
        fabsf(fabsf(mat._34) - 1.0f) < 0.05f &&
        fabsf(mat._41) < 0.01f && fabsf(mat._42) < 0.01f &&
        fabsf(mat._44) < 0.01f &&
        fabsf(mat._11) > 0.05f && fabsf(mat._22) > 0.05f;

    return rowMajorDxProjection;
}

bool TryClassifyMatrix(const XMFLOAT4X4& raw, MatrixLayout& layout, const char*& kind, XMFLOAT4X4& normalized) {
    if (IsZeroMatrix(raw) || !IsFiniteMatrix(raw) || !HasReasonableMagnitude(raw)) {
        return false;
    }

    for (MatrixLayout candidateLayout : { MatrixLayout::RowMajor, MatrixLayout::ColumnMajor }) {
        XMFLOAT4X4 test = NormalizeLayout(raw, candidateLayout);
        if (IsValidViewMatrix(test)) {
            layout = candidateLayout;
            kind = "Affine/ViewLike";
            normalized = test;
            return true;
        }
        if (IsLikelyProjectionMatrix(test)) {
            layout = candidateLayout;
            kind = "ProjectionLike";
            normalized = test;
            return true;
        }
    }

    return false;
}

void LogBufferDiagnostic(const char* source, ID3D11Resource* resource, const D3D11_BUFFER_DESC& desc) {
    int currentCount = s_BufferDescLogCount.fetch_add(1);
    if (currentCount < kMaxBufferDescLogs) {
        KAI_Log("[VR Mod] Buffer[%s] #%d: Resource=%p Size=%u Usage=%s Bind=0x%X CPU=0x%X Misc=0x%X Stride=%u Constant=%s",
            source,
            currentCount + 1,
            resource,
            desc.ByteWidth,
            UsageName(desc.Usage),
            desc.BindFlags,
            desc.CPUAccessFlags,
            desc.MiscFlags,
            desc.StructureByteStride,
            (desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER) ? "YES" : "NO");
    }
}

void RememberConstantBufferBinding(const char* stage, UINT slot, ID3D11Buffer* buffer) {
    if (!stage || !buffer) {
        return;
    }

    ConstantBufferBinding binding = {};
    strncpy_s(binding.stage, stage, _TRUNCATE);
    binding.slot = slot;

    std::lock_guard<std::mutex> lock(g_LastConstantBufferBindingMutex);
    g_LastConstantBufferBindings[reinterpret_cast<uintptr_t>(buffer)] = binding;
}

bool TryGetConstantBufferBinding(ID3D11Buffer* buffer, ConstantBufferBinding& binding) {
    if (!buffer) {
        return false;
    }

    std::lock_guard<std::mutex> lock(g_LastConstantBufferBindingMutex);
    auto it = g_LastConstantBufferBindings.find(reinterpret_cast<uintptr_t>(buffer));
    if (it == g_LastConstantBufferBindings.end()) {
        return false;
    }

    binding = it->second;
    return true;
}

bool IsTargetCameraBufferBinding(const ConstantBufferBinding& binding, const D3D11_BUFFER_DESC& desc) {
    return std::strcmp(binding.stage, "DeferredVS") == 0 &&
        binding.slot == 2 &&
        desc.ByteWidth == 7168 &&
        (desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER);
}

bool IsRejectedVisibleProbeCandidate(const ConstantBufferBinding& binding, const D3D11_BUFFER_DESC& desc, UINT offset) {
    return kRejectTargetLeadAfterNoVisibleMotion &&
        IsTargetCameraBufferBinding(binding, desc) &&
        offset == 0x40;
}

bool IsRejectedVisibleProbeUpload(ID3D11Buffer* buffer, const D3D11_BUFFER_DESC& desc) {
    if (!buffer) {
        return false;
    }

    ConstantBufferBinding binding = {};
    return TryGetConstantBufferBinding(buffer, binding) &&
        IsRejectedVisibleProbeCandidate(binding, desc, 0x40);
}

void LogRejectedVisibleProbe(ID3D11Buffer* buffer, const D3D11_BUFFER_DESC& desc) {
    int currentCount = s_RejectedVisibleProbeLogCount.fetch_add(1);
    if (currentCount >= kMaxRejectedVisibleProbeLogs) {
        return;
    }

    ConstantBufferBinding binding = {};
    if (!TryGetConstantBufferBinding(buffer, binding)) {
        return;
    }

    KAI_Log("[VR Mod] RejectedVisibleProbe #%d: Stage=%s Slot=%u Buffer=%p Size=%u Offset=0x40 Reason=SourceWriteProbeWroteAndPropagatedButNoVisibleCameraMotion",
        currentCount + 1,
        binding.stage,
        binding.slot,
        buffer,
        desc.ByteWidth);
}

bool IsTargetLeadFullUpload(ID3D11Buffer* buffer, const void* srcData, const D3D11_BUFFER_DESC& desc, const D3D11_BOX* dstBox) {
    if (!buffer || !srcData || dstBox) {
        return false;
    }

    ConstantBufferBinding binding = {};
    return TryGetConstantBufferBinding(buffer, binding) && IsTargetCameraBufferBinding(binding, desc);
}

void LogTargetCameraBufferUpdate(ID3D11Buffer* buffer, const void* data, const D3D11_BUFFER_DESC& desc, const D3D11_BOX* dstBox) {
    if (!kEnableTargetLeadDiagnostics) {
        return;
    }

    if (!buffer || !data) {
        return;
    }

    ConstantBufferBinding binding = {};
    if (!TryGetConstantBufferBinding(buffer, binding) || !IsTargetCameraBufferBinding(binding, desc)) {
        return;
    }

    static constexpr UINT kTargetOffset = 0x40;
    if (IsRejectedVisibleProbeCandidate(binding, desc, kTargetOffset)) {
        LogRejectedVisibleProbe(buffer, desc);
        return;
    }

    if (kTargetOffset + sizeof(XMFLOAT4X4) > desc.ByteWidth) {
        return;
    }

    XMFLOAT4X4 raw = {};
    std::memcpy(&raw, reinterpret_cast<const BYTE*>(data) + kTargetOffset, sizeof(raw));

    MatrixLayout layout = MatrixLayout::RowMajor;
    const char* kind = nullptr;
    XMFLOAT4X4 normalized = {};
    if (!TryClassifyMatrix(raw, layout, kind, normalized) || IsIdentityMatrix(normalized)) {
        return;
    }

    const int activeFrame = s_ActivePresentFrameCount.load();
    float deltaT = 0.0f;
    float deltaR = 0.0f;
    {
        std::lock_guard<std::mutex> lock(g_TargetCameraSampleMutex);
        if (g_TargetCameraLastLoggedFrame == activeFrame) {
            return;
        }

        if (g_TargetCameraHaveLastSample) {
            deltaT = MatrixTranslationDistance(g_TargetCameraLastSample, normalized);
            deltaR = MatrixRotationDelta(g_TargetCameraLastSample, normalized);
        }
        g_TargetCameraLastSample = normalized;
        g_TargetCameraHaveLastSample = true;
        g_TargetCameraLastLoggedFrame = activeFrame;
    }

    int currentCount = s_TargetCameraLogCount.fetch_add(1);
    if (currentCount >= kMaxTargetCameraLogs) {
        return;
    }

    KAI_Log("[VR Mod] TargetLeadCB #%d: Stage=%s Slot=%u Buffer=%p Size=%u Offset=0x%X Layout=%s Kind=%s ActiveFrame=%d DeltaT=%.3f DeltaR=%.5f Box=%s",
        currentCount + 1,
        binding.stage,
        binding.slot,
        buffer,
        desc.ByteWidth,
        kTargetOffset,
        LayoutName(layout),
        kind,
        activeFrame,
        deltaT,
        deltaR,
        dstBox ? "YES" : "NO");
    KAI_Log("  R0: [%.4f, %.4f, %.4f, %.4f]", normalized._11, normalized._12, normalized._13, normalized._14);
    KAI_Log("  R1: [%.4f, %.4f, %.4f, %.4f]", normalized._21, normalized._22, normalized._23, normalized._24);
    KAI_Log("  R2: [%.4f, %.4f, %.4f, %.4f]", normalized._31, normalized._32, normalized._33, normalized._34);
    KAI_Log("  R3: [%.4f, %.4f, %.4f, %.4f]", normalized._41, normalized._42, normalized._43, normalized._44);
}

void LogTargetLeadUploadSource(ID3D11Buffer* buffer, const void* srcData, const D3D11_BUFFER_DESC& desc, const D3D11_BOX* dstBox, UINT srcRowPitch, UINT srcDepthPitch) {
    if (!buffer || !srcData || dstBox) {
        return;
    }

    ConstantBufferBinding binding = {};
    if (!TryGetConstantBufferBinding(buffer, binding) || !IsTargetCameraBufferBinding(binding, desc)) {
        return;
    }

    static constexpr UINT kTargetOffset = 0x40;
    if (IsRejectedVisibleProbeCandidate(binding, desc, kTargetOffset)) {
        LogRejectedVisibleProbe(buffer, desc);
        return;
    }

    if (kTargetOffset + sizeof(XMFLOAT4X4) > desc.ByteWidth) {
        return;
    }

    const BYTE* srcBytes = reinterpret_cast<const BYTE*>(srcData);
    XMFLOAT4X4 raw = {};
    std::memcpy(&raw, srcBytes + kTargetOffset, sizeof(raw));

    MatrixLayout layout = MatrixLayout::RowMajor;
    const char* kind = nullptr;
    XMFLOAT4X4 normalized = {};
    if (!TryClassifyMatrix(raw, layout, kind, normalized) || IsIdentityMatrix(normalized)) {
        return;
    }

    const uintptr_t srcBase = reinterpret_cast<uintptr_t>(srcData);
    const uintptr_t srcMatrix = srcBase + kTargetOffset;
    const int activeFrame = s_ActivePresentFrameCount.load();
    bool sameSrcBase = false;
    bool sameSrcMatrix = false;
    float deltaT = 0.0f;
    float deltaR = 0.0f;
    {
        std::lock_guard<std::mutex> lock(g_TargetUploadSourceMutex);
        if (g_TargetUploadHaveLastSample) {
            sameSrcBase = g_TargetUploadLastSrcBase == srcBase;
            sameSrcMatrix = g_TargetUploadLastSrcMatrix == srcMatrix;
            deltaT = MatrixTranslationDistance(g_TargetUploadLastSample, normalized);
            deltaR = MatrixRotationDelta(g_TargetUploadLastSample, normalized);
        }

        g_TargetUploadLastSrcBase = srcBase;
        g_TargetUploadLastSrcMatrix = srcMatrix;
        g_TargetUploadLastSample = normalized;
        g_TargetUploadHaveLastSample = true;
    }

    int currentCount = s_TargetUploadSourceLogCount.fetch_add(1);
    if (currentCount >= kMaxTargetUploadSourceLogs) {
        return;
    }

    KAI_Log("[VR Mod] TargetLeadUploadSource #%d: Stage=%s Slot=%u Buffer=%p Size=%u SrcBase=%p SrcMatrix=%p Offset=0x%X Layout=%s Kind=%s ActiveFrame=%d SameSrcBase=%s SameSrcMatrix=%s DeltaT=%.3f DeltaR=%.5f RowPitch=%u DepthPitch=%u",
        currentCount + 1,
        binding.stage,
        binding.slot,
        buffer,
        desc.ByteWidth,
        reinterpret_cast<const void*>(srcBase),
        reinterpret_cast<const void*>(srcMatrix),
        kTargetOffset,
        LayoutName(layout),
        kind,
        activeFrame,
        sameSrcBase ? "YES" : "NO",
        sameSrcMatrix ? "YES" : "NO",
        deltaT,
        deltaR,
        srcRowPitch,
        srcDepthPitch);
    KAI_Log("  SrcR0: [%.4f, %.4f, %.4f, %.4f]", normalized._11, normalized._12, normalized._13, normalized._14);
    KAI_Log("  SrcR1: [%.4f, %.4f, %.4f, %.4f]", normalized._21, normalized._22, normalized._23, normalized._24);
    KAI_Log("  SrcR2: [%.4f, %.4f, %.4f, %.4f]", normalized._31, normalized._32, normalized._33, normalized._34);
    KAI_Log("  SrcR3: [%.4f, %.4f, %.4f, %.4f]", normalized._41, normalized._42, normalized._43, normalized._44);
}

bool TryApplyTargetLeadWriteProbe(ID3D11Buffer* buffer, BYTE* writableData, const D3D11_BUFFER_DESC& desc) {
    if (!kEnableTargetLeadWriteProbe || !buffer || !writableData || !IsScanDelayElapsed()) {
        return false;
    }

    ConstantBufferBinding binding = {};
    if (!TryGetConstantBufferBinding(buffer, binding) || !IsTargetCameraBufferBinding(binding, desc)) {
        return false;
    }

    static constexpr UINT kTargetOffset = 0x40;
    if (kTargetOffset + sizeof(XMFLOAT4X4) > desc.ByteWidth) {
        return false;
    }

    XMFLOAT4X4 raw = {};
    std::memcpy(&raw, writableData + kTargetOffset, sizeof(raw));

    MatrixLayout layout = MatrixLayout::RowMajor;
    const char* kind = nullptr;
    XMFLOAT4X4 normalized = {};
    if (!TryClassifyMatrix(raw, layout, kind, normalized) || IsIdentityMatrix(normalized)) {
        return false;
    }

    const int activeFrame = s_ActivePresentFrameCount.load();
    const int flipWindow = activeFrame / kTargetLeadWriteProbeFlipFrames;
    const float appliedOffset = (flipWindow % 2) == 0 ? kTargetLeadWriteProbeOffset : -kTargetLeadWriteProbeOffset;
    normalized._41 += appliedOffset;

    XMFLOAT4X4 modifiedRaw = normalized;
    if (layout == MatrixLayout::ColumnMajor) {
        XMMATRIX modified = XMLoadFloat4x4(&normalized);
        XMStoreFloat4x4(&modifiedRaw, XMMatrixTranspose(modified));
    }
    std::memcpy(writableData + kTargetOffset, &modifiedRaw, sizeof(modifiedRaw));

    int currentCount = s_TargetLeadWriteLogCount.fetch_add(1);
    if (currentCount < kMaxTargetLeadWriteLogs) {
        KAI_Log("[VR Mod] TargetLeadWriteProbe #%d: Stage=%s Slot=%u Buffer=%p Offset=0x%X Layout=%s Kind=%s AppliedDelta=[%.2f, 0.00, 0.00] ActiveFrame=%d",
            currentCount + 1,
            binding.stage,
            binding.slot,
            buffer,
            kTargetOffset,
            LayoutName(layout),
            kind,
            appliedOffset,
            activeFrame);
    }

    return true;
}

float MatrixTranslationDistance(const XMFLOAT4X4& a, const XMFLOAT4X4& b) {
    const float dx = a._41 - b._41;
    const float dy = a._42 - b._42;
    const float dz = a._43 - b._43;
    return sqrtf(dx * dx + dy * dy + dz * dz);
}

float MatrixRotationDelta(const XMFLOAT4X4& a, const XMFLOAT4X4& b) {
    float maxDelta = 0.0f;
    const float* af = reinterpret_cast<const float*>(&a);
    const float* bf = reinterpret_cast<const float*>(&b);
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            const int idx = row * 4 + col;
            maxDelta = (std::max)(maxDelta, fabsf(af[idx] - bf[idx]));
        }
    }
    return maxDelta;
}

bool IsDistinctTransform(const XMFLOAT4X4& a, const XMFLOAT4X4& b) {
    return MatrixTranslationDistance(a, b) > 2.0f || MatrixRotationDelta(a, b) > 0.05f;
}

bool ShouldLogWideRankSnapshot(const CandidateRankStats& stats) {
    if (stats.nonIdentity < 4 || stats.distinctTransforms == 0) {
        return false;
    }

    const bool quietEnough = stats.distinctTransforms <= 4 ||
        (stats.updates >= 32 && stats.distinctTransforms * 4 <= stats.updates) ||
        (stats.updates >= 128 && stats.distinctTransforms * 3 <= stats.updates);
    if (!quietEnough) {
        return false;
    }

    return stats.updates == 8 ||
        stats.updates == 16 ||
        stats.updates == 32 ||
        stats.updates == 64 ||
        stats.updates == 128 ||
        (stats.updates % 256) == 0;
}

bool TryScoreNearMissCandidate(const CandidateRankStats& stats, CandidateNearMissSnapshot& snapshot, bool* rejectedForChurn = nullptr) {
    if (rejectedForChurn) {
        *rejectedForChurn = false;
    }

    if (!stats.haveLastMatrix || stats.updates < 8 || stats.nonIdentity < 8 || stats.distinctTransforms <= 0) {
        return false;
    }

    const int frameSpanInt = (std::max)(stats.lastFrame - stats.firstFrame + 1, 1);
    const float updates = static_cast<float>((std::max)(stats.updates, 1));
    const float nonIdentity = static_cast<float>(stats.nonIdentity);
    const float distinct = static_cast<float>((std::max)(stats.distinctTransforms, 1));
    const float frameSpan = static_cast<float>(frameSpanInt);
    const float stability = nonIdentity / distinct;
    const float nonIdentityRatio = nonIdentity / updates;
    const float distinctPerFrame = distinct / frameSpan;
    const float updatesPerFrame = updates / frameSpan;
    const float cappedUpdates = (std::min)(updates, 512.0f);
    const float cappedFrameSpan = (std::min)(frameSpan, 300.0f);

    if (distinctPerFrame > 8.0f) {
        if (rejectedForChurn) {
            *rejectedForChurn = true;
        }
        return false;
    }

    snapshot.stats = stats;
    snapshot.stability = stability;
    snapshot.nonIdentityRatio = nonIdentityRatio;
    snapshot.distinctPerFrame = distinctPerFrame;
    snapshot.updatesPerFrame = updatesPerFrame;
    snapshot.frameSpan = frameSpanInt;
    snapshot.score = stability * 20.0f + nonIdentityRatio * 80.0f + cappedFrameSpan * 0.10f + cappedUpdates * 0.01f - distinctPerFrame * 4.0f;
    return true;
}

void LogCandidateNearMissSummaryIfDue() {
    const int tick = s_CandidateNearMissTick.fetch_add(1) + 1;
    if ((tick % kCandidateNearMissSummaryIntervalUploads) != 0) {
        return;
    }

    int summaryIndex = s_CandidateNearMissLogCount.fetch_add(1);
    if (summaryIndex >= kMaxCandidateNearMissSummaries) {
        return;
    }

    std::vector<CandidateNearMissSnapshot> top;
    size_t totalStats = 0;
    size_t eligibleStats = 0;
    size_t churnRejectedStats = 0;
    {
        std::lock_guard<std::mutex> lock(g_CandidateRankMutex);
        totalStats = g_CandidateRankStats.size();
        for (const auto& entry : g_CandidateRankStats) {
            CandidateNearMissSnapshot candidate = {};
            bool rejectedForChurn = false;
            if (!TryScoreNearMissCandidate(entry.second, candidate, &rejectedForChurn)) {
                if (rejectedForChurn) {
                    churnRejectedStats++;
                }
                continue;
            }

            eligibleStats++;
            top.push_back(candidate);
        }
    }

    std::sort(top.begin(), top.end(), [](const CandidateNearMissSnapshot& a, const CandidateNearMissSnapshot& b) {
        return a.score > b.score;
    });

    if (top.size() > static_cast<size_t>(kCandidateNearMissTopCount)) {
        top.resize(kCandidateNearMissTopCount);
    }

    const int activeFrame = s_ActivePresentFrameCount.load();
    KAI_Log("[VR Mod] CandidateNearMissSummary #%d: ActiveFrame=%d UploadTick=%d TotalRankStats=%llu Eligible=%llu ChurnRejected=%llu LoggedTop=%llu",
        summaryIndex + 1,
        activeFrame,
        tick,
        static_cast<unsigned long long>(totalStats),
        static_cast<unsigned long long>(eligibleStats),
        static_cast<unsigned long long>(churnRejectedStats),
        static_cast<unsigned long long>(top.size()));

    for (size_t i = 0; i < top.size(); ++i) {
        const CandidateNearMissSnapshot& candidate = top[i];
        const CandidateRankStats& stats = candidate.stats;
        KAI_Log("[VR Mod] CandidateNearMissRank #%d.%llu: Stage=%s Buffer=%p Slot=%u Size=%u Offset=0x%X Score=%.2f Stability=%.2f NonIdentityRatio=%.3f DistinctPerFrame=%.2f UpdatesPerFrame=%.2f FrameSpan=%d Updates=%d NonIdentity=%d Identity=%d Distinct=%d Frames=%d-%d LastLayout=%s LastKind=%s LastT=[%.2f, %.2f, %.2f]",
            summaryIndex + 1,
            static_cast<unsigned long long>(i + 1),
            stats.stage,
            reinterpret_cast<void*>(stats.buffer),
            stats.slot,
            stats.size,
            stats.offset,
            candidate.score,
            candidate.stability,
            candidate.nonIdentityRatio,
            candidate.distinctPerFrame,
            candidate.updatesPerFrame,
            candidate.frameSpan,
            stats.updates,
            stats.nonIdentity,
            stats.identity,
            stats.distinctTransforms,
            stats.firstFrame,
            stats.lastFrame,
            stats.haveLastMatrix ? LayoutName(stats.lastLayout) : "None",
            stats.haveLastMatrix ? stats.lastKind : "None",
            stats.lastMatrix._41,
            stats.lastMatrix._42,
            stats.lastMatrix._43);
    }
}

bool IsDeferredConstantBufferStage(const char* stage) {
    return stage && std::strncmp(stage, "Deferred", 8) == 0;
}

uint64_t CandidateRankStageHash(const char* stage) {
    uint64_t hash = 1469598103934665603ULL;
    if (!stage) {
        return hash;
    }

    while (*stage) {
        hash ^= static_cast<unsigned char>(*stage++);
        hash *= 1099511628211ULL;
    }
    return hash;
}

bool RecordDeferredConstantBufferCandidateRanking(ID3D11Buffer* buffer, const void* data, const D3D11_BUFFER_DESC& desc) {
    if (!buffer || !data || !(desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER)) {
        return false;
    }

    if (desc.ByteWidth < sizeof(XMFLOAT4X4) || desc.ByteWidth > 8192) {
        return false;
    }

    ConstantBufferBinding binding = {};
    if (!TryGetConstantBufferBinding(buffer, binding) || !IsDeferredConstantBufferStage(binding.stage) || binding.slot >= 16) {
        return false;
    }

    const int activeFrame = s_ActivePresentFrameCount.load();
    const BYTE* bytes = reinterpret_cast<const BYTE*>(data);
    static constexpr UINT kMatrixRegisterStride = 16;

    for (UINT offset = 0; offset + sizeof(XMFLOAT4X4) <= desc.ByteWidth; offset += kMatrixRegisterStride) {
        if (IsRejectedVisibleProbeCandidate(binding, desc, offset)) {
            continue;
        }

        if (offset + sizeof(XMFLOAT4X4) > desc.ByteWidth) {
            continue;
        }

        XMFLOAT4X4 raw = {};
        std::memcpy(&raw, bytes + offset, sizeof(raw));

        MatrixLayout layout = MatrixLayout::RowMajor;
        const char* kind = nullptr;
        XMFLOAT4X4 normalized = {};
        if (!TryClassifyMatrix(raw, layout, kind, normalized)) {
            continue;
        }

        const bool isIdentity = IsIdentityMatrix(normalized);
        const uint64_t bufferBits = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(buffer)) & 0x00007FFFFFFFFFFFULL;
        const uint64_t offsetRegister = static_cast<uint64_t>(offset / kMatrixRegisterStride) & 0x01FFULL;
        const uint64_t stageBits = CandidateRankStageHash(binding.stage) & 0x0FULL;
        const uint64_t key = (static_cast<uint64_t>(binding.slot) << 60) | (stageBits << 56) | (offsetRegister << 47) | bufferBits;

        CandidateRankStats snapshot = {};
        bool shouldLog = false;
        {
            std::lock_guard<std::mutex> lock(g_CandidateRankMutex);
            CandidateRankStats& stats = g_CandidateRankStats[key];
            if (stats.updates == 0) {
                strncpy_s(stats.stage, binding.stage, _TRUNCATE);
                stats.buffer = reinterpret_cast<uintptr_t>(buffer);
                stats.slot = binding.slot;
                stats.size = desc.ByteWidth;
                stats.offset = offset;
                stats.firstFrame = activeFrame;
                stats.distinctTransforms = 0;
            }

            stats.updates++;
            stats.lastFrame = activeFrame;
            if (isIdentity) {
                stats.identity++;
            }
            else {
                stats.nonIdentity++;
                if (!stats.haveLastMatrix || IsDistinctTransform(stats.lastMatrix, normalized)) {
                    stats.distinctTransforms++;
                }
                stats.lastMatrix = normalized;
                stats.lastLayout = layout;
                strncpy_s(stats.lastKind, kind ? kind : "Unknown", _TRUNCATE);
                stats.haveLastMatrix = true;
            }

            shouldLog = ShouldLogWideRankSnapshot(stats);
            snapshot = stats;
        }

        if (!shouldLog) {
            continue;
        }

        int logIndex = s_CandidateRankLogCount.fetch_add(1);
        if (logIndex >= kMaxCandidateRankLogs) {
            return true;
        }

        KAI_Log("[VR Mod] CandidateWideRank[%s] #%d: Buffer=%p Slot=%u Size=%u Offset=0x%X Updates=%d NonIdentity=%d Identity=%d Distinct=%d Frames=%d-%d LastLayout=%s LastKind=%s LastT=[%.2f, %.2f, %.2f]",
            snapshot.stage,
            logIndex + 1,
            reinterpret_cast<void*>(snapshot.buffer),
            snapshot.slot,
            snapshot.size,
            snapshot.offset,
            snapshot.updates,
            snapshot.nonIdentity,
            snapshot.identity,
            snapshot.distinctTransforms,
            snapshot.firstFrame,
            snapshot.lastFrame,
            snapshot.haveLastMatrix ? LayoutName(snapshot.lastLayout) : "None",
            snapshot.haveLastMatrix ? snapshot.lastKind : "None",
            snapshot.lastMatrix._41,
            snapshot.lastMatrix._42,
            snapshot.lastMatrix._43);
    }

    LogCandidateNearMissSummaryIfDue();
    return true;
}

void LogCreatedConstantBuffer(ID3D11Buffer* buffer, const D3D11_BUFFER_DESC& desc, const D3D11_SUBRESOURCE_DATA* initialData) {
    if (!(desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER)) {
        return;
    }

    int currentCount = s_CreateBufferLogCount.fetch_add(1);
    if (currentCount < kMaxCreateBufferLogs) {
        KAI_Log("[VR Mod] CreateBuffer[CB] #%d: Buffer=%p Size=%u Usage=%s CPU=0x%X Misc=0x%X Stride=%u InitialData=%s",
            currentCount + 1,
            buffer,
            desc.ByteWidth,
            UsageName(desc.Usage),
            desc.CPUAccessFlags,
            desc.MiscFlags,
            desc.StructureByteStride,
            (initialData && initialData->pSysMem) ? "YES" : "NO");
    }

    if (initialData && initialData->pSysMem && IsScanDelayElapsed()) {
        ScanBufferForMatrixCandidates("CreateBuffer", buffer, initialData->pSysMem, desc);
    }
}

void LogBoundConstantBuffers(const char* stage, ID3D11Buffer* const* buffers, UINT startSlot, UINT numBuffers) {
    if (!buffers || numBuffers == 0) {
        return;
    }

    for (UINT i = 0; i < numBuffers; ++i) {
        ID3D11Buffer* buffer = buffers[i];
        if (!buffer) {
            continue;
        }

        D3D11_BUFFER_DESC desc = {};
        buffer->GetDesc(&desc);
        if (!(desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER)) {
            continue;
        }

        RememberConstantBufferBinding(stage, startSlot + i, buffer);

        bool firstSeen = false;
        {
            std::lock_guard<std::mutex> lock(g_SeenConstantBufferMutex);
            firstSeen = g_SeenConstantBuffers.insert(buffer).second;
        }

        if (!firstSeen) {
            continue;
        }

        int currentCount = s_BoundCBLogCount.fetch_add(1);
        if (currentCount >= kMaxBoundCBLogs) {
            return;
        }

        char label[16] = {};
        sprintf_s(label, "%s%u", stage, startSlot + i);
        std::vector<BYTE> upload;
        if (IsScanDelayElapsed() && TryGetCachedBufferUpload(buffer, upload) && upload.size() == desc.ByteWidth) {
            ScanBufferForMatrixCandidates(label, buffer, upload.data(), desc);
            DumpSurveyConstantBufferRegisters(label, buffer, upload.data(), desc);
        }

        KAI_Log("[VR Mod] BoundCB[%s] #%d: Slot=%u Buffer=%p Size=%u Usage=%s CPU=0x%X Misc=0x%X Stride=%u",
            stage,
            currentCount + 1,
            startSlot + i,
            buffer,
            desc.ByteWidth,
            UsageName(desc.Usage),
            desc.CPUAccessFlags,
            desc.MiscFlags,
            desc.StructureByteStride);
    }
}

void LogShaderResourceBuffers(const char* stage, ID3D11ShaderResourceView* const* views, UINT startSlot, UINT numViews) {
    if (!views || numViews == 0) {
        return;
    }

    for (UINT i = 0; i < numViews; ++i) {
        ID3D11ShaderResourceView* view = views[i];
        if (!view) {
            continue;
        }

        ID3D11Resource* resource = nullptr;
        view->GetResource(&resource);
        if (!resource) {
            continue;
        }

        D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
        resource->GetType(&dim);
        if (dim != D3D11_RESOURCE_DIMENSION_BUFFER) {
            resource->Release();
            continue;
        }

        ID3D11Buffer* buffer = (ID3D11Buffer*)resource;
        D3D11_BUFFER_DESC desc = {};
        buffer->GetDesc(&desc);

        D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
        view->GetDesc(&srvDesc);

        int currentCount = s_ShaderResourceLogCount.fetch_add(1);
        if (currentCount < kMaxShaderResourceLogs) {
            KAI_Log("[VR Mod] SRVBuffer[%s] #%d: Slot=%u View=%p Buffer=%p Size=%u Usage=%s Bind=0x%X Format=%u ViewDim=%u FirstElement=%u NumElements=%u",
                stage,
                currentCount + 1,
                startSlot + i,
                view,
                buffer,
                desc.ByteWidth,
                UsageName(desc.Usage),
                desc.BindFlags,
                srvDesc.Format,
                srvDesc.ViewDimension,
                srvDesc.Buffer.FirstElement,
                srvDesc.Buffer.NumElements);
        }

        if (IsScanDelayElapsed()) {
            char label[24] = {};
            sprintf_s(label, "%s_SRV%u", stage, startSlot + i);
            std::vector<BYTE> upload;
            if (TryGetCachedBufferUpload(buffer, upload) && upload.size() == desc.ByteWidth) {
                ScanBufferForMatrixCandidates(label, buffer, upload.data(), desc);
                DumpSurveyConstantBufferRegisters(label, buffer, upload.data(), desc);
            }
        }

        resource->Release();
    }
}

void TrackInterestingConstantBufferBinding(const char* stage, UINT startSlot, UINT numBuffers, ID3D11Buffer* const* buffers) {
    if (!buffers || numBuffers == 0) {
        return;
    }

    for (UINT i = 0; i < numBuffers; ++i) {
        const UINT slot = startSlot + i;
        const uint32_t slotMask = InterestingSlotMask(stage, slot);
        if (slotMask == 0) {
            continue;
        }

        ID3D11Buffer* buffer = buffers[i];
        if (!buffer) {
            continue;
        }

        bool firstForSlot = false;
        {
            std::lock_guard<std::mutex> lock(g_TrackedInterestingBufferMutex);
            uint32_t& mask = g_TrackedInterestingBuffers[reinterpret_cast<uintptr_t>(buffer)];
            firstForSlot = (mask & slotMask) == 0;
            mask |= slotMask;
        }

        if (firstForSlot) {
            D3D11_BUFFER_DESC desc = {};
            buffer->GetDesc(&desc);
            int currentCount = s_TrackedCBTrackLogCount.fetch_add(1);
            if (currentCount < 24) {
                KAI_Log("[VR Mod] TrackCB #%d: Stage=%s Slot=%u Buffer=%p Size=%u Usage=%s CPU=0x%X",
                    currentCount + 1,
                    stage,
                    slot,
                    buffer,
                    desc.ByteWidth,
                    UsageName(desc.Usage),
                    desc.CPUAccessFlags);
            }
        }
    }
}

uint32_t GetTrackedInterestingMask(ID3D11Buffer* buffer) {
    if (!buffer) {
        return 0;
    }

    std::lock_guard<std::mutex> lock(g_TrackedInterestingBufferMutex);
    auto it = g_TrackedInterestingBuffers.find(reinterpret_cast<uintptr_t>(buffer));
    if (it == g_TrackedInterestingBuffers.end()) {
        return 0;
    }

    return it->second;
}

struct TrackedRegisterDumpState {
    BYTE lastData[65536] = {};
    UINT lastSize = 0;
    int dumpCount = 0;
    bool haveLastData = false;
};

void DumpTrackedConstantBufferRegisters(ID3D11Buffer* buffer, uint32_t slotMask, const void* data, const D3D11_BUFFER_DESC& desc) {
    if (!data || desc.ByteWidth < 16) {
        return;
    }

    static std::unordered_map<uintptr_t, TrackedRegisterDumpState> s_DumpStates;
    static std::mutex s_DumpStateMutex;

    const BYTE* bytes = reinterpret_cast<const BYTE*>(data);
    const UINT bytesToInspect = std::min<UINT>(desc.ByteWidth, 65536);
    int loggedRegisters = 0;
    int dumpIndex = 0;
    char slotLabel[32] = {};
    BuildTrackedSlotLabel(slotMask, slotLabel, sizeof(slotLabel));

    {
        std::lock_guard<std::mutex> lock(s_DumpStateMutex);
        TrackedRegisterDumpState& state = s_DumpStates[reinterpret_cast<uintptr_t>(buffer)];
        if (state.dumpCount >= kMaxTrackedCBDumpsPerBuffer) {
            return;
        }

        dumpIndex = state.dumpCount++;
        const bool haveMatchingLastData = state.haveLastData && state.lastSize == desc.ByteWidth;

        KAI_Log("[VR Mod] === START TRACKED CB RAW DUMP #%d Buffer=%p Slots=%s Size=%u Mode=%s ===",
            dumpIndex + 1,
            buffer,
            slotLabel,
            desc.ByteWidth,
            haveMatchingLastData ? "changed non-zero registers" : "initial non-zero registers");

        for (UINT offset = 0; offset + 16 <= bytesToInspect; offset += 16) {
            float values[4] = {};
            std::memcpy(values, bytes + offset, sizeof(values));

            if (!IsFiniteRegister(values) || IsZeroRegister(values)) {
                continue;
            }

            if (haveMatchingLastData && std::memcmp(state.lastData + offset, bytes + offset, 16) == 0) {
                continue;
            }

            KAI_Log("[VR Mod] %s c%03u @0x%04X: [%.6f, %.6f, %.6f, %.6f]",
                slotLabel,
                offset / 16,
                offset,
                values[0],
                values[1],
                values[2],
                values[3]);

            ++loggedRegisters;
            if (loggedRegisters >= kMaxTrackedCBDumpRegisters) {
                KAI_Log("[VR Mod] %s dump truncated after %d registers.", slotLabel, loggedRegisters);
                break;
            }
        }

        std::memcpy(state.lastData, bytes, bytesToInspect);
        state.lastSize = desc.ByteWidth;
        state.haveLastData = true;

        KAI_Log("[VR Mod] === END TRACKED CB RAW DUMP #%d Buffer=%p Slots=%s LoggedRegisters=%d ===",
            dumpIndex + 1,
            buffer,
            slotLabel,
            loggedRegisters);
    }

    s_TrackedCBDumpLogCount.fetch_add(1);
}

void CacheWholeBufferUpload(ID3D11Buffer* buffer, const void* data, const D3D11_BUFFER_DESC& desc) {
    if (!buffer || !data || desc.ByteWidth < 16 || desc.ByteWidth > kMaxLargeMappedBufferBytes) {
        return;
    }

    std::lock_guard<std::mutex> lock(g_LastConstantBufferUploadMutex);
    std::vector<BYTE>& cached = g_LastConstantBufferUploads[reinterpret_cast<uintptr_t>(buffer)];
    cached.assign(reinterpret_cast<const BYTE*>(data), reinterpret_cast<const BYTE*>(data) + desc.ByteWidth);
}

void CacheBufferUpload(ID3D11Buffer* buffer, const void* data, const D3D11_BUFFER_DESC& desc, const D3D11_BOX* dstBox) {
    const UINT interestingBindFlags = D3D11_BIND_CONSTANT_BUFFER | D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    if (!buffer || !data || !(desc.BindFlags & interestingBindFlags) || desc.ByteWidth < 16 || desc.ByteWidth > kMaxCachedBufferBytes) {
        return;
    }

    UINT updateOffset = 0;
    UINT updateSize = desc.ByteWidth;
    if (dstBox) {
        if (dstBox->right <= dstBox->left || dstBox->left >= desc.ByteWidth) {
            return;
        }

        updateOffset = dstBox->left;
        updateSize = std::min<UINT>(dstBox->right - dstBox->left, desc.ByteWidth - updateOffset);
    }

    std::lock_guard<std::mutex> lock(g_LastConstantBufferUploadMutex);
    std::vector<BYTE>& cached = g_LastConstantBufferUploads[reinterpret_cast<uintptr_t>(buffer)];
    if (cached.size() != desc.ByteWidth) {
        cached.assign(desc.ByteWidth, 0);
    }
    std::memcpy(cached.data() + updateOffset, data, updateSize);
}

bool TryGetCachedBufferUpload(ID3D11Buffer* buffer, std::vector<BYTE>& upload) {
    if (!buffer) {
        return false;
    }

    std::lock_guard<std::mutex> lock(g_LastConstantBufferUploadMutex);
    auto it = g_LastConstantBufferUploads.find(reinterpret_cast<uintptr_t>(buffer));
    if (it == g_LastConstantBufferUploads.end()) {
        return false;
    }

    upload = it->second;
    return true;
}

void InspectLargeMappedBufferUpload(ID3D11Buffer* buffer, const void* data, const D3D11_BUFFER_DESC& desc) {
    if (!buffer || !data || desc.ByteWidth <= kMaxMatrixScanBytes || desc.ByteWidth > kMaxLargeMappedBufferBytes) {
        return;
    }
    if (desc.Usage != D3D11_USAGE_STAGING || !(desc.CPUAccessFlags & D3D11_CPU_ACCESS_WRITE)) {
        return;
    }
    if (!IsScanDelayElapsed()) {
        return;
    }

    int currentCount = s_LargeMappedScanLogCount.fetch_add(1);
    if (currentCount >= kMaxLargeMappedScanLogs) {
        return;
    }

    KAI_Log("[VR Mod] LargeMapScan #%d: Buffer=%p Size=%u Usage=%s CPU=0x%X ScanBytes=%u",
        currentCount + 1,
        buffer,
        desc.ByteWidth,
        UsageName(desc.Usage),
        desc.CPUAccessFlags,
        desc.ByteWidth < kMaxLargeMappedBufferScanBytes ? desc.ByteWidth : kMaxLargeMappedBufferScanBytes);

    CacheWholeBufferUpload(buffer, data, desc);
    ScanBufferForMatrixCandidates("MapLarge", buffer, data, desc, kMaxLargeMappedBufferScanBytes);
}

void PropagateCachedBufferCopy(ID3D11Resource* dstResource, UINT dstOffset, ID3D11Resource* srcResource, const D3D11_BOX* srcBox, const char* sourceLabel) {
    if (!dstResource || !srcResource) {
        return;
    }

    D3D11_RESOURCE_DIMENSION dstDim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    D3D11_RESOURCE_DIMENSION srcDim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    dstResource->GetType(&dstDim);
    srcResource->GetType(&srcDim);
    if (dstDim != D3D11_RESOURCE_DIMENSION_BUFFER || srcDim != D3D11_RESOURCE_DIMENSION_BUFFER) {
        return;
    }

    ID3D11Buffer* dstBuffer = (ID3D11Buffer*)dstResource;
    ID3D11Buffer* srcBuffer = (ID3D11Buffer*)srcResource;
    D3D11_BUFFER_DESC dstDesc = {};
    D3D11_BUFFER_DESC srcDesc = {};
    dstBuffer->GetDesc(&dstDesc);
    srcBuffer->GetDesc(&srcDesc);

    int currentCount = s_CopyResourceLogCount.fetch_add(1);
    if (currentCount < kMaxCopyResourceLogs) {
        KAI_Log("[VR Mod] BufferCopy[%s] #%d: Dst=%p DstSize=%u Src=%p SrcSize=%u DstOffset=%u SrcLeft=%u SrcRight=%u",
            sourceLabel,
            currentCount + 1,
            dstBuffer,
            dstDesc.ByteWidth,
            srcBuffer,
            srcDesc.ByteWidth,
            dstOffset,
            srcBox ? srcBox->left : 0,
            srcBox ? srcBox->right : srcDesc.ByteWidth);
    }

    std::vector<BYTE> srcUpload;
    if (!TryGetCachedBufferUpload(srcBuffer, srcUpload)) {
        return;
    }

    const UINT srcOffset = srcBox ? srcBox->left : 0;
    const UINT srcRight = srcBox ? srcBox->right : srcDesc.ByteWidth;
    if (srcRight <= srcOffset || srcOffset >= srcUpload.size() || dstOffset >= dstDesc.ByteWidth) {
        return;
    }

    const bool largeCopy = dstDesc.ByteWidth > kMaxCachedBufferBytes || srcUpload.size() > kMaxCachedBufferBytes;
    const UINT maxCacheBytes = largeCopy ? kMaxLargeMappedBufferBytes : kMaxCachedBufferBytes;
    if (dstDesc.ByteWidth > maxCacheBytes || srcUpload.size() > maxCacheBytes) {
        return;
    }

    const UINT bytesToCopy = std::min<UINT>(srcRight - srcOffset, std::min<UINT>((UINT)srcUpload.size() - srcOffset, dstDesc.ByteWidth - dstOffset));
    if (bytesToCopy == 0) {
        return;
    }

    if (largeCopy) {
        int largeCopyCount = s_LargeCopyPropagationCount.fetch_add(1);
        if (largeCopyCount >= kMaxLargeCopyPropagations) {
            return;
        }
        KAI_Log("[VR Mod] LargeBufferCopyCache #%d: Source=%s Dst=%p DstSize=%u Src=%p SrcSize=%u Bytes=%u",
            largeCopyCount + 1,
            sourceLabel,
            dstBuffer,
            dstDesc.ByteWidth,
            srcBuffer,
            srcDesc.ByteWidth,
            bytesToCopy);
    }

    if (dstDesc.ByteWidth > kMaxCachedBufferBytes && !largeCopy) {
        return;
    }

    {
        std::lock_guard<std::mutex> lock(g_LastConstantBufferUploadMutex);
        std::vector<BYTE>& dstUpload = g_LastConstantBufferUploads[reinterpret_cast<uintptr_t>(dstBuffer)];
        if (dstUpload.size() != dstDesc.ByteWidth) {
            dstUpload.assign(dstDesc.ByteWidth, 0);
        }
        std::memcpy(dstUpload.data() + dstOffset, srcUpload.data() + srcOffset, bytesToCopy);
    }

    if (IsScanDelayElapsed()) {
        std::vector<BYTE> dstUpload;
        if (TryGetCachedBufferUpload(dstBuffer, dstUpload) && dstUpload.size() == dstDesc.ByteWidth) {
            ScanBufferForMatrixCandidates(sourceLabel, dstBuffer, dstUpload.data(), dstDesc, largeCopy ? kMaxLargeMappedBufferScanBytes : kMaxMatrixScanBytes);
        }
    }
}

void DumpSurveyConstantBufferRegisters(const char* label, ID3D11Buffer* buffer, const void* data, const D3D11_BUFFER_DESC& desc) {
    if (!label || !buffer || !data || desc.ByteWidth < 16) {
        return;
    }

    {
        std::lock_guard<std::mutex> lock(g_SurveyDumpedBufferMutex);
        if (!g_SurveyDumpedBuffers.insert(reinterpret_cast<uintptr_t>(buffer)).second) {
            return;
        }
    }

    int dumpIndex = s_DrawSurveyDumpCount.fetch_add(1);
    if (dumpIndex >= kMaxDrawSurveyDumps) {
        return;
    }

    const BYTE* bytes = reinterpret_cast<const BYTE*>(data);
    const UINT bytesToInspect = std::min<UINT>(desc.ByteWidth, 65536);
    int loggedRegisters = 0;

    KAI_Log("[VR Mod] === START DRAW-BOUND CB DUMP #%d Buffer=%p Slot=%s Size=%u ===",
        dumpIndex + 1,
        buffer,
        label,
        desc.ByteWidth);

    for (UINT offset = 0; offset + 16 <= bytesToInspect; offset += 16) {
        float values[4] = {};
        std::memcpy(values, bytes + offset, sizeof(values));

        if (!IsFiniteRegister(values) || IsZeroRegister(values)) {
            continue;
        }

        KAI_Log("[VR Mod] %s c%03u @0x%04X: [%.6f, %.6f, %.6f, %.6f]",
            label,
            offset / 16,
            offset,
            values[0],
            values[1],
            values[2],
            values[3]);

        ++loggedRegisters;
        if (loggedRegisters >= kMaxDrawSurveyRegisters) {
            KAI_Log("[VR Mod] %s draw-bound dump truncated after %d registers.", label, loggedRegisters);
            break;
        }
    }

    KAI_Log("[VR Mod] === END DRAW-BOUND CB DUMP #%d Buffer=%p Slot=%s LoggedRegisters=%d ===",
        dumpIndex + 1,
        buffer,
        label,
        loggedRegisters);
}

bool ShouldSurveyThisDraw() {
    if (!IsScanDelayElapsed()) {
        return false;
    }

    HWND gameWindow = s_GameWindow.load();
    if (!gameWindow || GetForegroundWindow() != gameWindow) {
        return false;
    }

    const int frame = s_ActivePresentFrameCount.load();
    if (frame <= 0 || frame > kMaxDrawSurveyFrames) {
        return false;
    }

    static std::mutex s_FrameSurveyMutex;
    static int s_LastFrame = -1;
    static int s_DrawsThisFrame = 0;
    static int s_SurveysThisFrame = 0;

    std::lock_guard<std::mutex> lock(s_FrameSurveyMutex);
    if (s_LastFrame != frame) {
        s_LastFrame = frame;
        s_DrawsThisFrame = 0;
        s_SurveysThisFrame = 0;
    }

    ++s_DrawsThisFrame;

    if (s_SurveysThisFrame >= kMaxDrawSurveysPerFrame) {
        return false;
    }

    const bool earlyDraw = s_DrawsThisFrame <= 8;
    const bool powerOfTwoDraw = s_DrawsThisFrame <= 2048 && (s_DrawsThisFrame & (s_DrawsThisFrame - 1)) == 0;
    const bool intervalDraw = (s_DrawsThisFrame % 96) == 0;
    if (!earlyDraw && !powerOfTwoDraw && !intervalDraw) {
        return false;
    }

    ++s_SurveysThisFrame;
    s_DrawSurveyCallCount.fetch_add(1);

    int sampleLogIndex = s_DrawSurveySampleLogCount.fetch_add(1);
    if (sampleLogIndex < kMaxDrawSurveySampleLogs) {
        KAI_Log("[VR Mod] DrawSurvey #%d: ActiveFrame=%d DrawInFrame=%d SurveyInFrame=%d",
            sampleLogIndex + 1,
            frame,
            s_DrawsThisFrame,
            s_SurveysThisFrame);
    }

    return true;
}

void InspectDrawStageConstantBuffers(ID3D11DeviceContext* context, const char* stage, ID3D11Buffer** buffers) {
    if (!context || !stage || !buffers) {
        return;
    }

    for (UINT slot = 0; slot < 16; ++slot) {
        ID3D11Buffer* buffer = buffers[slot];
        if (!buffer) {
            continue;
        }

        D3D11_BUFFER_DESC desc = {};
        buffer->GetDesc(&desc);
        if (!(desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER)) {
            buffer->Release();
            continue;
        }

        const uintptr_t bindingKey = (reinterpret_cast<uintptr_t>(buffer) >> 4) ^ (static_cast<uintptr_t>(stage[0]) << 24) ^ slot;
        bool firstBinding = false;
        {
            std::lock_guard<std::mutex> lock(g_SeenDrawBindingMutex);
            firstBinding = g_SeenDrawBindings.insert(bindingKey).second;
        }

        char label[16] = {};
        sprintf_s(label, "%s%u", stage, slot);

        std::vector<BYTE> upload;
        const bool haveUpload = TryGetCachedBufferUpload(buffer, upload);

        if (firstBinding) {
            int currentCount = s_DrawBindingLogCount.fetch_add(1);
            if (currentCount < kMaxDrawBindingLogs) {
                KAI_Log("[VR Mod] DrawCB #%d: Stage=%s Slot=%u Buffer=%p Size=%u Usage=%s CachedUpload=%s",
                    currentCount + 1,
                    stage,
                    slot,
                    buffer,
                    desc.ByteWidth,
                    UsageName(desc.Usage),
                    haveUpload ? "YES" : "NO");
            }
        }

        if (haveUpload && upload.size() == desc.ByteWidth) {
            ScanBufferForMatrixCandidates(label, buffer, upload.data(), desc);
            DumpSurveyConstantBufferRegisters(label, buffer, upload.data(), desc);
        }

        buffer->Release();
    }
}

void InspectDrawConstantBuffers(ID3D11DeviceContext* context) {
    if (!context || !ShouldSurveyThisDraw()) {
        return;
    }

    ID3D11Buffer* vsBuffers[16] = {};
    ID3D11Buffer* hsBuffers[16] = {};
    ID3D11Buffer* dsBuffers[16] = {};
    ID3D11Buffer* psBuffers[16] = {};
    ID3D11Buffer* gsBuffers[16] = {};

    context->VSGetConstantBuffers(0, 16, vsBuffers);
    context->HSGetConstantBuffers(0, 16, hsBuffers);
    context->DSGetConstantBuffers(0, 16, dsBuffers);
    context->PSGetConstantBuffers(0, 16, psBuffers);
    context->GSGetConstantBuffers(0, 16, gsBuffers);

    InspectDrawStageConstantBuffers(context, "VS", vsBuffers);
    InspectDrawStageConstantBuffers(context, "HS", hsBuffers);
    InspectDrawStageConstantBuffers(context, "DS", dsBuffers);
    InspectDrawStageConstantBuffers(context, "PS", psBuffers);
    InspectDrawStageConstantBuffers(context, "GS", gsBuffers);
}

bool InstallDeferredContextHooks(ID3D11DeviceContext* context) {
    if (!context) {
        return false;
    }

    void** contextVMT = *(void***)context;
    bool ok = true;

    ok = CreateTrackedHook(contextVMT[11], (LPVOID)&hkDeferredVSSetShader, (LPVOID*)&oDeferredVSSetShader, true) && ok;
    ok = CreateTrackedHook(contextVMT[7], (LPVOID)&hkDeferredVSSetConstantBuffers, (LPVOID*)&oDeferredVSSetConstantBuffers, true) && ok;
    ok = CreateTrackedHook(contextVMT[25], (LPVOID)&hkDeferredVSSetShaderResources, (LPVOID*)&oDeferredVSSetShaderResources, true) && ok;
    ok = CreateTrackedHook(contextVMT[16], (LPVOID)&hkDeferredPSSetConstantBuffers, (LPVOID*)&oDeferredPSSetConstantBuffers, true) && ok;
    ok = CreateTrackedHook(contextVMT[8], (LPVOID)&hkDeferredPSSetShaderResources, (LPVOID*)&oDeferredPSSetShaderResources, true) && ok;
    ok = CreateTrackedHook(contextVMT[22], (LPVOID)&hkDeferredGSSetConstantBuffers, (LPVOID*)&oDeferredGSSetConstantBuffers, true) && ok;
    ok = CreateTrackedHook(contextVMT[31], (LPVOID)&hkDeferredGSSetShaderResources, (LPVOID*)&oDeferredGSSetShaderResources, true) && ok;
    ok = CreateTrackedHook(contextVMT[62], (LPVOID)&hkDeferredHSSetConstantBuffers, (LPVOID*)&oDeferredHSSetConstantBuffers, true) && ok;
    ok = CreateTrackedHook(contextVMT[59], (LPVOID)&hkDeferredHSSetShaderResources, (LPVOID*)&oDeferredHSSetShaderResources, true) && ok;
    ok = CreateTrackedHook(contextVMT[66], (LPVOID)&hkDeferredDSSetConstantBuffers, (LPVOID*)&oDeferredDSSetConstantBuffers, true) && ok;
    ok = CreateTrackedHook(contextVMT[63], (LPVOID)&hkDeferredDSSetShaderResources, (LPVOID*)&oDeferredDSSetShaderResources, true) && ok;
    ok = CreateTrackedHook(contextVMT[71], (LPVOID)&hkDeferredCSSetConstantBuffers, (LPVOID*)&oDeferredCSSetConstantBuffers, true) && ok;
    ok = CreateTrackedHook(contextVMT[67], (LPVOID)&hkDeferredCSSetShaderResources, (LPVOID*)&oDeferredCSSetShaderResources, true) && ok;
    ok = CreateTrackedHook(contextVMT[12], (LPVOID)&hkDeferredDrawIndexed, (LPVOID*)&oDeferredDrawIndexed, true) && ok;
    ok = CreateTrackedHook(contextVMT[13], (LPVOID)&hkDeferredDraw, (LPVOID*)&oDeferredDraw, true) && ok;
    ok = CreateTrackedHook(contextVMT[20], (LPVOID)&hkDeferredDrawIndexedInstanced, (LPVOID*)&oDeferredDrawIndexedInstanced, true) && ok;
    ok = CreateTrackedHook(contextVMT[21], (LPVOID)&hkDeferredDrawInstanced, (LPVOID*)&oDeferredDrawInstanced, true) && ok;
    ok = CreateTrackedHook(contextVMT[46], (LPVOID)&hkDeferredCopySubresourceRegion, (LPVOID*)&oDeferredCopySubresourceRegion, true) && ok;
    ok = CreateTrackedHook(contextVMT[47], (LPVOID)&hkDeferredCopyResource, (LPVOID*)&oDeferredCopyResource, true) && ok;
    ok = CreateTrackedHook(contextVMT[48], (LPVOID)&hkDeferredUpdateSubresource, (LPVOID*)&oDeferredUpdateSubresource, true) && ok;

    int currentCount = s_DeferredHookLogCount.fetch_add(1);
    if (currentCount < kMaxDeferredHookLogs) {
        KAI_Log("[VR Mod] DeferredContextHooks #%d: Context=%p Status=%s VSSetShader=%p VSSetCB=%p DrawIndexed=%p UpdateSubresource=%p",
            currentCount + 1,
            context,
            ok ? "OK" : "PARTIAL",
            contextVMT[11],
            contextVMT[7],
            contextVMT[12],
            contextVMT[48]);
    }

    return ok;
}

void ScanBufferForMatrixCandidates(const char* source, ID3D11Resource* resource, const void* data, const D3D11_BUFFER_DESC& desc, UINT maxScanBytes) {
    const UINT bytesToScan = desc.ByteWidth < maxScanBytes ? desc.ByteWidth : maxScanBytes;
    if (!data || bytesToScan < sizeof(XMFLOAT4X4)) {
        return;
    }

    const BYTE* bytes = reinterpret_cast<const BYTE*>(data);
    const UINT stride = 16; // Constant-buffer registers are 16 bytes; matrices are not always 64-byte aligned.

    for (UINT offset = 0; offset + sizeof(XMFLOAT4X4) <= bytesToScan; offset += stride) {
        XMFLOAT4X4 raw;
        std::memcpy(&raw, bytes + offset, sizeof(raw));

        MatrixLayout layout = MatrixLayout::RowMajor;
        const char* kind = nullptr;
        XMFLOAT4X4 normalized = {};
        if (!TryClassifyMatrix(raw, layout, kind, normalized)) {
            continue;
        }

        // --- NEW SCANNER FEED ---
        if (CameraScanner::Get().GetState() == ScanState::CAPTURE_BASELINE) {
            CameraScanner::Get().ProcessMatrix(reinterpret_cast<uintptr_t>(data), offset, normalized);
        }
        // ------------------------

        int currentCount = s_CandidateLogCount.fetch_add(1);
        if (currentCount >= kMaxCandidateLogs) {
            return;
        }

        KAI_Log("[VR Mod] Candidate[%s] #%d: Resource=%p Size=%u Offset=0x%X Layout=%s Kind=%s Bind=0x%X Constant=%s",
            source,
            currentCount + 1,
            resource,
            desc.ByteWidth,
            offset,
            LayoutName(layout),
            kind,
            desc.BindFlags,
            (desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER) ? "YES" : "NO");
        KAI_Log("  R0: [%.4f, %.4f, %.4f, %.4f]", normalized._11, normalized._12, normalized._13, normalized._14);
        KAI_Log("  R1: [%.4f, %.4f, %.4f, %.4f]", normalized._21, normalized._22, normalized._23, normalized._24);
        KAI_Log("  R2: [%.4f, %.4f, %.4f, %.4f]", normalized._31, normalized._32, normalized._33, normalized._34);
        KAI_Log("  R3: [%.4f, %.4f, %.4f, %.4f]", normalized._41, normalized._42, normalized._43, normalized._44);
    }
}

// Unrestricted dumper for UpdateSubresource uploads
void DumpBufferSample(const XMFLOAT4X4* matrices, size_t count, UINT byteWidth) {
    int currentDumpIndex = s_UpdateDumpCount.fetch_add(1);
    if (currentDumpIndex < 10) {
        KAI_Log("[VR Mod] === START OF UPDATE SUBRESOURCE DUMP #%d (Size: %u, Matrices: %zu) ===",
            currentDumpIndex + 1, byteWidth, count);

        for (size_t i = 0; i < count; ++i) {
            const XMFLOAT4X4& m = matrices[i];

            bool isZero = (m._11 == 0.0f && m._12 == 0.0f && m._13 == 0.0f && m._14 == 0.0f &&
                m._21 == 0.0f && m._22 == 0.0f && m._23 == 0.0f && m._24 == 0.0f &&
                m._31 == 0.0f && m._32 == 0.0f && m._33 == 0.0f && m._34 == 0.0f &&
                m._41 == 0.0f && m._42 == 0.0f && m._43 == 0.0f && m._44 == 0.0f);

            if (isZero) continue;

            KAI_Log("Matrix [%zu]:", i);
            KAI_Log("  Row 0: [%.4f, %.4f, %.4f, %.4f]", m._11, m._12, m._13, m._14);
            KAI_Log("  Row 1: [%.4f, %.4f, %.4f, %.4f]", m._21, m._22, m._23, m._24);
            KAI_Log("  Row 2: [%.4f, %.4f, %.4f, %.4f]", m._31, m._32, m._33, m._34);
            KAI_Log("  Row 3: [%.4f, %.4f, %.4f, %.4f]", m._41, m._42, m._43, m._44);
        }
        KAI_Log("[VR Mod] === END OF UPDATE SUBRESOURCE DUMP #%d ===", currentDumpIndex + 1);
    }
}

// Unrestricted dumper for Map/Unmap writes (triggered inside hkUnmap)
void DumpMapBufferSample(const XMFLOAT4X4* matrices, size_t count, UINT byteWidth) {
    int currentDumpIndex = s_MapDumpCount.fetch_add(1);
    if (currentDumpIndex < 10) {
        KAI_Log("[VR Mod] === START OF MAP BUFFER DUMP #%d (Size: %u, Matrices: %zu) ===",
            currentDumpIndex + 1, byteWidth, count);

        for (size_t i = 0; i < count; ++i) {
            const XMFLOAT4X4& m = matrices[i];

            bool isZero = (m._11 == 0.0f && m._12 == 0.0f && m._13 == 0.0f && m._14 == 0.0f &&
                m._21 == 0.0f && m._22 == 0.0f && m._23 == 0.0f && m._24 == 0.0f &&
                m._31 == 0.0f && m._32 == 0.0f && m._33 == 0.0f && m._34 == 0.0f &&
                m._41 == 0.0f && m._42 == 0.0f && m._43 == 0.0f && m._44 == 0.0f);

            if (isZero) continue;

            KAI_Log("Matrix [%zu]:", i);
            KAI_Log("  Row 0: [%.4f, %.4f, %.4f, %.4f]", m._11, m._12, m._13, m._14);
            KAI_Log("  Row 1: [%.4f, %.4f, %.4f, %.4f]", m._21, m._22, m._23, m._24);
            KAI_Log("  Row 2: [%.4f, %.4f, %.4f, %.4f]", m._31, m._32, m._33, m._34);
            KAI_Log("  Row 3: [%.4f, %.4f, %.4f, %.4f]", m._41, m._42, m._43, m._44);
        }
        KAI_Log("[VR Mod] === END OF MAP BUFFER DUMP #%d ===", currentDumpIndex + 1);
    }
}

void LogMatchDiagnostic(bool isColumnMajor, UINT byteWidth) {
    int currentCount = s_MatchLogCount.fetch_add(1);
    if (currentCount < 5) {
        KAI_Log("[VR Mod] MATCH SUCCESS - Intercepted View Matrix! Layout: %s, Buffer Size: %u bytes (%d/5)",
            isColumnMajor ? "Column-Major (Transposed)" : "Row-Major", byteWidth, currentCount + 1);
    }
}

// ------------------------------------------------------------------
// Helper: Checks if a 4x4 row-major float matrix is a View Matrix
// ------------------------------------------------------------------
bool IsValidViewMatrix(const XMFLOAT4X4& mat) {
    if (fabsf(mat._14) > 0.001f || fabsf(mat._24) > 0.001f || fabsf(mat._34) > 0.001f || fabsf(mat._44 - 1.0f) > 0.001f) {
        return false;
    }

    XMVECTOR r1 = XMVectorSet(mat._11, mat._12, mat._13, 0.0f);
    XMVECTOR r2 = XMVectorSet(mat._21, mat._22, mat._23, 0.0f);
    XMVECTOR r3 = XMVectorSet(mat._31, mat._32, mat._33, 0.0f);

    float len1 = XMVectorGetX(XMVector3Length(r1));
    float len2 = XMVectorGetX(XMVector3Length(r2));
    float len3 = XMVectorGetX(XMVector3Length(r3));

    if (fabsf(len1 - 1.0f) > 0.05f || fabsf(len2 - 1.0f) > 0.05f || fabsf(len3 - 1.0f) > 0.05f) {
        return false;
    }

    float dot12 = XMVectorGetX(XMVector3Dot(r1, r2));
    float dot13 = XMVectorGetX(XMVector3Dot(r1, r3));
    float dot23 = XMVectorGetX(XMVector3Dot(r2, r3));

    if (fabsf(dot12) > 0.05f || fabsf(dot13) > 0.05f || fabsf(dot23) > 0.05f) {
        return false;
    }

    return true;
}

// ------------------------------------------------------------------
// Modifies matrix tracking elements safely on unaligned memory buffers
// ------------------------------------------------------------------
void ProcessAndModifyMatrix(XMFLOAT4X4& rawMat) {
    XMMATRIX mat = XMLoadFloat4x4(&rawMat);
    XMMATRIX rVR = XMMatrixRotationRollPitchYaw(g_VROrientation.y, g_VROrientation.x, g_VROrientation.z);

    XMVECTOR scale, rotationQuat, translation;
    XMMatrixDecompose(&scale, &rotationQuat, &translation, mat);

    XMMATRIX rotationMatrix = XMMatrixRotationQuaternion(rotationQuat);
    XMMATRIX invRotation = XMMatrixTranspose(rotationMatrix);
    XMVECTOR worldPos = XMVector3TransformCoord(XMVectorScale(translation, -1.0f), invRotation);

    XMVECTOR offsetVec = XMLoadFloat3(&g_VROffset);
    XMVECTOR updatedWorldPos = XMVectorAdd(worldPos, offsetVec);

    XMMATRIX updatedRotation = XMMatrixMultiply(rVR, rotationMatrix);
    XMVECTOR updatedTranslation = XMVector3TransformCoord(updatedWorldPos, updatedRotation);
    updatedTranslation = XMVectorScale(updatedTranslation, -1.0f);

    XMMATRIX modifiedMat = updatedRotation;
    modifiedMat.r[3] = XMVectorSetW(updatedTranslation, 1.0f);

    XMStoreFloat4x4(&rawMat, modifiedMat);
}

// ------------------------------------------------------------------
// Checks, Transposes (if Column-Major), Modifies, and Transposes Back
// ------------------------------------------------------------------
bool EvaluateAndModifyMatrix(XMFLOAT4X4& mat, UINT byteWidth) {
    XMFLOAT4X4 testMat = mat;
    bool isColMajor = false;

    bool isRowMajor = (fabsf(mat._14) < 0.001f && fabsf(mat._24) < 0.001f && fabsf(mat._34) < 0.001f && fabsf(mat._44 - 1.0f) < 0.001f);

    if (!isRowMajor) {
        isColMajor = (fabsf(mat._41) < 0.001f && fabsf(mat._42) < 0.001f && fabsf(mat._43) < 0.001f && fabsf(mat._44 - 1.0f) < 0.001f);
        if (isColMajor) {
            XMMATRIX m = XMLoadFloat4x4(&mat);
            XMMATRIX mTrans = XMMatrixTranspose(m);
            XMStoreFloat4x4(&testMat, mTrans);
        }
        else {
            return false;
        }
    }

    if (!IsValidViewMatrix(testMat)) {
        return false;
    }

    ProcessAndModifyMatrix(testMat);

    if (isColMajor) {
        XMMATRIX mModified = XMLoadFloat4x4(&testMat);
        XMMATRIX mModifiedTrans = XMMatrixTranspose(mModified);
        XMStoreFloat4x4(&mat, mModifiedTrans);
    }
    else {
        mat = testMat;
    }

    LogMatchDiagnostic(isColMajor, byteWidth);
    return true;
}

// ------------------------------------------------------------------
// Detour Functions
// ------------------------------------------------------------------
HRESULT WINAPI hkPresent(IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags) {
    s_PresentFrameCount.fetch_add(1);

    HWND gameWindow = s_GameWindow.load();
    if (!gameWindow && pSwapChain) {
        DXGI_SWAP_CHAIN_DESC swapDesc = {};
        if (SUCCEEDED(pSwapChain->GetDesc(&swapDesc)) && swapDesc.OutputWindow) {
            s_GameWindow.store(swapDesc.OutputWindow);
            gameWindow = swapDesc.OutputWindow;
        }
    }

    const bool isActiveWindow = gameWindow && GetForegroundWindow() == gameWindow;
    const int activeFrame = isActiveWindow ? s_ActivePresentFrameCount.fetch_add(1) + 1 : s_ActivePresentFrameCount.load();

    int currentCount = s_EntryPresentCount.load();
    if (currentCount < 10) {
        if (s_EntryPresentCount.compare_exchange_strong(currentCount, currentCount + 1)) {
            KAI_Log("[VR Mod] hkPresent hit! SwapChain: %p Window=%p Active=%s ActiveFrame=%d (%d/10)",
                pSwapChain,
                gameWindow,
                isActiveWindow ? "YES" : "NO",
                activeFrame,
                currentCount + 1);
        }
    }
    return oPresent(pSwapChain, SyncInterval, Flags);
}

HRESULT WINAPI hkMap(ID3D11DeviceContext* pContext, ID3D11Resource* pResource, UINT Subresource, D3D11_MAP MapType, UINT MapFlags, D3D11_MAPPED_SUBRESOURCE* pMappedResource) {
    HRESULT hr = oMap(pContext, pResource, Subresource, MapType, MapFlags, pMappedResource);

    if (SUCCEEDED(hr) && pResource && pMappedResource && pMappedResource->pData) {
        D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
        pResource->GetType(&dim);

        UINT bufferSize = 0;
        if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
            ID3D11Buffer* pBuffer = (ID3D11Buffer*)pResource;
            D3D11_BUFFER_DESC desc;
            pBuffer->GetDesc(&desc);
            bufferSize = desc.ByteWidth;

            // Register mapped memory using our thread-safe registry
            std::lock_guard<std::mutex> lock(g_MapMutex);
            g_MappedResources[pResource] = *pMappedResource;
        }

        // Unfiltered Map metadata trace
        int currentCount = s_EntryMapCount.load();
        if (currentCount < 10) {
            if (s_EntryMapCount.compare_exchange_strong(currentCount, currentCount + 1)) {
                KAI_Log("[VR Mod] hkMap hit! Context: %p, Resource: %p, Dim: %d, BufferSize: %u (%d/10)",
                    pContext, pResource, (int)dim, bufferSize, currentCount + 1);
            }
        }
    }

    return hr;
}

void WINAPI hkUnmap(ID3D11DeviceContext* pContext, ID3D11Resource* pResource, UINT Subresource) {
    if (pResource) {
        D3D11_MAPPED_SUBRESOURCE mappedData = { 0 };
        bool found = false;

        // Retrieve and unregister mapping safely from global registry
        {
            std::lock_guard<std::mutex> lock(g_MapMutex);
            auto it = g_MappedResources.find(pResource);
            if (it != g_MappedResources.end()) {
                mappedData = it->second;
                g_MappedResources.erase(it);
                found = true;
            }
        }

        D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
        pResource->GetType(&dim);

        UINT bufferSize = 0;
        D3D11_BUFFER_DESC desc = {};
        if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
            ID3D11Buffer* pBuffer = (ID3D11Buffer*)pResource;
            pBuffer->GetDesc(&desc);
            bufferSize = desc.ByteWidth;
        }

        // Unfiltered Unmap metadata trace
        int currentCount = s_EntryUnmapCount.load();
        if (currentCount < 10) {
            if (s_EntryUnmapCount.compare_exchange_strong(currentCount, currentCount + 1)) {
                KAI_Log("[VR Mod] hkUnmap hit! Context: %p, Resource: %p, Dim: %d, BufferSize: %u, FoundInMap: %s (%d/10)",
                    pContext, pResource, (int)dim, bufferSize, found ? "TRUE" : "FALSE", currentCount + 1);
            }
        }

        if (found && mappedData.pData) {
            const bool scanReady = IsScanDelayElapsed();
            if (scanReady) {
                LogBufferDiagnostic("Map", pResource, desc);
                ScanBufferForMatrixCandidates("Map", pResource, mappedData.pData, desc);
                if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
                    InspectLargeMappedBufferUpload((ID3D11Buffer*)pResource, mappedData.pData, desc);
                }
            }

            // Scan and modify mapped matrix inputs up to the 64KB maximum hardware limit
            if (scanReady && kEnableMatrixModification && bufferSize >= 64 && bufferSize <= 65536) {
                XMFLOAT4X4* matrices = reinterpret_cast<XMFLOAT4X4*>(mappedData.pData);
                size_t count = bufferSize / sizeof(XMFLOAT4X4);

                for (size_t i = 0; i < count; ++i) {
                    if (EvaluateAndModifyMatrix(matrices[i], bufferSize)) {
                        break;
                    }
                }
            }
        }
    }

    oUnmap(pContext, pResource, Subresource);
}

void WINAPI hkUpdateSubresource(ID3D11DeviceContext* pContext, ID3D11Resource* pDstResource, UINT DstSubresource, const D3D11_BOX* pDstBox, const void* pSrcData, UINT SrcRowPitch, UINT SrcDepthPitch) {
    int currentCount = s_EntryUpdateCount.load();
    if (currentCount < 10) {
        if (s_EntryUpdateCount.compare_exchange_strong(currentCount, currentCount + 1)) {
            KAI_Log("[VR Mod] hkUpdateSubresource hit! Context: %p, Resource: %p (%d/10)", pContext, pDstResource, currentCount + 1);
        }
    }

    if (!pDstResource || !pSrcData) {
        oUpdateSubresource(pContext, pDstResource, DstSubresource, pDstBox, pSrcData, SrcRowPitch, SrcDepthPitch);
        return;
    }

    D3D11_RESOURCE_DIMENSION dim;
    pDstResource->GetType(&dim);

    if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
        ID3D11Buffer* pBuffer = (ID3D11Buffer*)pDstResource;
        D3D11_BUFFER_DESC desc;
        pBuffer->GetDesc(&desc);

        CacheBufferUpload(pBuffer, pSrcData, desc, pDstBox);
        const bool scanReady = IsScanDelayElapsed();
        if (scanReady) {
            LogBufferDiagnostic("UpdateSubresource", pDstResource, desc);
            if (pDstBox && (desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER)) {
                int boxLogIndex = s_UpdateBoxLogCount.fetch_add(1);
                if (boxLogIndex < kMaxUpdateBoxLogs) {
                    KAI_Log("[VR Mod] UpdateBox[CB] #%d: Resource=%p Size=%u Left=%u Right=%u Top=%u Bottom=%u Front=%u Back=%u",
                        boxLogIndex + 1,
                        pDstResource,
                        desc.ByteWidth,
                        pDstBox->left,
                        pDstBox->right,
                        pDstBox->top,
                        pDstBox->bottom,
                        pDstBox->front,
                        pDstBox->back);
                }
            }
        }

        std::vector<BYTE> cachedUpload;
        const bool haveCachedUpload = TryGetCachedBufferUpload(pBuffer, cachedUpload);
        const void* scanData = (pDstBox && haveCachedUpload && cachedUpload.size() == desc.ByteWidth) ? cachedUpload.data() : pSrcData;
        const char* scanSource = pDstBox ? "UpdateSubresourceCached" : "UpdateSubresource";

        if (scanReady) {
            ScanBufferForMatrixCandidates(scanSource, pDstResource, scanData, desc);
            const uint32_t trackedMask = GetTrackedInterestingMask(pBuffer);
            if (trackedMask != 0) {
                DumpTrackedConstantBufferRegisters(pBuffer, trackedMask, scanData, desc);
            }
        }

        // Scan all constant/structured buffer inputs up to the 64KB DX11 maximum hardware limit
        if (scanReady && kEnableMatrixModification && desc.ByteWidth >= 64 && desc.ByteWidth <= 65536) {
            BYTE* pWritableCopy = new BYTE[desc.ByteWidth];
            memcpy(pWritableCopy, pSrcData, desc.ByteWidth);

            XMFLOAT4X4* matrices = reinterpret_cast<XMFLOAT4X4*>(pWritableCopy);
            size_t count = desc.ByteWidth / sizeof(XMFLOAT4X4);
            bool modified = false;

            for (size_t i = 0; i < count; ++i) {
                if (EvaluateAndModifyMatrix(matrices[i], desc.ByteWidth)) {
                    modified = true;
                    break;
                }
            }

            if (modified) {
                oUpdateSubresource(pContext, pDstResource, DstSubresource, pDstBox, pWritableCopy, SrcRowPitch, SrcDepthPitch);
                delete[] pWritableCopy;
                return;
            }
            delete[] pWritableCopy;
        }
    }

    oUpdateSubresource(pContext, pDstResource, DstSubresource, pDstBox, pSrcData, SrcRowPitch, SrcDepthPitch);
}

HRESULT WINAPI hkCreateBuffer(ID3D11Device* pDevice, const D3D11_BUFFER_DESC* pDesc, const D3D11_SUBRESOURCE_DATA* pInitialData, ID3D11Buffer** ppBuffer) {
    HRESULT hr = oCreateBuffer(pDevice, pDesc, pInitialData, ppBuffer);
    if (SUCCEEDED(hr) && pDesc && ppBuffer && *ppBuffer) {
        LogCreatedConstantBuffer(*ppBuffer, *pDesc, pInitialData);
    }
    return hr;
}

HRESULT WINAPI hkCreateVertexShader(ID3D11Device* pDevice, const void* pShaderBytecode, SIZE_T BytecodeLength, ID3D11ClassLinkage* pClassLinkage, ID3D11VertexShader** ppVertexShader) {
    HRESULT hr = oCreateVertexShader(pDevice, pShaderBytecode, BytecodeLength, pClassLinkage, ppVertexShader);
    if (SUCCEEDED(hr) && ppVertexShader && *ppVertexShader) {
        VertexShaderInfo info = InspectVertexShaderBytecode(pShaderBytecode, BytecodeLength);
        RememberVertexShaderInfo(*ppVertexShader, info);

        int currentCount = s_CreateVertexShaderLogCount.load();
        const bool shouldLog = info.hasCB2 || currentCount < 16;
        if (shouldLog) {
            currentCount = s_CreateVertexShaderLogCount.fetch_add(1);
            if (currentCount < kMaxCreateVertexShaderLogs) {
                KAI_Log("[VR Mod] CreateVS #%d: Shader=%p Hash=0x%016llX Bytecode=%llu Reflected=%s CBuffers=%u Resources=%u HasCB2=%s CB2Name=%s CB2Size=%u",
                    currentCount + 1,
                    *ppVertexShader,
                    static_cast<unsigned long long>(info.bytecodeHash),
                    static_cast<unsigned long long>(BytecodeLength),
                    info.reflected ? "YES" : "NO",
                    info.cbufferCount,
                    info.boundResourceCount,
                    info.hasCB2 ? "YES" : "NO",
                    info.hasCB2 ? info.cb2Name : "None",
                    info.hasCB2 ? info.cb2Size : 0);
            }
        }
    }

    return hr;
}

HRESULT WINAPI hkCreateDeferredContext(ID3D11Device* pDevice, UINT ContextFlags, ID3D11DeviceContext** ppDeferredContext) {
    HRESULT hr = oCreateDeferredContext(pDevice, ContextFlags, ppDeferredContext);
    if (SUCCEEDED(hr) && ppDeferredContext && *ppDeferredContext) {
        int currentCount = s_CreateDeferredContextLogCount.fetch_add(1);
        if (currentCount < kMaxDeferredContextLogs) {
            KAI_Log("[VR Mod] CreateDeferredContext #%d: Context=%p Flags=0x%X",
                currentCount + 1,
                *ppDeferredContext,
                ContextFlags);
        }
        InstallDeferredContextHooks(*ppDeferredContext);
    }
    return hr;
}

void WINAPI hkVSSetShader(ID3D11DeviceContext* pContext, ID3D11VertexShader* pVertexShader, ID3D11ClassInstance* const* ppClassInstances, UINT NumClassInstances) {
    LogVertexShaderBinding("VS", pContext, pVertexShader);
    oVSSetShader(pContext, pVertexShader, ppClassInstances, NumClassInstances);
}

void WINAPI hkVSSetConstantBuffers(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumBuffers, ID3D11Buffer* const* ppConstantBuffers) {
    TrackInterestingConstantBufferBinding("VS", StartSlot, NumBuffers, ppConstantBuffers);
    LogBoundConstantBuffers("VS", ppConstantBuffers, StartSlot, NumBuffers);
    oVSSetConstantBuffers(pContext, StartSlot, NumBuffers, ppConstantBuffers);
}

void WINAPI hkPSSetConstantBuffers(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumBuffers, ID3D11Buffer* const* ppConstantBuffers) {
    TrackInterestingConstantBufferBinding("PS", StartSlot, NumBuffers, ppConstantBuffers);
    LogBoundConstantBuffers("PS", ppConstantBuffers, StartSlot, NumBuffers);
    oPSSetConstantBuffers(pContext, StartSlot, NumBuffers, ppConstantBuffers);
}

void WINAPI hkGSSetConstantBuffers(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumBuffers, ID3D11Buffer* const* ppConstantBuffers) {
    LogBoundConstantBuffers("GS", ppConstantBuffers, StartSlot, NumBuffers);
    oGSSetConstantBuffers(pContext, StartSlot, NumBuffers, ppConstantBuffers);
}

void WINAPI hkHSSetConstantBuffers(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumBuffers, ID3D11Buffer* const* ppConstantBuffers) {
    LogBoundConstantBuffers("HS", ppConstantBuffers, StartSlot, NumBuffers);
    oHSSetConstantBuffers(pContext, StartSlot, NumBuffers, ppConstantBuffers);
}

void WINAPI hkDSSetConstantBuffers(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumBuffers, ID3D11Buffer* const* ppConstantBuffers) {
    LogBoundConstantBuffers("DS", ppConstantBuffers, StartSlot, NumBuffers);
    oDSSetConstantBuffers(pContext, StartSlot, NumBuffers, ppConstantBuffers);
}

void WINAPI hkCSSetConstantBuffers(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumBuffers, ID3D11Buffer* const* ppConstantBuffers) {
    LogBoundConstantBuffers("CS", ppConstantBuffers, StartSlot, NumBuffers);
    oCSSetConstantBuffers(pContext, StartSlot, NumBuffers, ppConstantBuffers);
}

void WINAPI hkVSSetShaderResources(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumViews, ID3D11ShaderResourceView* const* ppShaderResourceViews) {
    LogShaderResourceBuffers("VS", ppShaderResourceViews, StartSlot, NumViews);
    oVSSetShaderResources(pContext, StartSlot, NumViews, ppShaderResourceViews);
}

void WINAPI hkPSSetShaderResources(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumViews, ID3D11ShaderResourceView* const* ppShaderResourceViews) {
    LogShaderResourceBuffers("PS", ppShaderResourceViews, StartSlot, NumViews);
    oPSSetShaderResources(pContext, StartSlot, NumViews, ppShaderResourceViews);
}

void WINAPI hkGSSetShaderResources(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumViews, ID3D11ShaderResourceView* const* ppShaderResourceViews) {
    LogShaderResourceBuffers("GS", ppShaderResourceViews, StartSlot, NumViews);
    oGSSetShaderResources(pContext, StartSlot, NumViews, ppShaderResourceViews);
}

void WINAPI hkHSSetShaderResources(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumViews, ID3D11ShaderResourceView* const* ppShaderResourceViews) {
    LogShaderResourceBuffers("HS", ppShaderResourceViews, StartSlot, NumViews);
    oHSSetShaderResources(pContext, StartSlot, NumViews, ppShaderResourceViews);
}

void WINAPI hkDSSetShaderResources(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumViews, ID3D11ShaderResourceView* const* ppShaderResourceViews) {
    LogShaderResourceBuffers("DS", ppShaderResourceViews, StartSlot, NumViews);
    oDSSetShaderResources(pContext, StartSlot, NumViews, ppShaderResourceViews);
}

void WINAPI hkCSSetShaderResources(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumViews, ID3D11ShaderResourceView* const* ppShaderResourceViews) {
    LogShaderResourceBuffers("CS", ppShaderResourceViews, StartSlot, NumViews);
    oCSSetShaderResources(pContext, StartSlot, NumViews, ppShaderResourceViews);
}

void WINAPI hkCopyResource(ID3D11DeviceContext* pContext, ID3D11Resource* pDstResource, ID3D11Resource* pSrcResource) {
    PropagateCachedBufferCopy(pDstResource, 0, pSrcResource, nullptr, "CopyResource");
    oCopyResource(pContext, pDstResource, pSrcResource);
}

void WINAPI hkCopySubresourceRegion(ID3D11DeviceContext* pContext, ID3D11Resource* pDstResource, UINT DstSubresource, UINT DstX, UINT DstY, UINT DstZ, ID3D11Resource* pSrcResource, UINT SrcSubresource, const D3D11_BOX* pSrcBox) {
    PropagateCachedBufferCopy(pDstResource, DstX, pSrcResource, pSrcBox, "CopySubresourceRegion");
    oCopySubresourceRegion(pContext, pDstResource, DstSubresource, DstX, DstY, DstZ, pSrcResource, SrcSubresource, pSrcBox);
}

void WINAPI hkDeferredUpdateSubresource(ID3D11DeviceContext* pContext, ID3D11Resource* pDstResource, UINT DstSubresource, const D3D11_BOX* pDstBox, const void* pSrcData, UINT SrcRowPitch, UINT SrcDepthPitch) {
    bool armTargetSourceGuard = false;
    uintptr_t targetSourceMatrixAddress = 0;

    if (pDstResource && pSrcData) {
        D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
        pDstResource->GetType(&dim);

        if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
            ID3D11Buffer* pBuffer = (ID3D11Buffer*)pDstResource;
            D3D11_BUFFER_DESC desc = {};
            pBuffer->GetDesc(&desc);

            CacheBufferUpload(pBuffer, pSrcData, desc, pDstBox);
            const bool isTargetLeadFullUpload = IsTargetLeadFullUpload(pBuffer, pSrcData, desc, pDstBox);
            const bool isRejectedVisibleProbeUpload = isTargetLeadFullUpload && IsRejectedVisibleProbeUpload(pBuffer, desc);
            if (isRejectedVisibleProbeUpload && IsScanDelayElapsed()) {
                LogRejectedVisibleProbe(pBuffer, desc);
            }
            const bool shouldTraceTargetSource =
                isTargetLeadFullUpload &&
                (!isRejectedVisibleProbeUpload || kTraceRejectedTargetLeadSourceChain);
            if (shouldTraceTargetSource) {
                targetSourceMatrixAddress = reinterpret_cast<uintptr_t>(pSrcData) + 0x40;
                TemporarilyDisarmTargetSourceGuard(targetSourceMatrixAddress);
                armTargetSourceGuard = true;
            }

            if (IsScanDelayElapsed()) {
                LogBufferDiagnostic("DeferredUpdateSubresource", pDstResource, desc);
                std::vector<BYTE> cachedUpload;
                const bool haveCachedUpload = TryGetCachedBufferUpload(pBuffer, cachedUpload);
                const void* scanData = (pDstBox && haveCachedUpload && cachedUpload.size() == desc.ByteWidth) ? cachedUpload.data() : pSrcData;
                LogTargetLeadUploadSource(pBuffer, pSrcData, desc, pDstBox, SrcRowPitch, SrcDepthPitch);
                LogTargetCameraBufferUpdate(pBuffer, scanData, desc, pDstBox);
                const bool rankedDeferredCB = RecordDeferredConstantBufferCandidateRanking(pBuffer, scanData, desc);
                if (!rankedDeferredCB) {
                    ScanBufferForMatrixCandidates(pDstBox ? "DeferredUpdateSubresourceCached" : "DeferredUpdateSubresource", pDstResource, scanData, desc);
                }
            }

            if (!pDstBox && desc.ByteWidth == 7168 && (desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER) && kEnableTargetLeadWriteProbe) {
                std::vector<BYTE> writableCopy(desc.ByteWidth);
                std::memcpy(writableCopy.data(), pSrcData, desc.ByteWidth);
                if (TryApplyTargetLeadWriteProbe(pBuffer, writableCopy.data(), desc)) {
                    oDeferredUpdateSubresource(pContext, pDstResource, DstSubresource, pDstBox, writableCopy.data(), SrcRowPitch, SrcDepthPitch);
                    if (armTargetSourceGuard) {
                        ArmTargetSourceGuardAfterUpload(targetSourceMatrixAddress);
                    }
                    return;
                }
            }
        }
    }

    oDeferredUpdateSubresource(pContext, pDstResource, DstSubresource, pDstBox, pSrcData, SrcRowPitch, SrcDepthPitch);
    if (armTargetSourceGuard) {
        ArmTargetSourceGuardAfterUpload(targetSourceMatrixAddress);
    }
}

void WINAPI hkDeferredVSSetShader(ID3D11DeviceContext* pContext, ID3D11VertexShader* pVertexShader, ID3D11ClassInstance* const* ppClassInstances, UINT NumClassInstances) {
    RememberDeferredVSShader(pContext, pVertexShader);
    LogVertexShaderBinding("DeferredVS", pContext, pVertexShader);
    oDeferredVSSetShader(pContext, pVertexShader, ppClassInstances, NumClassInstances);
}

void WINAPI hkDeferredVSSetConstantBuffers(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumBuffers, ID3D11Buffer* const* ppConstantBuffers) {
    RememberDeferredVSContextBindings(pContext, StartSlot, NumBuffers, ppConstantBuffers);
    LogBoundConstantBuffers("DeferredVS", ppConstantBuffers, StartSlot, NumBuffers);
    oDeferredVSSetConstantBuffers(pContext, StartSlot, NumBuffers, ppConstantBuffers);
}

void WINAPI hkDeferredPSSetConstantBuffers(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumBuffers, ID3D11Buffer* const* ppConstantBuffers) {
    LogBoundConstantBuffers("DeferredPS", ppConstantBuffers, StartSlot, NumBuffers);
    oDeferredPSSetConstantBuffers(pContext, StartSlot, NumBuffers, ppConstantBuffers);
}

void WINAPI hkDeferredGSSetConstantBuffers(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumBuffers, ID3D11Buffer* const* ppConstantBuffers) {
    LogBoundConstantBuffers("DeferredGS", ppConstantBuffers, StartSlot, NumBuffers);
    oDeferredGSSetConstantBuffers(pContext, StartSlot, NumBuffers, ppConstantBuffers);
}

void WINAPI hkDeferredHSSetConstantBuffers(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumBuffers, ID3D11Buffer* const* ppConstantBuffers) {
    LogBoundConstantBuffers("DeferredHS", ppConstantBuffers, StartSlot, NumBuffers);
    oDeferredHSSetConstantBuffers(pContext, StartSlot, NumBuffers, ppConstantBuffers);
}

void WINAPI hkDeferredDSSetConstantBuffers(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumBuffers, ID3D11Buffer* const* ppConstantBuffers) {
    LogBoundConstantBuffers("DeferredDS", ppConstantBuffers, StartSlot, NumBuffers);
    oDeferredDSSetConstantBuffers(pContext, StartSlot, NumBuffers, ppConstantBuffers);
}

void WINAPI hkDeferredCSSetConstantBuffers(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumBuffers, ID3D11Buffer* const* ppConstantBuffers) {
    LogBoundConstantBuffers("DeferredCS", ppConstantBuffers, StartSlot, NumBuffers);
    oDeferredCSSetConstantBuffers(pContext, StartSlot, NumBuffers, ppConstantBuffers);
}

void WINAPI hkDeferredVSSetShaderResources(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumViews, ID3D11ShaderResourceView* const* ppShaderResourceViews) {
    LogShaderResourceBuffers("DeferredVS", ppShaderResourceViews, StartSlot, NumViews);
    oDeferredVSSetShaderResources(pContext, StartSlot, NumViews, ppShaderResourceViews);
}

void WINAPI hkDeferredPSSetShaderResources(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumViews, ID3D11ShaderResourceView* const* ppShaderResourceViews) {
    LogShaderResourceBuffers("DeferredPS", ppShaderResourceViews, StartSlot, NumViews);
    oDeferredPSSetShaderResources(pContext, StartSlot, NumViews, ppShaderResourceViews);
}

void WINAPI hkDeferredGSSetShaderResources(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumViews, ID3D11ShaderResourceView* const* ppShaderResourceViews) {
    LogShaderResourceBuffers("DeferredGS", ppShaderResourceViews, StartSlot, NumViews);
    oDeferredGSSetShaderResources(pContext, StartSlot, NumViews, ppShaderResourceViews);
}

void WINAPI hkDeferredHSSetShaderResources(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumViews, ID3D11ShaderResourceView* const* ppShaderResourceViews) {
    LogShaderResourceBuffers("DeferredHS", ppShaderResourceViews, StartSlot, NumViews);
    oDeferredHSSetShaderResources(pContext, StartSlot, NumViews, ppShaderResourceViews);
}

void WINAPI hkDeferredDSSetShaderResources(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumViews, ID3D11ShaderResourceView* const* ppShaderResourceViews) {
    LogShaderResourceBuffers("DeferredDS", ppShaderResourceViews, StartSlot, NumViews);
    oDeferredDSSetShaderResources(pContext, StartSlot, NumViews, ppShaderResourceViews);
}

void WINAPI hkDeferredCSSetShaderResources(ID3D11DeviceContext* pContext, UINT StartSlot, UINT NumViews, ID3D11ShaderResourceView* const* ppShaderResourceViews) {
    LogShaderResourceBuffers("DeferredCS", ppShaderResourceViews, StartSlot, NumViews);
    oDeferredCSSetShaderResources(pContext, StartSlot, NumViews, ppShaderResourceViews);
}

void WINAPI hkDeferredCopyResource(ID3D11DeviceContext* pContext, ID3D11Resource* pDstResource, ID3D11Resource* pSrcResource) {
    PropagateCachedBufferCopy(pDstResource, 0, pSrcResource, nullptr, "DeferredCopyResource");
    oDeferredCopyResource(pContext, pDstResource, pSrcResource);
}

void WINAPI hkDeferredCopySubresourceRegion(ID3D11DeviceContext* pContext, ID3D11Resource* pDstResource, UINT DstSubresource, UINT DstX, UINT DstY, UINT DstZ, ID3D11Resource* pSrcResource, UINT SrcSubresource, const D3D11_BOX* pSrcBox) {
    PropagateCachedBufferCopy(pDstResource, DstX, pSrcResource, pSrcBox, "DeferredCopySubresourceRegion");
    oDeferredCopySubresourceRegion(pContext, pDstResource, DstSubresource, DstX, DstY, DstZ, pSrcResource, SrcSubresource, pSrcBox);
}

void LogDeferredDraw(const char* name, ID3D11DeviceContext* context) {
    if (!IsScanDelayElapsed()) {
        return;
    }

    int currentCount = s_DeferredDrawLogCount.fetch_add(1);
    if (currentCount < kMaxDeferredDrawLogs) {
        KAI_Log("[VR Mod] DeferredDraw #%d: Kind=%s Context=%p ActiveFrame=%d",
            currentCount + 1,
            name,
            context,
            s_ActivePresentFrameCount.load());
    }

    int stateCount = s_DeferredDrawStateLogCount.fetch_add(1);
    if (stateCount >= kMaxDeferredDrawStateLogs) {
        return;
    }

    DeferredContextVSState state = {};
    const bool haveState = TryGetDeferredVSState(context, state);
    VertexShaderInfo shaderInfo = {};
    const bool haveShaderInfo = haveState && TryGetVertexShaderInfo(state.shader, shaderInfo);

    ID3D11Buffer* slot2 = haveState ? state.constantBuffers[2] : nullptr;
    D3D11_BUFFER_DESC slot2Desc = {};
    if (slot2) {
        slot2->GetDesc(&slot2Desc);
    }

    KAI_Log("[VR Mod] DeferredDrawState #%d: Kind=%s Context=%p ActiveFrame=%d VSShader=%p ShaderKnown=%s Hash=0x%016llX ShaderHasCB2=%s ShaderCB2Name=%s ShaderCB2Size=%u VSSlot2=%p VSSlot2Size=%u",
        stateCount + 1,
        name,
        context,
        s_ActivePresentFrameCount.load(),
        haveState ? state.shader : nullptr,
        haveShaderInfo ? "YES" : "NO",
        haveShaderInfo ? static_cast<unsigned long long>(shaderInfo.bytecodeHash) : 0ULL,
        (haveShaderInfo && shaderInfo.hasCB2) ? "YES" : "NO",
        (haveShaderInfo && shaderInfo.hasCB2) ? shaderInfo.cb2Name : "None",
        (haveShaderInfo && shaderInfo.hasCB2) ? shaderInfo.cb2Size : 0,
        slot2,
        slot2 ? slot2Desc.ByteWidth : 0);
}

void WINAPI hkDeferredDraw(ID3D11DeviceContext* pContext, UINT VertexCount, UINT StartVertexLocation) {
    LogDeferredDraw("Draw", pContext);
    oDeferredDraw(pContext, VertexCount, StartVertexLocation);
}

void WINAPI hkDeferredDrawIndexed(ID3D11DeviceContext* pContext, UINT IndexCount, UINT StartIndexLocation, INT BaseVertexLocation) {
    LogDeferredDraw("DrawIndexed", pContext);
    oDeferredDrawIndexed(pContext, IndexCount, StartIndexLocation, BaseVertexLocation);
}

void WINAPI hkDeferredDrawInstanced(ID3D11DeviceContext* pContext, UINT VertexCountPerInstance, UINT InstanceCount, UINT StartVertexLocation, UINT StartInstanceLocation) {
    LogDeferredDraw("DrawInstanced", pContext);
    oDeferredDrawInstanced(pContext, VertexCountPerInstance, InstanceCount, StartVertexLocation, StartInstanceLocation);
}

void WINAPI hkDeferredDrawIndexedInstanced(ID3D11DeviceContext* pContext, UINT IndexCountPerInstance, UINT InstanceCount, UINT StartIndexLocation, INT BaseVertexLocation, UINT StartInstanceLocation) {
    LogDeferredDraw("DrawIndexedInstanced", pContext);
    oDeferredDrawIndexedInstanced(pContext, IndexCountPerInstance, InstanceCount, StartIndexLocation, BaseVertexLocation, StartInstanceLocation);
}

void WINAPI hkExecuteCommandList(ID3D11DeviceContext* pContext, ID3D11CommandList* pCommandList, BOOL RestoreContextState) {
    int currentCount = s_ExecuteCommandListLogCount.fetch_add(1);
    if (currentCount < kMaxExecuteCommandListLogs) {
        KAI_Log("[VR Mod] ExecuteCommandList #%d: Context=%p CommandList=%p Restore=%s ActiveFrame=%d",
            currentCount + 1,
            pContext,
            pCommandList,
            RestoreContextState ? "TRUE" : "FALSE",
            s_ActivePresentFrameCount.load());
    }
    oExecuteCommandList(pContext, pCommandList, RestoreContextState);
}

void WINAPI hkDraw(ID3D11DeviceContext* pContext, UINT VertexCount, UINT StartVertexLocation) {
    InspectDrawConstantBuffers(pContext);
    oDraw(pContext, VertexCount, StartVertexLocation);
}

void WINAPI hkDrawIndexed(ID3D11DeviceContext* pContext, UINT IndexCount, UINT StartIndexLocation, INT BaseVertexLocation) {
    InspectDrawConstantBuffers(pContext);
    oDrawIndexed(pContext, IndexCount, StartIndexLocation, BaseVertexLocation);
}

void WINAPI hkDrawInstanced(ID3D11DeviceContext* pContext, UINT VertexCountPerInstance, UINT InstanceCount, UINT StartVertexLocation, UINT StartInstanceLocation) {
    InspectDrawConstantBuffers(pContext);
    oDrawInstanced(pContext, VertexCountPerInstance, InstanceCount, StartVertexLocation, StartInstanceLocation);
}

void WINAPI hkDrawIndexedInstanced(ID3D11DeviceContext* pContext, UINT IndexCountPerInstance, UINT InstanceCount, UINT StartIndexLocation, INT BaseVertexLocation, UINT StartInstanceLocation) {
    InspectDrawConstantBuffers(pContext);
    oDrawIndexedInstanced(pContext, IndexCountPerInstance, InstanceCount, StartIndexLocation, BaseVertexLocation, StartInstanceLocation);
}

// ------------------------------------------------------------------
// Hook Initialization and Removal
// ------------------------------------------------------------------
bool InitializeDX11Hooks() {
    ArmPostInjectionScanDelay();

    WNDCLASSEXA wc = { sizeof(WNDCLASSEXA), CS_CLASSDC, DefWindowProcA, 0L, 0L, GetModuleHandleA(NULL), NULL, NULL, NULL, NULL, "DX11Temp", NULL };
    RegisterClassExA(&wc);
    HWND hwnd = CreateWindowA("DX11Temp", "DX11 Temp Window", WS_OVERLAPPEDWINDOW, 100, 100, 100, 100, NULL, NULL, wc.hInstance, NULL);

    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferCount = 1;
    sd.BufferDesc.Width = 100;
    sd.BufferDesc.Height = 100;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    ID3D11Device* pDevice = nullptr;
    ID3D11DeviceContext* pContext = nullptr;
    IDXGISwapChain* pSwapChain = nullptr;

    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
        D3D11_SDK_VERSION, &sd, &pSwapChain, &pDevice, nullptr, &pContext
    );

    if (FAILED(hr)) {
        DestroyWindow(hwnd);
        UnregisterClassA("DX11Temp", wc.hInstance);
        return false;
    }

    void** pSwapChainVMT = *(void***)pSwapChain;
    void** pDeviceVMT = *(void***)pDevice;
    void** pContextVMT = *(void***)pContext;

    void* pPresentTarget = pSwapChainVMT[8];
    void* pCreateBufferTarget = pDeviceVMT[3];
    void* pCreateVertexShaderTarget = pDeviceVMT[12];
    void* pCreateDeferredContextTarget = pDeviceVMT[27];
    void* pVSSetShaderTarget = pContextVMT[11];
    void* pVSSetConstantBuffersTarget = pContextVMT[7];
    void* pVSSetShaderResourcesTarget = pContextVMT[25];
    void* pPSSetConstantBuffersTarget = pContextVMT[16];
    void* pPSSetShaderResourcesTarget = pContextVMT[8];
    void* pGSSetConstantBuffersTarget = pContextVMT[22];
    void* pGSSetShaderResourcesTarget = pContextVMT[31];
    void* pHSSetConstantBuffersTarget = pContextVMT[62];
    void* pHSSetShaderResourcesTarget = pContextVMT[59];
    void* pDSSetConstantBuffersTarget = pContextVMT[66];
    void* pDSSetShaderResourcesTarget = pContextVMT[63];
    void* pCSSetConstantBuffersTarget = pContextVMT[71];
    void* pCSSetShaderResourcesTarget = pContextVMT[67];
    void* pDrawIndexedTarget = pContextVMT[12];
    void* pDrawTarget = pContextVMT[13];
    void* pDrawIndexedInstancedTarget = pContextVMT[20];
    void* pDrawInstancedTarget = pContextVMT[21];
    void* pCopySubresourceRegionTarget = pContextVMT[46];
    void* pCopyResourceTarget = pContextVMT[47];
    void* pMapTarget = pContextVMT[14];
    void* pUnmapTarget = pContextVMT[15];
    void* pUpdateSubresourceTarget = pContextVMT[48];
    void* pExecuteCommandListTarget = pContextVMT[58];
    const uintptr_t moduleBase = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
    void* pParentSubmitTarget = moduleBase ? reinterpret_cast<void*>(moduleBase + 0x21A810) : nullptr;
    void* pParentSubmitProducerTarget = moduleBase ? reinterpret_cast<void*>(moduleBase + 0x21F100) : nullptr;
    void* pParentSubmitProducerSibling21F900Target = moduleBase ? reinterpret_cast<void*>(moduleBase + 0x21F900) : nullptr;
    void* pParentSubmitProducerSibling220CF0Target = moduleBase ? reinterpret_cast<void*>(moduleBase + 0x220CF0) : nullptr;
    void* pParentSubmitProducerSibling2212A0Target = moduleBase ? reinterpret_cast<void*>(moduleBase + 0x2212A0) : nullptr;
    void* pParentSubmitProducerSibling21F7C0Target = moduleBase ? reinterpret_cast<void*>(moduleBase + 0x21F7C0) : nullptr;
    void* pCopyToUploadTarget = moduleBase ? reinterpret_cast<void*>(moduleBase + 0x5442F0) : nullptr;

    KAI_Log("[VR Mod] Resolved Target Pointers: Present=%p, CreateBuffer=%p, CreateVertexShader=%p, CreateDeferredContext=%p, Map=%p, UpdateSubresource=%p, ExecuteCommandList=%p",
        pPresentTarget,
        pCreateBufferTarget,
        pCreateVertexShaderTarget,
        pCreateDeferredContextTarget,
        pMapTarget,
        pUpdateSubresourceTarget,
        pExecuteCommandListTarget);
    KAI_Log("[VR Mod] Resolved Shader Bind Pointers: VSSetShader=%p",
        pVSSetShaderTarget);
    KAI_Log("[VR Mod] Resolved CB Bind Pointers: VS=%p, PS=%p, GS=%p, HS=%p, DS=%p, CS=%p",
        pVSSetConstantBuffersTarget,
        pPSSetConstantBuffersTarget,
        pGSSetConstantBuffersTarget,
        pHSSetConstantBuffersTarget,
        pDSSetConstantBuffersTarget,
        pCSSetConstantBuffersTarget);
    KAI_Log("[VR Mod] Resolved SRV/Copy Pointers: VS_SRV=%p, PS_SRV=%p, GS_SRV=%p, HS_SRV=%p, DS_SRV=%p, CS_SRV=%p, CopySubresourceRegion=%p, CopyResource=%p",
        pVSSetShaderResourcesTarget,
        pPSSetShaderResourcesTarget,
        pGSSetShaderResourcesTarget,
        pHSSetShaderResourcesTarget,
        pDSSetShaderResourcesTarget,
        pCSSetShaderResourcesTarget,
        pCopySubresourceRegionTarget,
        pCopyResourceTarget);
    KAI_Log("[VR Mod] Resolved Draw Pointers: DrawIndexed=%p, Draw=%p, DrawIndexedInstanced=%p, DrawInstanced=%p",
        pDrawIndexedTarget,
        pDrawTarget,
        pDrawIndexedInstancedTarget,
        pDrawInstancedTarget);
    KAI_Log("[VR Mod] Resolved Parent Submit Pointer: ParentSubmit=%p Offset=0x21A810",
        pParentSubmitTarget);
    KAI_Log("[VR Mod] Resolved Parent Submit Producer Pointer: ParentSubmitProducer=%p Offset=0x21F100",
        pParentSubmitProducerTarget);
    KAI_Log("[VR Mod] Resolved Parent Submit Sibling Producer Pointers: Sibling21F900=%p, Sibling220CF0=%p, Sibling2212A0=%p, Sibling21F7C0=%p",
        pParentSubmitProducerSibling21F900Target,
        pParentSubmitProducerSibling220CF0Target,
        pParentSubmitProducerSibling2212A0Target,
        pParentSubmitProducerSibling21F7C0Target);
    KAI_Log("[VR Mod] Resolved Copy-To-Upload Pointer: CopyToUpload=%p Offset=0x5442F0 FilterReturnOffset=0x2B56DA",
        pCopyToUploadTarget);

    if (MH_CreateHook(pPresentTarget, (LPVOID)&hkPresent, (LPVOID*)&oPresent) != MH_OK ||
        MH_CreateHook(pCreateBufferTarget, (LPVOID)&hkCreateBuffer, (LPVOID*)&oCreateBuffer) != MH_OK ||
        MH_CreateHook(pCreateVertexShaderTarget, (LPVOID)&hkCreateVertexShader, (LPVOID*)&oCreateVertexShader) != MH_OK ||
        MH_CreateHook(pCreateDeferredContextTarget, (LPVOID)&hkCreateDeferredContext, (LPVOID*)&oCreateDeferredContext) != MH_OK ||
        MH_CreateHook(pVSSetShaderTarget, (LPVOID)&hkVSSetShader, (LPVOID*)&oVSSetShader) != MH_OK ||
        MH_CreateHook(pDrawIndexedTarget, (LPVOID)&hkDrawIndexed, (LPVOID*)&oDrawIndexed) != MH_OK ||
        MH_CreateHook(pDrawTarget, (LPVOID)&hkDraw, (LPVOID*)&oDraw) != MH_OK ||
        MH_CreateHook(pDrawIndexedInstancedTarget, (LPVOID)&hkDrawIndexedInstanced, (LPVOID*)&oDrawIndexedInstanced) != MH_OK ||
        MH_CreateHook(pDrawInstancedTarget, (LPVOID)&hkDrawInstanced, (LPVOID*)&oDrawInstanced) != MH_OK ||
        MH_CreateHook(pVSSetConstantBuffersTarget, (LPVOID)&hkVSSetConstantBuffers, (LPVOID*)&oVSSetConstantBuffers) != MH_OK ||
        MH_CreateHook(pPSSetConstantBuffersTarget, (LPVOID)&hkPSSetConstantBuffers, (LPVOID*)&oPSSetConstantBuffers) != MH_OK ||
        MH_CreateHook(pGSSetConstantBuffersTarget, (LPVOID)&hkGSSetConstantBuffers, (LPVOID*)&oGSSetConstantBuffers) != MH_OK ||
        MH_CreateHook(pHSSetConstantBuffersTarget, (LPVOID)&hkHSSetConstantBuffers, (LPVOID*)&oHSSetConstantBuffers) != MH_OK ||
        MH_CreateHook(pDSSetConstantBuffersTarget, (LPVOID)&hkDSSetConstantBuffers, (LPVOID*)&oDSSetConstantBuffers) != MH_OK ||
        MH_CreateHook(pCSSetConstantBuffersTarget, (LPVOID)&hkCSSetConstantBuffers, (LPVOID*)&oCSSetConstantBuffers) != MH_OK ||
        MH_CreateHook(pVSSetShaderResourcesTarget, (LPVOID)&hkVSSetShaderResources, (LPVOID*)&oVSSetShaderResources) != MH_OK ||
        MH_CreateHook(pPSSetShaderResourcesTarget, (LPVOID)&hkPSSetShaderResources, (LPVOID*)&oPSSetShaderResources) != MH_OK ||
        MH_CreateHook(pGSSetShaderResourcesTarget, (LPVOID)&hkGSSetShaderResources, (LPVOID*)&oGSSetShaderResources) != MH_OK ||
        MH_CreateHook(pHSSetShaderResourcesTarget, (LPVOID)&hkHSSetShaderResources, (LPVOID*)&oHSSetShaderResources) != MH_OK ||
        MH_CreateHook(pDSSetShaderResourcesTarget, (LPVOID)&hkDSSetShaderResources, (LPVOID*)&oDSSetShaderResources) != MH_OK ||
        MH_CreateHook(pCSSetShaderResourcesTarget, (LPVOID)&hkCSSetShaderResources, (LPVOID*)&oCSSetShaderResources) != MH_OK ||
        MH_CreateHook(pCopySubresourceRegionTarget, (LPVOID)&hkCopySubresourceRegion, (LPVOID*)&oCopySubresourceRegion) != MH_OK ||
        MH_CreateHook(pCopyResourceTarget, (LPVOID)&hkCopyResource, (LPVOID*)&oCopyResource) != MH_OK ||
        MH_CreateHook(pMapTarget, (LPVOID)&hkMap, (LPVOID*)&oMap) != MH_OK ||
        MH_CreateHook(pUnmapTarget, (LPVOID)&hkUnmap, (LPVOID*)&oUnmap) != MH_OK ||
        MH_CreateHook(pUpdateSubresourceTarget, (LPVOID)&hkUpdateSubresource, (LPVOID*)&oUpdateSubresource) != MH_OK ||
        MH_CreateHook(pExecuteCommandListTarget, (LPVOID)&hkExecuteCommandList, (LPVOID*)&oExecuteCommandList) != MH_OK)
    {
        KAI_Log("[VR Mod] Failed to configure hook callbacks with MinHook.");
        pSwapChain->Release();
        pContext->Release();
        pDevice->Release();
        DestroyWindow(hwnd);
        UnregisterClassA("DX11Temp", wc.hInstance);
        return false;
    }

    if (kEnableParentSubmitHook && pParentSubmitTarget) {
        const MH_STATUS parentSubmitStatus = MH_CreateHook(pParentSubmitTarget, (LPVOID)&hkParentSubmit, (LPVOID*)&oParentSubmit);
        if (parentSubmitStatus == MH_OK || parentSubmitStatus == MH_ERROR_ALREADY_CREATED) {
            KAI_Log("[VR Mod] ParentSubmitHook configured: Target=%p Status=%d",
                pParentSubmitTarget,
                static_cast<int>(parentSubmitStatus));
        }
        else {
            KAI_Log("[VR Mod] ParentSubmitHook failed: Target=%p Status=%d",
                pParentSubmitTarget,
                static_cast<int>(parentSubmitStatus));
        }
    }

    if (kEnableParentSubmitProducerHook && pParentSubmitProducerTarget) {
        const MH_STATUS parentSubmitProducerStatus = MH_CreateHook(pParentSubmitProducerTarget, (LPVOID)&hkParentSubmitProducer, (LPVOID*)&oParentSubmitProducer);
        if (parentSubmitProducerStatus == MH_OK || parentSubmitProducerStatus == MH_ERROR_ALREADY_CREATED) {
            KAI_Log("[VR Mod] ParentSubmitProducerHook configured: Target=%p Status=%d",
                pParentSubmitProducerTarget,
                static_cast<int>(parentSubmitProducerStatus));
        }
        else {
            KAI_Log("[VR Mod] ParentSubmitProducerHook failed: Target=%p Status=%d",
                pParentSubmitProducerTarget,
                static_cast<int>(parentSubmitProducerStatus));
        }
    }

    if (kEnableParentSubmitSiblingProducerHooks) {
        if (pParentSubmitProducerSibling21F900Target) {
            const MH_STATUS status = MH_CreateHook(pParentSubmitProducerSibling21F900Target, (LPVOID)&hkParentSubmitProducerSibling21F900, (LPVOID*)&oParentSubmitProducerSibling21F900);
            KAI_Log("[VR Mod] ParentSubmitSiblingProducerHook[Sibling21F900] %s: Target=%p Status=%d",
                (status == MH_OK || status == MH_ERROR_ALREADY_CREATED) ? "configured" : "failed",
                pParentSubmitProducerSibling21F900Target,
                static_cast<int>(status));
        }

        if (pParentSubmitProducerSibling220CF0Target) {
            const MH_STATUS status = MH_CreateHook(pParentSubmitProducerSibling220CF0Target, (LPVOID)&hkParentSubmitProducerSibling220CF0, (LPVOID*)&oParentSubmitProducerSibling220CF0);
            KAI_Log("[VR Mod] ParentSubmitSiblingProducerHook[Sibling220CF0] %s: Target=%p Status=%d",
                (status == MH_OK || status == MH_ERROR_ALREADY_CREATED) ? "configured" : "failed",
                pParentSubmitProducerSibling220CF0Target,
                static_cast<int>(status));
        }

        if (pParentSubmitProducerSibling2212A0Target) {
            const MH_STATUS status = MH_CreateHook(pParentSubmitProducerSibling2212A0Target, (LPVOID)&hkParentSubmitProducerSibling2212A0, (LPVOID*)&oParentSubmitProducerSibling2212A0);
            KAI_Log("[VR Mod] ParentSubmitSiblingProducerHook[Sibling2212A0] %s: Target=%p Status=%d",
                (status == MH_OK || status == MH_ERROR_ALREADY_CREATED) ? "configured" : "failed",
                pParentSubmitProducerSibling2212A0Target,
                static_cast<int>(status));
        }

        if (pParentSubmitProducerSibling21F7C0Target) {
            const MH_STATUS status = MH_CreateHook(pParentSubmitProducerSibling21F7C0Target, (LPVOID)&hkParentSubmitProducerSibling21F7C0, (LPVOID*)&oParentSubmitProducerSibling21F7C0);
            KAI_Log("[VR Mod] ParentSubmitSiblingProducerHook[Sibling21F7C0] %s: Target=%p Status=%d",
                (status == MH_OK || status == MH_ERROR_ALREADY_CREATED) ? "configured" : "failed",
                pParentSubmitProducerSibling21F7C0Target,
                static_cast<int>(status));
        }
    }

    if (kEnableCopyToUploadDirectHook && pCopyToUploadTarget) {
        const MH_STATUS status = MH_CreateHook(pCopyToUploadTarget, (LPVOID)&hkCopyToUploadDirect, (LPVOID*)&oCopyToUpload);
        KAI_Log("[VR Mod] CopyToUploadDirectHook %s: Target=%p Status=%d FilterReturnOffset=0x2B56DA",
            (status == MH_OK || status == MH_ERROR_ALREADY_CREATED) ? "configured" : "failed",
            pCopyToUploadTarget,
            static_cast<int>(status));
    }

    MH_EnableHook(MH_ALL_HOOKS);

    ID3D11DeviceContext* pProbeDeferredContext = nullptr;
    if (oCreateDeferredContext &&
        SUCCEEDED(oCreateDeferredContext(pDevice, 0, &pProbeDeferredContext)) &&
        pProbeDeferredContext) {
        KAI_Log("[VR Mod] ProbeDeferredContext: Context=%p. Installing deferred-context vtable hooks for pre-existing command-list paths.",
            pProbeDeferredContext);
        InstallDeferredContextHooks(pProbeDeferredContext);
        pProbeDeferredContext->Release();
    }
    else {
        KAI_Log("[VR Mod] ProbeDeferredContext unavailable. Deferred hooks will rely on runtime CreateDeferredContext calls.");
    }

    pSwapChain->Release();
    pContext->Release();
    pDevice->Release();
    DestroyWindow(hwnd);
    UnregisterClassA("DX11Temp", wc.hInstance);

    KAI_Log("[VR Mod] DX11 functions hooked successfully.");
    LogKnownCameraWriterDisassembly();
    return true;
}

void CleanupDX11Hooks() {
    {
        std::lock_guard<std::mutex> lock(g_TargetSourceGuardMutex);
        if (g_TargetSourceGuardPage && g_TargetSourceGuardProtect) {
            DWORD oldProtect = 0;
            VirtualProtect(
                reinterpret_cast<void*>(g_TargetSourceGuardPage),
                g_TargetSourceGuardPageSize,
                g_TargetSourceGuardProtect,
                &oldProtect);
        }
        g_TargetSourceGuardArmed = false;
        if (g_TargetUpstreamGuardPage && g_TargetUpstreamGuardProtect) {
            DWORD oldProtect = 0;
            VirtualProtect(
                reinterpret_cast<void*>(g_TargetUpstreamGuardPage),
                g_TargetUpstreamGuardPageSize,
                g_TargetUpstreamGuardProtect,
                &oldProtect);
        }
        g_TargetUpstreamGuardArmed = false;
        g_TargetUpstreamPendingMatrix = 0;
        g_TargetUpstreamPendingBase = 0;
        g_TargetUpstreamPendingCopyRip = 0;
        if (g_TargetSourceVehHandle) {
            RemoveVectoredExceptionHandler(g_TargetSourceVehHandle);
            g_TargetSourceVehHandle = nullptr;
        }
    }
    MH_DisableHook(MH_ALL_HOOKS);
}
