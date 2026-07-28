#include "DX11Hooks.h"
#include "MinHook.h"
#include "DebugLog.h"
#include <capstone/capstone.h>
#include <mutex>
#include <cstring>
#include <cmath>

#pragma comment(lib, "capstone.lib")

// ------------------------------------------------------------------
// Global Tracking & Hook Management Variables
// ------------------------------------------------------------------
DirectX::XMFLOAT3 g_VROffset = { 0.0f, 0.0f, 0.0f };
DirectX::XMFLOAT3 g_VROrientation = { 0.0f, 0.0f, 0.0f };

std::unordered_map<ID3D11Resource*, D3D11_MAPPED_SUBRESOURCE> g_MappedResources;
std::mutex g_MapMutex;

Present_t oPresent = nullptr;
Map_t oMap = nullptr;
Unmap_t oUnmap = nullptr;
UpdateSubresource_t oUpdateSubresource = nullptr;
UpdateSubresource_t oDeferredUpdateSubresource = nullptr;
CreateBuffer_t oCreateBuffer = nullptr;
CreateVertexShader_t oCreateVertexShader = nullptr;
CreateDeferredContext_t oCreateDeferredContext = nullptr;

// ------------------------------------------------------------------
// VEH Page Guard Configuration
// ------------------------------------------------------------------
PVOID g_VehHandle = nullptr;
uintptr_t g_TargetGuardPage = 0;
size_t g_TargetGuardPageSize = 4096;
DWORD g_TargetGuardProtect = 0;
uintptr_t g_TargetGuardAddress = 0;
bool g_GuardArmed = false;
std::mutex g_GuardMutex;

LONG CALLBACK TargetSourceGuardVeh(PEXCEPTION_POINTERS exceptionInfo);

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

void CameraScanner::ProcessMatrix(uintptr_t resourceAddress, UINT offset, const DirectX::XMFLOAT4X4& currentMatrix, const DirectX::XMFLOAT3& translation, bool isColMajor, uintptr_t cpuAddress) {
    std::lock_guard<std::mutex> lock(m_mutex);
    uint64_t key = (static_cast<uint64_t>(resourceAddress) << 32) | offset;

    if (m_state == ScanState::CAPTURE_BASELINE) {
        if (m_candidates.find(key) == m_candidates.end()) {
            ScannerCandidate candidate;
            candidate.baselineMatrix = currentMatrix;

            candidate.baselineTranslation[0] = translation.x;
            candidate.baselineTranslation[1] = translation.y;
            candidate.baselineTranslation[2] = translation.z;

            candidate.currentTranslation[0] = translation.x;
            candidate.currentTranslation[1] = translation.y;
            candidate.currentTranslation[2] = translation.z;

            candidate.lastCpuAddress = cpuAddress;
            candidate.isColumnMajor = isColMajor;
            candidate.isActive = true;
            m_candidates[key] = candidate;
        }
    }
    else if (m_state == ScanState::IDLE || m_state == ScanState::FILTER_MOVEMENT) {
        auto it = m_candidates.find(key);
        if (it != m_candidates.end() && it->second.isActive) {
            it->second.currentTranslation[0] = translation.x;
            it->second.currentTranslation[1] = translation.y;
            it->second.currentTranslation[2] = translation.z;
            it->second.lastCpuAddress = cpuAddress; // Keep track of the freshest CPU address
        }
    }
}

void CameraScanner::FilterCandidates(int movementAxis, float expectedDirection) {
    std::lock_guard<std::mutex> lock(m_mutex);
    int survived = 0;
    int eliminated = 0;

    for (auto& pair : m_candidates) {
        if (!pair.second.isActive) continue;

        float delta = pair.second.currentTranslation[movementAxis] - pair.second.baselineTranslation[movementAxis];

        if ((expectedDirection > 0 && delta < 0.01f) ||
            (expectedDirection < 0 && delta > -0.01f) ||
            fabsf(delta) > 50.0f) {

            pair.second.isActive = false;
            eliminated++;
        }
        else {
            survived++;
            pair.second.baselineTranslation[0] = pair.second.currentTranslation[0];
            pair.second.baselineTranslation[1] = pair.second.currentTranslation[1];
            pair.second.baselineTranslation[2] = pair.second.currentTranslation[2];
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
            KAI_Log("[Scanner] Survivor -> Buffer: %p, Offset: 0x%X | Last CPU Addr: %p | Layout: %s",
                reinterpret_cast<void*>(buffer), offset,
                reinterpret_cast<void*>(pair.second.lastCpuAddress),
                pair.second.isColumnMajor ? "Column-Major" : "Row-Major");
        }
    }
    KAI_Log("[Scanner] ------------------------------");
}

void CameraScanner::DumpAllActiveCandidates() {
    std::lock_guard<std::mutex> lock(m_mutex);
    KAI_Log("[Scanner] --- ALL ACTIVE BASELINES ---");
    for (const auto& pair : m_candidates) {
        if (pair.second.isActive) {
            uintptr_t buffer = pair.first >> 32;
            UINT offset = pair.first & 0xFFFFFFFF;
            KAI_Log("[Scanner] Buffer: %p, Offset: 0x%X | Layout: %s | LivePos: [%.4f, %.4f, %.4f]",
                reinterpret_cast<void*>(buffer), offset,
                pair.second.isColumnMajor ? "Column-Major" : "Row-Major",
                pair.second.currentTranslation[0],
                pair.second.currentTranslation[1],
                pair.second.currentTranslation[2]);
        }
    }
    KAI_Log("[Scanner] ------------------------------");
}

int CameraScanner::GetActiveCandidateCount() {
    std::lock_guard<std::mutex> lock(m_mutex);
    int count = 0;
    for (const auto& pair : m_candidates) {
        if (pair.second.isActive) count++;
    }
    return count;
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

uintptr_t CameraScanner::GetBestCandidateCpuAddress() {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& pair : m_candidates) {
        if (pair.second.isActive) {
            return pair.second.lastCpuAddress;
        }
    }
    return 0;
}

// ------------------------------------------------------------------
// Mathematical View Matrix Validation
// ------------------------------------------------------------------
bool IsValidViewMatrix(const DirectX::XMFLOAT4X4& mat) {
    DirectX::XMVECTOR r1 = DirectX::XMVectorSet(mat._11, mat._12, mat._13, 0.0f);
    DirectX::XMVECTOR r2 = DirectX::XMVectorSet(mat._21, mat._22, mat._23, 0.0f);
    DirectX::XMVECTOR r3 = DirectX::XMVectorSet(mat._31, mat._32, mat._33, 0.0f);

    float len1 = DirectX::XMVectorGetX(DirectX::XMVector3Length(r1));
    float len2 = DirectX::XMVectorGetX(DirectX::XMVector3Length(r2));
    float len3 = DirectX::XMVectorGetX(DirectX::XMVector3Length(r3));

    if (fabsf(len1 - 1.0f) > 0.1f || fabsf(len2 - 1.0f) > 0.1f || fabsf(len3 - 1.0f) > 0.1f) {
        return false;
    }

    float dot12 = DirectX::XMVectorGetX(DirectX::XMVector3Dot(r1, r2));
    float dot13 = DirectX::XMVectorGetX(DirectX::XMVector3Dot(r1, r3));
    float dot23 = DirectX::XMVectorGetX(DirectX::XMVector3Dot(r2, r3));

    if (fabsf(dot12) > 0.1f || fabsf(dot13) > 0.1f || fabsf(dot23) > 0.1f) {
        return false;
    }

    return true;
}

bool TryClassifyMatrix(const DirectX::XMFLOAT4X4& raw, bool& isColMajor, DirectX::XMFLOAT3& translation) {
    bool holdsRowMajorSignature = (fabsf(raw._14) < 0.005f && fabsf(raw._24) < 0.005f && fabsf(raw._34) < 0.005f && fabsf(raw._44 - 1.0f) < 0.005f);
    if (holdsRowMajorSignature && IsValidViewMatrix(raw)) {
        isColMajor = false;
        translation = DirectX::XMFLOAT3(raw._41, raw._42, raw._43);
        return true;
    }

    bool holdsColMajorSignature = (fabsf(raw._41) < 0.005f && fabsf(raw._42) < 0.005f && fabsf(raw._43) < 0.005f && fabsf(raw._44 - 1.0f) < 0.005f);
    if (holdsColMajorSignature) {
        DirectX::XMFLOAT4X4 transposed;
        DirectX::XMMATRIX m = DirectX::XMLoadFloat4x4(&raw);
        DirectX::XMStoreFloat4x4(&transposed, DirectX::XMMatrixTranspose(m));

        if (IsValidViewMatrix(transposed)) {
            isColMajor = true;
            translation = DirectX::XMFLOAT3(raw._14, raw._24, raw._34);
            return true;
        }
    }
    return false;
}

void ScanBufferForMatrixCandidates(ID3D11Resource* resource, const void* data, const D3D11_BUFFER_DESC& desc) {
    if (!data || desc.ByteWidth < sizeof(DirectX::XMFLOAT4X4)) return;
    const BYTE* bytes = reinterpret_cast<const BYTE*>(data);
    const UINT stride = 16;

    for (UINT offset = 0; offset + sizeof(DirectX::XMFLOAT4X4) <= desc.ByteWidth; offset += stride) {
        DirectX::XMFLOAT4X4 raw;
        std::memcpy(&raw, bytes + offset, sizeof(raw));

        bool isColMajor = false;
        DirectX::XMFLOAT3 translation = { 0.0f, 0.0f, 0.0f };
        if (!TryClassifyMatrix(raw, isColMajor, translation)) {
            continue;
        }
        uintptr_t cpuAddress = reinterpret_cast<uintptr_t>(bytes) + offset;
        CameraScanner::Get().ProcessMatrix(reinterpret_cast<uintptr_t>(resource), offset, raw, translation, isColMajor, cpuAddress);
    }
}

// ------------------------------------------------------------------
// Capstone Disassembly Engine
// ------------------------------------------------------------------
void DisassembleCaller(uintptr_t rip, const char* label) {
    if (!rip) return;

    KAI_Log("[Disasm] Triggered trace at Instruction Pointer: %p (%s)", reinterpret_cast<void*>(rip), label);

    csh capstoneHandle = 0;
    if (cs_open(CS_ARCH_X86, CS_MODE_64, &capstoneHandle) != CS_ERR_OK) {
        KAI_Log("[Disasm] Error: Failed to open Capstone disassembler.");
        return;
    }

    cs_option(capstoneHandle, CS_OPT_DETAIL, CS_OPT_OFF);

    // Grab 64 bytes of program instruction cache surrounding the faulting IP (offset back by 32 bytes)
    uintptr_t startAddress = rip >= 32 ? rip - 32 : rip;
    BYTE codeBytes[64] = { 0 };
    SIZE_T bytesRead = 0;

    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(startAddress), codeBytes, 64, &bytesRead) || bytesRead == 0) {
        KAI_Log("[Disasm] Error: Unable to read memory region surrounding fault.");
        cs_close(&capstoneHandle);
        return;
    }

    cs_insn* insn = nullptr;
    size_t count = cs_disasm(capstoneHandle, codeBytes, bytesRead, startAddress, 0, &insn);
    if (count > 0) {
        for (size_t i = 0; i < count; i++) {
            const char* marker = (insn[i].address == rip) ? "==> " : "    ";
            KAI_Log("[Disasm] %s%p: %s %s", marker, reinterpret_cast<void*>(insn[i].address), insn[i].mnemonic, insn[i].op_str);
        }
        cs_free(insn, count);
    }
    else {
        KAI_Log("[Disasm] Error: Assembly compilation decode failed.");
    }
    cs_close(&capstoneHandle);
}

// ------------------------------------------------------------------
// VEH Exception Trap Engine (PAGE_GUARD)
// ------------------------------------------------------------------
LONG CALLBACK TargetSourceGuardVeh(PEXCEPTION_POINTERS exceptionInfo) {
    if (!exceptionInfo || !exceptionInfo->ExceptionRecord || !exceptionInfo->ContextRecord) {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    const DWORD code = exceptionInfo->ExceptionRecord->ExceptionCode;

    // SINGLE_STEP is triggered immediately on the next assembly step after our faulting write.
    // We use this step to safely re-apply PAGE_GUARD so the tracking doesn't turn off.
    if (code == STATUS_SINGLE_STEP) {
        std::lock_guard<std::mutex> lock(g_GuardMutex);
        if (g_TargetGuardPage && !g_GuardArmed) {
            DWORD oldProtect = 0;
            VirtualProtect(reinterpret_cast<LPVOID>(g_TargetGuardPage), g_TargetGuardPageSize, g_TargetGuardProtect | PAGE_GUARD, &oldProtect);
            g_GuardArmed = true;
        }
        return EXCEPTION_CONTINUE_EXECUTION;
    }

    if (code != STATUS_GUARD_PAGE_VIOLATION) {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    const uintptr_t faultAddress = exceptionInfo->ExceptionRecord->NumberParameters > 1
        ? static_cast<uintptr_t>(exceptionInfo->ExceptionRecord->ExceptionInformation[1])
        : 0;

    const ULONG_PTR accessType = exceptionInfo->ExceptionRecord->NumberParameters > 0
        ? exceptionInfo->ExceptionRecord->ExceptionInformation[0]
        : 0; // 0 = read, 1 = write

    bool isTargetPage = false;
    {
        std::lock_guard<std::mutex> lock(g_GuardMutex);
        if (g_TargetGuardPage && (faultAddress >= g_TargetGuardPage && faultAddress < g_TargetGuardPage + g_TargetGuardPageSize)) {
            isTargetPage = true;
            g_GuardArmed = false; // Disarmed by OS to allow execution
        }
    }

    if (isTargetPage) {
        const uintptr_t rip = exceptionInfo->ContextRecord->Rip;
        KAI_Log("[VEH] Hit Camera Matrix! Address=%p | TargetRef=%p | Access=%s",
            reinterpret_cast<void*>(faultAddress),
            reinterpret_cast<void*>(g_TargetGuardAddress),
            accessType == 1 ? "WRITE" : "READ");

        // Log Capstone disasm of caller instruction
        DisassembleCaller(rip, "Camera Update Caller");

        // Single-step the CPU to re-arm the guard page immediately after this instruction runs
        exceptionInfo->ContextRecord->EFlags |= 0x100;
        return EXCEPTION_CONTINUE_EXECUTION;
    }

    return EXCEPTION_CONTINUE_SEARCH;
}

bool ArmGuardOnAddress(uintptr_t address) {
    std::lock_guard<std::mutex> lock(g_GuardMutex);

    if (g_VehHandle == nullptr) {
        g_VehHandle = AddVectoredExceptionHandler(1, TargetSourceGuardVeh);
        if (!g_VehHandle) {
            KAI_Log("[VEH] Error: Failed to add exception handler.");
            return false;
        }
    }

    MEMORY_BASIC_INFORMATION mbi = { 0 };
    if (!VirtualQuery(reinterpret_cast<void*>(address), &mbi, sizeof(mbi))) {
        KAI_Log("[VEH] Error: VirtualQuery failed on candidate pointer %p", reinterpret_cast<void*>(address));
        return false;
    }

    g_TargetGuardPage = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
    g_TargetGuardPageSize = mbi.RegionSize;
    g_TargetGuardProtect = mbi.Protect & ~PAGE_GUARD;
    g_TargetGuardAddress = address;

    DWORD oldProtect = 0;
    if (!VirtualProtect(mbi.BaseAddress, mbi.RegionSize, g_TargetGuardProtect | PAGE_GUARD, &oldProtect)) {
        KAI_Log("[VEH] Error: Failed to lock page memory protection at %p", mbi.BaseAddress);
        return false;
    }

    g_GuardArmed = true;
    KAI_Log("[VEH] LOCK SUCCESSFUL. Armed on address: %p (Memory page: %p)",
        reinterpret_cast<void*>(address), mbi.BaseAddress);
    return true;
}

void ArmGuardOnBestCandidate() {
    uintptr_t bestCpuAddress = CameraScanner::Get().GetBestCandidateCpuAddress();
    if (!bestCpuAddress) {
        KAI_Log("[VEH] Error: Best Candidate CPU translation address was not found.");
        return;
    }
    ArmGuardOnAddress(bestCpuAddress);
}

// ------------------------------------------------------------------
// Hook Pipeline Functions
// ------------------------------------------------------------------
HRESULT WINAPI Hook_Map(ID3D11DeviceContext* pContext, ID3D11Resource* pResource, UINT Subresource, D3D11_MAP MapType, UINT MapFlags, D3D11_MAPPED_SUBRESOURCE* pMappedResource) {
    HRESULT hr = oMap(pContext, pResource, Subresource, MapType, MapFlags, pMappedResource);
    if (SUCCEEDED(hr) && pResource && pMappedResource && pMappedResource->pData) {
        D3D11_RESOURCE_DIMENSION dim;
        pResource->GetType(&dim);
        if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
            ID3D11Buffer* pBuffer = static_cast<ID3D11Buffer*>(pResource);
            D3D11_BUFFER_DESC desc;
            pBuffer->GetDesc(&desc);
            if (desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER) {
                std::lock_guard<std::mutex> lock(g_MapMutex);
                g_MappedResources[pResource] = *pMappedResource;
            }
        }
    }
    return hr;
}

void WINAPI Hook_Unmap(ID3D11DeviceContext* pContext, ID3D11Resource* pResource, UINT Subresource) {
    if (pResource) {
        D3D11_MAPPED_SUBRESOURCE mappedData = { 0 };
        bool found = false;
        {
            std::lock_guard<std::mutex> lock(g_MapMutex);
            auto it = g_MappedResources.find(pResource);
            if (it != g_MappedResources.end()) {
                mappedData = it->second;
                g_MappedResources.erase(it);
                found = true;
            }
        }
        if (found && mappedData.pData) {
            ID3D11Buffer* pBuffer = static_cast<ID3D11Buffer*>(pResource);
            D3D11_BUFFER_DESC desc;
            pBuffer->GetDesc(&desc);
            ScanBufferForMatrixCandidates(pResource, mappedData.pData, desc);
        }
    }
    oUnmap(pContext, pResource, Subresource);
}

void WINAPI Hook_UpdateSubresource(ID3D11DeviceContext* pContext, ID3D11Resource* pDstResource, UINT DstSubresource, const D3D11_BOX* pDstBox, const void* pSrcData, UINT SrcRowPitch, UINT SrcDepthPitch) {
    if (pSrcData && pDstResource) {
        D3D11_RESOURCE_DIMENSION dim;
        pDstResource->GetType(&dim);
        if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
            ID3D11Buffer* pBuffer = static_cast<ID3D11Buffer*>(pDstResource);
            D3D11_BUFFER_DESC desc;
            pBuffer->GetDesc(&desc);
            if (desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER) {
                ScanBufferForMatrixCandidates(pDstResource, pSrcData, desc);
            }
        }
    }
    oUpdateSubresource(pContext, pDstResource, DstSubresource, pDstBox, pSrcData, SrcRowPitch, SrcDepthPitch);
}

void WINAPI Hook_DeferredUpdateSubresource(ID3D11DeviceContext* pContext, ID3D11Resource* pDstResource, UINT DstSubresource, const D3D11_BOX* pDstBox, const void* pSrcData, UINT SrcRowPitch, UINT SrcDepthPitch) {
    if (pSrcData && pDstResource) {
        D3D11_RESOURCE_DIMENSION dim;
        pDstResource->GetType(&dim);
        if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
            ID3D11Buffer* pBuffer = static_cast<ID3D11Buffer*>(pDstResource);
            D3D11_BUFFER_DESC desc;
            pBuffer->GetDesc(&desc);
            if (desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER) {
                ScanBufferForMatrixCandidates(pDstResource, pSrcData, desc);
            }
        }
    }
    oDeferredUpdateSubresource(pContext, pDstResource, DstSubresource, pDstBox, pSrcData, SrcRowPitch, SrcDepthPitch);
}

// ------------------------------------------------------------------
// Hook Initialization
// ------------------------------------------------------------------
bool InitializeDX11Hooks() {
    WNDCLASSEXA wc = { sizeof(WNDCLASSEXA), CS_CLASSDC, DefWindowProc, 0L, 0L, GetModuleHandleA(NULL), NULL, NULL, NULL, NULL, "DX11Temp", NULL };
    RegisterClassExA(&wc);
    HWND hwnd = CreateWindowA("DX11Temp", NULL, WS_OVERLAPPEDWINDOW, 100, 100, 300, 300, NULL, NULL, wc.hInstance, NULL);

    DXGI_SWAP_CHAIN_DESC sd;
    ZeroMemory(&sd, sizeof(sd));
    sd.BufferCount = 1;
    sd.BufferDesc.Width = 2;
    sd.BufferDesc.Height = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;

    D3D_FEATURE_LEVEL featureLevel;
    const D3D_FEATURE_LEVEL featureLevels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1 };
    IDXGISwapChain* pSwapChain = nullptr;
    ID3D11Device* pDevice = nullptr;
    ID3D11DeviceContext* pContext = nullptr;

    if (FAILED(D3D11CreateDeviceAndSwapChain(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, featureLevels, 2, D3D11_SDK_VERSION, &sd, &pSwapChain, &pDevice, &featureLevel, &pContext))) {
        DestroyWindow(hwnd);
        UnregisterClassA("DX11Temp", wc.hInstance);
        return false;
    }

    void** pVTableContext = *reinterpret_cast<void***>(pContext);
    void** pVTableDevice = *reinterpret_cast<void***>(pDevice);

    MH_CreateHook(pVTableContext[14], reinterpret_cast<LPVOID>(Hook_Map), reinterpret_cast<LPVOID*>(&oMap));
    MH_CreateHook(pVTableContext[15], reinterpret_cast<LPVOID>(Hook_Unmap), reinterpret_cast<LPVOID*>(&oUnmap));
    MH_CreateHook(pVTableContext[48], reinterpret_cast<LPVOID>(Hook_UpdateSubresource), reinterpret_cast<LPVOID*>(&oUpdateSubresource));

    CreateDeferredContext_t pCreateDeferredContext = reinterpret_cast<CreateDeferredContext_t>(pVTableDevice[27]);
    ID3D11DeviceContext* pDeferredContext = nullptr;

    if (pCreateDeferredContext && SUCCEEDED(pCreateDeferredContext(pDevice, 0, &pDeferredContext)) && pDeferredContext) {
        void** pVTableDeferred = *reinterpret_cast<void***>(pDeferredContext);

        if (MH_CreateHook(pVTableDeferred[48], reinterpret_cast<LPVOID>(Hook_DeferredUpdateSubresource), reinterpret_cast<LPVOID*>(&oDeferredUpdateSubresource)) == MH_OK) {
            KAI_Log("[VR Mod] Successfully hooked Deferred Context UpdateSubresource!");
        }
        pDeferredContext->Release();
    }

    MH_EnableHook(MH_ALL_HOOKS);

    pSwapChain->Release();
    pContext->Release();
    pDevice->Release();
    DestroyWindow(hwnd);
    UnregisterClassA("DX11Temp", wc.hInstance);

    KAI_Log("[VR Mod] Ultra-Lightweight DX11 layout-aware scanner hooks initialized.");
    return true;
}

void CleanupDX11Hooks() {
    std::lock_guard<std::mutex> lock(g_GuardMutex);
    if (g_TargetGuardPage && g_TargetGuardProtect) {
        DWORD oldProtect = 0;
        VirtualProtect(reinterpret_cast<LPVOID>(g_TargetGuardPage), g_TargetGuardPageSize, g_TargetGuardProtect, &oldProtect);
    }
    g_GuardArmed = false;
    if (g_VehHandle) {
        RemoveVectoredExceptionHandler(g_VehHandle);
        g_VehHandle = nullptr;
    }
    MH_DisableHook(MH_ALL_HOOKS);
}