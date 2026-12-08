#pragma once
#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>
namespace p5rvr {
enum class DeviceOrigin {Unknown,Native,ReShade};
struct NativeDeviceInfo {unsigned hops{};LUID adapter{};DeviceOrigin origin{DeviceOrigin::Unknown};};
bool system_d3d11_address(const void*);
bool system_dxgi_address(const void*);
Microsoft::WRL::ComPtr<ID3D11Device> native_d3d11_device(IUnknown*,NativeDeviceInfo* =nullptr);
Microsoft::WRL::ComPtr<ID3D11DeviceContext> native_d3d11_context(IUnknown*,NativeDeviceInfo* =nullptr);
Microsoft::WRL::ComPtr<IDXGISwapChain> native_dxgi_swapchain(IUnknown*,NativeDeviceInfo* =nullptr);
#ifdef P5RVR_NATIVE_TESTING
using DeviceClassifier=DeviceOrigin(*)(IUnknown*);
Microsoft::WRL::ComPtr<ID3D11Device> test_native_d3d11_device(IUnknown*,DeviceClassifier,NativeDeviceInfo* =nullptr);
Microsoft::WRL::ComPtr<ID3D11DeviceContext> test_native_d3d11_context(IUnknown*,DeviceClassifier,NativeDeviceInfo* =nullptr);
Microsoft::WRL::ComPtr<IDXGISwapChain> test_native_dxgi_swapchain(IUnknown*,DeviceClassifier,NativeDeviceInfo* =nullptr);
#endif
}
