#pragma once
#include <Windows.h>
#include <DirectXMath.h>
#include <d3d11.h>
#include <mutex>
#include <unordered_map>
#include <vector>
#include "MinHook.h"      
#include "DebugLog.h"      

#pragma comment(lib, "d3d11.lib")

// ------------------------------------------------------------------
// Globals & Control State
// ------------------------------------------------------------------
volatile bool g_TakeoverActive = false;
float g_VR_Yaw = 0.0f;
std::mutex g_TrackingMutex;

struct MappedBufferInfo {
    void* pData;
    UINT ByteWidth;
};
std::unordered_map<ID3D11Resource*, MappedBufferInfo> g_ActiveMaps;

typedef HRESULT(WINAPI* Map_t)(ID3D11DeviceContext* pContext, ID3D11Resource* pResource, UINT Subresource, D3D11_MAP MapType, UINT MapFlags, D3D11_MAPPED_SUBRESOURCE* pMappedResource);
typedef void(WINAPI* Unmap_t)(ID3D11DeviceContext* pContext, ID3D11Resource* pResource, UINT Subresource);
typedef void(WINAPI* UpdateSubresource_t)(ID3D11DeviceContext* pContext, ID3D11Resource* pDstResource, UINT DstSubresource, const D3D11_BOX* pDstBox, const void* pSrcData, UINT SrcRowPitch, UINT SrcDepthPitch);

Map_t oMap = nullptr;
Unmap_t oUnmap = nullptr;
UpdateSubresource_t oUpdateSubresource = nullptr;
UpdateSubresource_t oDeferredUpdateSubresource = nullptr;

// ------------------------------------------------------------------
// In-Place Yaw Modifier
// ------------------------------------------------------------------
void MutateBufferData(void* pData, UINT byteWidth) {
    if (!pData || !g_TakeoverActive) return;

    // Scan for any constant buffer large enough to hold our camera matrix arrays
    if (byteWidth >= 64 && byteWidth <= 8192) {
        float* f = reinterpret_cast<float*>(pData);
        float* main_mat = &f[0];

        // Validate matrix signature (Row 4 length scale validation)
        float lenRowSq = (main_mat[12] * main_mat[12]) +
            (main_mat[13] * main_mat[13]) +
            (main_mat[14] * main_mat[14]);

        if (fabsf(lenRowSq - 1.0f) < 0.05f) {
            // 1. Parse matrix structure (Row-Major Conversion for math operations)
            DirectX::XMFLOAT4X4* pMainMat = reinterpret_cast<DirectX::XMFLOAT4X4*>(main_mat);
            DirectX::XMMATRIX vp_transposed = DirectX::XMLoadFloat4x4(pMainMat);
            DirectX::XMMATRIX vp = DirectX::XMMatrixTranspose(vp_transposed);

            // 2. Extract spatial layout using the Clip-Space Inverse trick
            DirectX::XMVECTOR det; // Fixed Typo Here
            DirectX::XMMATRIX invVp = DirectX::XMMatrixInverse(&det, vp);
            DirectX::XMFLOAT4X4 inv;
            DirectX::XMStoreFloat4x4(&inv, invVp);

            float w = inv._44 != 0.0f ? inv._44 : 1.0f;
            float cx = inv._41 / w;
            float cy = inv._42 / w;
            float cz = inv._43 / w;

            // 3. Construct the localized Neck Pivot matrices
            DirectX::XMMATRIX toOrigin = DirectX::XMMatrixTranslation(-cx, -cy, -cz);
            DirectX::XMMATRIX neckRotate = DirectX::XMMatrixRotationY(g_VR_Yaw);
            DirectX::XMMATRIX fromOrigin = DirectX::XMMatrixTranslation(cx, cy, cz);
            DirectX::XMMATRIX localSway = toOrigin * neckRotate * fromOrigin;

            // 4. Update the core camera and trailing cascades inside the buffer block
            for (int i = 0; i < 5; i++) {
                float* mat = &f[i * 16];
                if (mat[0] == 0.0f && mat[5] == 0.0f) continue;

                DirectX::XMFLOAT4X4* pMat = reinterpret_cast<DirectX::XMFLOAT4X4*>(mat);
                DirectX::XMMATRIX cur_vp_transposed = DirectX::XMLoadFloat4x4(pMat);
                DirectX::XMMATRIX cur_vp = DirectX::XMMatrixTranspose(cur_vp_transposed);

                cur_vp = DirectX::XMMatrixMultiply(localSway, cur_vp);

                cur_vp_transposed = DirectX::XMMatrixTranspose(cur_vp);
                DirectX::XMStoreFloat4x4(pMat, cur_vp_transposed);
            }
        }
    }
}

// ------------------------------------------------------------------
// Pipeline Interceptors
// ------------------------------------------------------------------
void WINAPI Hook_UpdateSubresource(ID3D11DeviceContext* pContext, ID3D11Resource* pDstResource, UINT DstSubresource, const D3D11_BOX* pDstBox, const void* pSrcData, UINT SrcRowPitch, UINT SrcDepthPitch) {
    if (pSrcData && pDstResource) {
        D3D11_RESOURCE_DIMENSION dim;
        pDstResource->GetType(&dim);
        if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
            ID3D11Buffer* pBuf = static_cast<ID3D11Buffer*>(pDstResource);
            D3D11_BUFFER_DESC desc; pBuf->GetDesc(&desc);
            if (desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER) {
                MutateBufferData(const_cast<void*>(pSrcData), desc.ByteWidth);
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
            ID3D11Buffer* pBuf = static_cast<ID3D11Buffer*>(pDstResource);
            D3D11_BUFFER_DESC desc; pBuf->GetDesc(&desc);
            if (desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER) {
                MutateBufferData(const_cast<void*>(pSrcData), desc.ByteWidth);
            }
        }
    }
    oDeferredUpdateSubresource(pContext, pDstResource, DstSubresource, pDstBox, pSrcData, SrcRowPitch, SrcDepthPitch);
}

HRESULT WINAPI Hook_Map(ID3D11DeviceContext* pContext, ID3D11Resource* pResource, UINT Subresource, D3D11_MAP MapType, UINT MapFlags, D3D11_MAPPED_SUBRESOURCE* pMappedResource) {
    HRESULT hr = oMap(pContext, pResource, Subresource, MapType, MapFlags, pMappedResource);
    if (SUCCEEDED(hr) && pResource && pMappedResource && pMappedResource->pData) {
        D3D11_RESOURCE_DIMENSION dim;
        pResource->GetType(&dim);
        if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
            ID3D11Buffer* pBuf = static_cast<ID3D11Buffer*>(pResource);
            D3D11_BUFFER_DESC desc; pBuf->GetDesc(&desc);
            if (desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER) {
                std::lock_guard<std::mutex> lock(g_TrackingMutex);
                g_ActiveMaps[pResource] = { pMappedResource->pData, desc.ByteWidth };
            }
        }
    }
    return hr;
}

void WINAPI Hook_Unmap(ID3D11DeviceContext* pContext, ID3D11Resource* pResource, UINT Subresource) {
    void* pData = nullptr;
    UINT byteWidth = 0;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(g_TrackingMutex);
        auto it = g_ActiveMaps.find(pResource);
        if (it != g_ActiveMaps.end()) {
            pData = it->second.pData;
            byteWidth = it->second.ByteWidth;
            found = true;
            g_ActiveMaps.erase(it);
        }
    }
    if (found && pData) {
        MutateBufferData(pData, byteWidth);
    }
    oUnmap(pContext, pResource, Subresource);
}

// ------------------------------------------------------------------
// Hook Setup Context
// ------------------------------------------------------------------
bool InitializePipelineHooks() {
    WNDCLASSEXA wc = { sizeof(WNDCLASSEXA), CS_CLASSDC, DefWindowProc, 0L, 0L, GetModuleHandleA(NULL), NULL, NULL, NULL, NULL, "DX11Hijack", NULL };
    RegisterClassExA(&wc);
    HWND hwnd = CreateWindowA("DX11Hijack", NULL, WS_OVERLAPPEDWINDOW, 100, 100, 300, 300, NULL, NULL, wc.hInstance, NULL);

    DXGI_SWAP_CHAIN_DESC sd; ZeroMemory(&sd, sizeof(sd));
    sd.BufferCount = 1; sd.BufferDesc.Width = 2; sd.BufferDesc.Height = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd; sd.SampleDesc.Count = 1; sd.Windowed = TRUE;

    D3D_FEATURE_LEVEL featureLevel;
    const D3D_FEATURE_LEVEL featureLevels[] = { D3D_FEATURE_LEVEL_11_0 };
    IDXGISwapChain* pSwapChain = nullptr; ID3D11Device* pDevice = nullptr; ID3D11DeviceContext* pContext = nullptr;

    if (FAILED(D3D11CreateDeviceAndSwapChain(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, featureLevels, 1, D3D11_SDK_VERSION, &sd, &pSwapChain, &pDevice, &featureLevel, &pContext))) return false;

    void** pVTableContext = *reinterpret_cast<void***>(pContext);
    void** pVTableDevice = *reinterpret_cast<void***>(pDevice);

    MH_Initialize();
    MH_CreateHook(pVTableContext[14], reinterpret_cast<LPVOID>(Hook_Map), reinterpret_cast<LPVOID*>(&oMap));
    MH_CreateHook(pVTableContext[15], reinterpret_cast<LPVOID>(Hook_Unmap), reinterpret_cast<LPVOID*>(&oUnmap));
    MH_CreateHook(pVTableContext[48], reinterpret_cast<LPVOID>(Hook_UpdateSubresource), reinterpret_cast<LPVOID*>(&oUpdateSubresource));

    typedef HRESULT(WINAPI* CreateDeferredContext_t)(ID3D11Device* pDevice, UINT ContextFlags, ID3D11DeviceContext** ppDeferredContext);
    CreateDeferredContext_t pCreateDeferredContext = reinterpret_cast<CreateDeferredContext_t>(pVTableDevice[27]);
    ID3D11DeviceContext* pDeferredContext = nullptr;
    if (pCreateDeferredContext && SUCCEEDED(pCreateDeferredContext(pDevice, 0, &pDeferredContext)) && pDeferredContext) {
        void** pVTableDeferred = *reinterpret_cast<void***>(pDeferredContext);
        MH_CreateHook(pVTableDeferred[48], reinterpret_cast<LPVOID>(Hook_DeferredUpdateSubresource), reinterpret_cast<LPVOID*>(&oDeferredUpdateSubresource));
        pDeferredContext->Release();
    }

    MH_EnableHook(MH_ALL_HOOKS);
    pSwapChain->Release(); pContext->Release(); pDevice->Release(); DestroyWindow(hwnd); UnregisterClassA("DX11Hijack", wc.hInstance);
    return true;
}

DWORD WINAPI ExecutionControlLoop(LPVOID lParam) {
    Sleep(100);
    KAI_Log("[VR Mod] Upstream Hijack Engine Ready.");
    KAI_Log("[VR Mod] PRESS F3 to activate real-time VR Yaw Sweep Takeover.");

    if (InitializePipelineHooks()) {
        float step = 0.0f;
        while (true) {
            // Keep the smooth 180-degree yaw math cycling in the background
            step += 0.015f;
            g_VR_Yaw = sinf(step) * 2.5f;

            if (GetAsyncKeyState(VK_F3) & 0x8000) {
                g_TakeoverActive = !g_TakeoverActive;
                KAI_Log("[VR Mod] VR Takeover Hook State: %s", g_TakeoverActive ? "ACTIVE (SWEEPING YAW)" : "INACTIVE");
                Sleep(1000);
            }

            if (GetAsyncKeyState(VK_F10) & 0x8000) break;
            Sleep(16);
        }
        MH_DisableHook(MH_ALL_HOOKS);
        MH_Uninitialize();
    }
    return 0;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        CreateThread(nullptr, 0, ExecutionControlLoop, nullptr, 0, nullptr);
    }
    return TRUE;
}