#pragma once
#include <Windows.h>
#include <d3d11.h>
#include <DirectXMath.h>
#include <unordered_map>
#include <mutex>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

extern DirectX::XMFLOAT3 g_VROffset;
extern DirectX::XMFLOAT3 g_VROrientation;

enum class ScanState {
    IDLE,
    CAPTURE_BASELINE,
    FILTER_MOVEMENT,
    SCAN_COMPLETE
};

struct ScannerCandidate {
    DirectX::XMFLOAT4X4 baselineMatrix;
    float baselineTranslation[3]; // X, Y, Z
    float currentTranslation[3];  // X, Y, Z
    uintptr_t lastCpuAddress;     // Tracks CPU memory address of the matrix upload
    bool isColumnMajor;
    bool isActive;
};

class CameraScanner {
public:
    static CameraScanner& Get() { static CameraScanner instance; return instance; }

    void SetState(ScanState newState);
    ScanState GetState();

    void ProcessMatrix(uintptr_t resourceAddress, UINT offset, const DirectX::XMFLOAT4X4& currentMatrix, const DirectX::XMFLOAT3& translation, bool isColMajor, uintptr_t cpuAddress);
    void FilterCandidates(int movementAxis, float expectedDirection);
    void DumpSurvivingCandidates();
    void DumpAllActiveCandidates();
    int GetActiveCandidateCount();
    uintptr_t GetBestCandidateAddress();
    uintptr_t GetBestCandidateCpuAddress(); // Fetches target CPU address for VEH hook

private:
    ScanState m_state = ScanState::IDLE;
    std::mutex m_mutex;
    std::unordered_map<uint64_t, ScannerCandidate> m_candidates;
};

// Hook signatures
typedef HRESULT(WINAPI* Present_t)(IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags);
typedef HRESULT(WINAPI* Map_t)(ID3D11DeviceContext* pContext, ID3D11Resource* pResource, UINT Subresource, D3D11_MAP MapType, UINT MapFlags, D3D11_MAPPED_SUBRESOURCE* pMappedResource);
typedef void(WINAPI* Unmap_t)(ID3D11DeviceContext* pContext, ID3D11Resource* pResource, UINT Subresource);
typedef void(WINAPI* UpdateSubresource_t)(ID3D11DeviceContext* pContext, ID3D11Resource* pDstResource, UINT DstSubresource, const D3D11_BOX* pDstBox, const void* pSrcData, UINT SrcRowPitch, UINT SrcDepthPitch);
typedef HRESULT(WINAPI* CreateBuffer_t)(ID3D11Device* pDevice, const D3D11_BUFFER_DESC* pDesc, const D3D11_SUBRESOURCE_DATA* pInitialData, ID3D11Buffer** ppBuffer);
typedef HRESULT(WINAPI* CreateVertexShader_t)(ID3D11Device* pDevice, const void* pShaderBytecode, SIZE_T BytecodeLength, ID3D11ClassLinkage* pClassLinkage, ID3D11VertexShader** ppVertexShader);
typedef HRESULT(WINAPI* CreateDeferredContext_t)(ID3D11Device* pDevice, UINT ContextFlags, ID3D11DeviceContext** ppDeferredContext);

// Original DX11 function pointers
extern Present_t oPresent;
extern Map_t oMap;
extern Unmap_t oUnmap;
extern UpdateSubresource_t oUpdateSubresource;
extern UpdateSubresource_t oDeferredUpdateSubresource;
extern CreateBuffer_t oCreateBuffer;
extern CreateVertexShader_t oCreateVertexShader;
extern CreateDeferredContext_t oCreateDeferredContext;

// Control Interface
bool InitializeDX11Hooks();
void CleanupDX11Hooks();
void ArmGuardOnBestCandidate(); // New trigger to arm VEH on selected survivor