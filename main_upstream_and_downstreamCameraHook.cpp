#pragma once
#include <Windows.h>
#include <DirectXMath.h>
#include <d3d11.h>
#include <mutex>
#include <vector>
#include <unordered_map>
#include <psapi.h>         
#include <TlHelp32.h>
#include <math.h>
#include "MinHook.h"      
#include "DebugLog.h"      

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "psapi.lib")

// ------------------------------------------------------------------
// Global VR Tracking Variables
// ------------------------------------------------------------------
volatile bool g_TakeoverActive = false;
volatile float g_VR_Yaw = 0.0f;

// The True Camera Position
volatile float g_CamX = 0.0f;
volatile float g_CamY = 0.0f;
volatile float g_CamZ = 0.0f;

// CPU Hook Vars
DWORD64 g_BaseAddress = 0;
DWORD64 g_CullingSyncOffset = 0x21F20E;
PVOID g_VehHandle = nullptr;

// Diagnostics
volatile int g_CpuCullingSyncs = 0;
volatile int g_GpuCamerasMutated = 0;

// ------------------------------------------------------------------
// Hook Setup Types
// ------------------------------------------------------------------
typedef HRESULT(WINAPI* Map_t)(ID3D11DeviceContext* pContext, ID3D11Resource* pResource, UINT Subresource, D3D11_MAP MapType, UINT MapFlags, D3D11_MAPPED_SUBRESOURCE* pMappedResource);
typedef void(WINAPI* Unmap_t)(ID3D11DeviceContext* pContext, ID3D11Resource* pResource, UINT Subresource);
typedef void(WINAPI* UpdateSubresource_t)(ID3D11DeviceContext* pContext, ID3D11Resource* pDstResource, UINT DstSubresource, const D3D11_BOX* pDstBox, const void* pSrcData, UINT SrcRowPitch, UINT SrcDepthPitch);

Map_t oMap = nullptr;
Unmap_t oUnmap = nullptr;
UpdateSubresource_t oUpdateSubresource = nullptr;
UpdateSubresource_t oDeferredUpdateSubresource = nullptr;

std::mutex g_Mutex;
std::unordered_map<ID3D11Resource*, D3D11_MAPPED_SUBRESOURCE> g_MappedResources;

// ------------------------------------------------------------------
// 1. CPU Culling Math (Scalar Y-Axis Pivot)
// ------------------------------------------------------------------
static void ApplyPivotYawY_Culling(float* m, float yaw, float px, float py, float pz) {
    float c = cosf(-yaw);
    float s = sinf(-yaw);

    float dx = px - px * c - pz * s;
    float dz = pz + px * s - pz * c;

    for (int col = 0; col < 4; col++) {
        float v0 = m[col * 4 + 0];
        float v2 = m[col * 4 + 2];
        float v3 = m[col * 4 + 3];

        m[col * 4 + 0] = c * v0 - s * v2;
        m[col * 4 + 2] = s * v0 + c * v2;
        m[col * 4 + 3] = dx * v0 + dz * v2 + v3;
    }
}

// ------------------------------------------------------------------
// CPU VEH Hook (Handles Frustum Culling Arrays)
// ------------------------------------------------------------------
LONG CALLBACK VectoredExceptionHandler(EXCEPTION_POINTERS* ep) {
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_SINGLE_STEP) {
        if (ep->ContextRecord->Dr6 & 1) {
            if (g_TakeoverActive && g_CamY != 0.0f) {
                __try {
                    float* rdxBuffer = reinterpret_cast<float*>(ep->ContextRecord->Rdx);
                    float lenSq = (rdxBuffer[12] * rdxBuffer[12]) + (rdxBuffer[13] * rdxBuffer[13]) + (rdxBuffer[14] * rdxBuffer[14]);

                    if (fabsf(lenSq - 1.0f) < 0.05f) {
                        float lockedYaw = g_VR_Yaw;

                        ApplyPivotYawY_Culling(rdxBuffer, lockedYaw, g_CamX, g_CamY, g_CamZ);
                        ApplyPivotYawY_Culling(rdxBuffer + 16, lockedYaw, g_CamX, g_CamY, g_CamZ);
                        ApplyPivotYawY_Culling(rdxBuffer + 32, lockedYaw, g_CamX, g_CamY, g_CamZ);
                        g_CpuCullingSyncs++;
                    }
                }
                __except (EXCEPTION_EXECUTE_HANDLER) {}
            }
            ep->ContextRecord->Dr6 &= ~(1ULL);
            ep->ContextRecord->EFlags |= (1 << 16);
            return EXCEPTION_CONTINUE_EXECUTION;
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

// ------------------------------------------------------------------
// 2. GPU Camera Injector (Filtered Absolute Extraction)
// ------------------------------------------------------------------
void InjectVRCamera(void* buffer, size_t size) {
    if (!g_TakeoverActive || !buffer || size != 7168) return;

    float* f = reinterpret_cast<float*>(buffer);
    float* main_mat = &f[0];
    float lenRowSq = (main_mat[12] * main_mat[12]) + (main_mat[13] * main_mat[13]) + (main_mat[14] * main_mat[14]);

    if (fabsf(lenRowSq - 1.0f) < 0.05f) {

        DirectX::XMFLOAT4X4* pMainMat = reinterpret_cast<DirectX::XMFLOAT4X4*>(main_mat);
        DirectX::XMMATRIX vp_transposed = DirectX::XMLoadFloat4x4(pMainMat);
        DirectX::XMMATRIX vp = DirectX::XMMatrixTranspose(vp_transposed);

        DirectX::XMVECTOR det;
        DirectX::XMMATRIX invVP = DirectX::XMMatrixInverse(&det, vp);

        DirectX::XMVECTOR camPosVec = invVP.r[3];
        float w = DirectX::XMVectorGetW(camPosVec);

        if (fabsf(w) > 0.0001f) {
            float extX = DirectX::XMVectorGetX(camPosVec) / w;
            float extY = DirectX::XMVectorGetY(camPosVec) / w;
            float extZ = DirectX::XMVectorGetZ(camPosVec) / w;

            // THE CEILING FILTER: Completely ignore the Sky-High Global Light Camera!
            if (fabsf(extY) < 10000.0f) {
                g_CamX = extX;
                g_CamY = extY;
                g_CamZ = extZ;
            }
        }

        // Wait until we have a verified player lock before rotating anything
        if (g_CamY == 0.0f) return;

        float lockedYaw = g_VR_Yaw;

        DirectX::XMMATRIX toOrigin = DirectX::XMMatrixTranslation(-g_CamX, -g_CamY, -g_CamZ);
        DirectX::XMMATRIX rot = DirectX::XMMatrixRotationY(-lockedYaw);
        DirectX::XMMATRIX fromOrigin = DirectX::XMMatrixTranslation(g_CamX, g_CamY, g_CamZ);

        DirectX::XMMATRIX pivot = toOrigin * rot * fromOrigin;

        for (int i = 0; i < 5; i++) {
            float* mat = &f[i * 16];

            if (mat[0] == 0.0f && mat[5] == 0.0f) continue;

            DirectX::XMFLOAT4X4* pMat = reinterpret_cast<DirectX::XMFLOAT4X4*>(mat);
            DirectX::XMMATRIX current_vp_transposed = DirectX::XMLoadFloat4x4(pMat);
            DirectX::XMMATRIX current_vp = DirectX::XMMatrixTranspose(current_vp_transposed);

            current_vp = DirectX::XMMatrixMultiply(pivot, current_vp);

            current_vp_transposed = DirectX::XMMatrixTranspose(current_vp);
            DirectX::XMStoreFloat4x4(pMat, current_vp_transposed);
        }
        g_GpuCamerasMutated++;
    }
}

// ------------------------------------------------------------------
// DX11 Pipeline Hooks 
// ------------------------------------------------------------------
void WINAPI Hook_UpdateSubresource(ID3D11DeviceContext* pContext, ID3D11Resource* pDstResource, UINT DstSubresource, const D3D11_BOX* pDstBox, const void* pSrcData, UINT SrcRowPitch, UINT SrcDepthPitch) {
    if (g_TakeoverActive && pSrcData && pDstResource) {
        D3D11_RESOURCE_DIMENSION dim;
        pDstResource->GetType(&dim);
        if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
            ID3D11Buffer* pBuf = static_cast<ID3D11Buffer*>(pDstResource);
            D3D11_BUFFER_DESC desc;
            pBuf->GetDesc(&desc);
            if (desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER && desc.ByteWidth == 7168) {
                std::vector<BYTE> localBuffer(static_cast<const BYTE*>(pSrcData), static_cast<const BYTE*>(pSrcData) + desc.ByteWidth);
                InjectVRCamera(localBuffer.data(), desc.ByteWidth);
                oUpdateSubresource(pContext, pDstResource, DstSubresource, pDstBox, localBuffer.data(), SrcRowPitch, SrcDepthPitch);
                return;
            }
        }
    }
    oUpdateSubresource(pContext, pDstResource, DstSubresource, pDstBox, pSrcData, SrcRowPitch, SrcDepthPitch);
}

void WINAPI Hook_DeferredUpdateSubresource(ID3D11DeviceContext* pContext, ID3D11Resource* pDstResource, UINT DstSubresource, const D3D11_BOX* pDstBox, const void* pSrcData, UINT SrcRowPitch, UINT SrcDepthPitch) {
    if (g_TakeoverActive && pSrcData && pDstResource) {
        D3D11_RESOURCE_DIMENSION dim;
        pDstResource->GetType(&dim);
        if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
            ID3D11Buffer* pBuf = static_cast<ID3D11Buffer*>(pDstResource);
            D3D11_BUFFER_DESC desc;
            pBuf->GetDesc(&desc);
            if (desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER && desc.ByteWidth == 7168) {
                std::vector<BYTE> localBuffer(static_cast<const BYTE*>(pSrcData), static_cast<const BYTE*>(pSrcData) + desc.ByteWidth);
                InjectVRCamera(localBuffer.data(), desc.ByteWidth);
                oDeferredUpdateSubresource(pContext, pDstResource, DstSubresource, pDstBox, localBuffer.data(), SrcRowPitch, SrcDepthPitch);
                return;
            }
        }
    }
    oDeferredUpdateSubresource(pContext, pDstResource, DstSubresource, pDstBox, pSrcData, SrcRowPitch, SrcDepthPitch);
}

HRESULT WINAPI Hook_Map(ID3D11DeviceContext* pContext, ID3D11Resource* pResource, UINT Subresource, D3D11_MAP MapType, UINT MapFlags, D3D11_MAPPED_SUBRESOURCE* pMappedResource) {
    HRESULT hr = oMap(pContext, pResource, Subresource, MapType, MapFlags, pMappedResource);
    if (g_TakeoverActive && SUCCEEDED(hr) && pResource && pMappedResource && pMappedResource->pData) {
        D3D11_RESOURCE_DIMENSION dim;
        pResource->GetType(&dim);
        if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
            std::lock_guard<std::mutex> lock(g_Mutex);
            g_MappedResources[pResource] = *pMappedResource;
        }
    }
    return hr;
}

void WINAPI Hook_Unmap(ID3D11DeviceContext* pContext, ID3D11Resource* pResource, UINT Subresource) {
    if (g_TakeoverActive && pResource) {
        D3D11_MAPPED_SUBRESOURCE mappedData = { 0 };
        bool found = false;
        {
            std::lock_guard<std::mutex> lock(g_Mutex);
            auto it = g_MappedResources.find(pResource);
            if (it != g_MappedResources.end()) {
                mappedData = it->second;
                g_MappedResources.erase(it);
                found = true;
            }
        }

        if (found && mappedData.pData) {
            D3D11_RESOURCE_DIMENSION dim;
            pResource->GetType(&dim);
            if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
                ID3D11Buffer* pBuf = static_cast<ID3D11Buffer*>(pResource);
                D3D11_BUFFER_DESC desc;
                pBuf->GetDesc(&desc);
                if (desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER) {
                    InjectVRCamera(mappedData.pData, desc.ByteWidth);
                }
            }
        }
    }
    oUnmap(pContext, pResource, Subresource);
}

// ------------------------------------------------------------------
// Initialization
// ------------------------------------------------------------------
bool InitializeHooks() {
    WNDCLASSEXA wc = { sizeof(WNDCLASSEXA), CS_CLASSDC, DefWindowProc, 0L, 0L, GetModuleHandleA(NULL), NULL, NULL, NULL, NULL, "DX11Temp", NULL };
    RegisterClassExA(&wc);
    HWND hwnd = CreateWindowA("DX11Temp", NULL, WS_OVERLAPPEDWINDOW, 100, 100, 300, 300, NULL, NULL, wc.hInstance, NULL);

    DXGI_SWAP_CHAIN_DESC sd;
    ZeroMemory(&sd, sizeof(sd));
    sd.BufferCount = 1; sd.BufferDesc.Width = 2; sd.BufferDesc.Height = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd; sd.SampleDesc.Count = 1; sd.Windowed = TRUE;

    D3D_FEATURE_LEVEL featureLevel;
    const D3D_FEATURE_LEVEL featureLevels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1 };
    IDXGISwapChain* pSwapChain = nullptr;
    ID3D11Device* pDevice = nullptr;
    ID3D11DeviceContext* pContext = nullptr;

    if (FAILED(D3D11CreateDeviceAndSwapChain(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, featureLevels, 2, D3D11_SDK_VERSION, &sd, &pSwapChain, &pDevice, &featureLevel, &pContext))) {
        DestroyWindow(hwnd); UnregisterClassA("DX11Temp", wc.hInstance); return false;
    }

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
    pSwapChain->Release(); pContext->Release(); pDevice->Release(); DestroyWindow(hwnd); UnregisterClassA("DX11Temp", wc.hInstance);
    return true;
}

// ------------------------------------------------------------------
// Main Execution Engine
// ------------------------------------------------------------------
DWORD WINAPI ControlThread(LPVOID lParam) {
    Sleep(100);
    KAI_Log("[VR Mod] Filtered Smooth Hardware-Timed Pivot Tracker Online.");

    HMODULE hExe = GetModuleHandleA(NULL);
    MODULEINFO modInfo;
    if (K32GetModuleInformation(GetCurrentProcess(), hExe, &modInfo, sizeof(MODULEINFO))) {
        g_BaseAddress = (DWORD64)modInfo.lpBaseOfDll;
    }

    if (InitializeHooks()) {
        g_VehHandle = AddVectoredExceptionHandler(1, VectoredExceptionHandler);

        int logTimer = 0;

        LARGE_INTEGER frequency, startTime, currentTime;
        QueryPerformanceFrequency(&frequency);
        QueryPerformanceCounter(&startTime);

        while (true) {

            if (GetAsyncKeyState(VK_F3) & 0x8000) {
                g_TakeoverActive = !g_TakeoverActive;
                KAI_Log("[VR Mod] Y-Pivot Overwrite: %s", g_TakeoverActive ? "ACTIVE" : "INACTIVE");

                QueryPerformanceCounter(&startTime);

                g_CpuCullingSyncs = 0;
                g_GpuCamerasMutated = 0;
                logTimer = 0;
                Sleep(1000);
            }

            if (g_TakeoverActive) {
                QueryPerformanceCounter(&currentTime);
                float elapsedSeconds = static_cast<float>(currentTime.QuadPart - startTime.QuadPart) / frequency.QuadPart;
                g_VR_Yaw = sinf(elapsedSeconds * 1.5f) * 2.0f;
            }
            else {
                g_VR_Yaw = 0.0f;
            }

            if (g_TakeoverActive) {
                DWORD currentProcessId = GetCurrentProcessId();
                HANDLE hSnapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
                if (hSnapshot != INVALID_HANDLE_VALUE) {
                    THREADENTRY32 te; te.dwSize = sizeof(THREADENTRY32);
                    if (Thread32First(hSnapshot, &te)) {
                        do {
                            if (te.th32OwnerProcessID == currentProcessId) {
                                HANDLE hThread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT, FALSE, te.th32ThreadID);
                                if (hThread) {
                                    CONTEXT ctx; ctx.ContextFlags = CONTEXT_DEBUG_REGISTERS;
                                    if (GetThreadContext(hThread, &ctx)) {
                                        ctx.Dr0 = g_BaseAddress + g_CullingSyncOffset;
                                        ctx.Dr7 &= ~(0xF0005ULL);
                                        ctx.Dr7 |= (1ULL << 0);
                                        SetThreadContext(hThread, &ctx);
                                    }
                                    CloseHandle(hThread);
                                }
                            }
                        } while (Thread32Next(hSnapshot, &te));
                    }
                    CloseHandle(hSnapshot);
                }

                logTimer++;
                if (logTimer >= 60) {
                    KAI_Log("[VERBOSE] Heartbeat | CPU Culling Synced: %d | GPU Cameras Hacked: %d",
                        g_CpuCullingSyncs, g_GpuCamerasMutated);

                    KAI_Log("[CAMERA TRACKING] POS: [%.2f, %.2f, %.2f]", g_CamX, g_CamY, g_CamZ);

                    g_CpuCullingSyncs = 0;
                    g_GpuCamerasMutated = 0;
                    logTimer = 0;
                }
            }

            if (GetAsyncKeyState(VK_F10) & 0x8000) break;
            Sleep(16);
        }

        if (g_VehHandle) RemoveVectoredExceptionHandler(g_VehHandle);
        MH_DisableHook(MH_ALL_HOOKS);
        MH_Uninitialize();
    }
    return 0;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        HMODULE hDummy;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCSTR)hModule, &hDummy);
        CreateThread(nullptr, 0, ControlThread, nullptr, 0, nullptr);
    }
    return TRUE;
}