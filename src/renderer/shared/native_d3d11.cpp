#include "src/renderer/shared/native_d3d11.h"
#include <dxgi.h>
#include <array>
#include <filesystem>
#include <mutex>
#include <unordered_map>
#include <vector>
#include <type_traits>
using Microsoft::WRL::ComPtr;
namespace p5rvr {
namespace {

constexpr GUID unwrapped{0x7f2c9a11,0x3b4e,0x4d6a,{0x81,0x2f,0x5e,0x9c,0xd3,0x7a,0x1b,0x42}};
std::filesystem::path owner_path(const void* address){
    HMODULE module{};wchar_t path[32768]{};
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(address),&module)||!GetModuleFileNameW(module,path,32768))return {};
    return path;
}
bool recognized_reshade(const std::filesystem::path& path){
    if(_wcsicmp(path.filename().c_str(),L"dxgi.dll"))return false;
    static std::mutex lock;static std::unordered_map<std::wstring,bool> cache;
    std::lock_guard guard(lock);auto key=path.wstring();if(auto i=cache.find(key);i!=cache.end())return i->second;
    bool valid=false;DWORD unused{};auto size=GetFileVersionInfoSizeW(path.c_str(),&unused);
    if(size&&size<=1024*1024){std::vector<unsigned char> data(size);
        if(GetFileVersionInfoW(path.c_str(),0,size,data.data())){
            VS_FIXEDFILEINFO* fixed{};UINT length{};
            if(VerQueryValueW(data.data(),L"\\",reinterpret_cast<void**>(&fixed),&length)&&length>=sizeof(*fixed)&&
               fixed->dwSignature==0xfeef04bd&&HIWORD(fixed->dwFileVersionMS)==6&&LOWORD(fixed->dwFileVersionMS)==8){
                struct Translation{WORD language,codepage;};Translation* table{};UINT bytes{};
                if(VerQueryValueW(data.data(),L"\\VarFileInfo\\Translation",reinterpret_cast<void**>(&table),&bytes)){
                    for(size_t i=0;i<bytes/sizeof(Translation);++i){wchar_t query[96]{};
                        swprintf_s(query,L"\\StringFileInfo\\%04x%04x\\ProductName",table[i].language,table[i].codepage);
                        wchar_t* name{};UINT chars{};
                        if(VerQueryValueW(data.data(),query,reinterpret_cast<void**>(&name),&chars)&&chars&&name&&
                           chars<=128&&name[chars-1]==0&&!_wcsicmp(name,L"ReShade")){valid=true;break;}
                    }
                }
            }
        }
    }
    cache.emplace(std::move(key),valid);return valid;
}
DeviceOrigin classify(IUnknown* object){
    if(!object)return DeviceOrigin::Unknown;auto v=*reinterpret_cast<void***>(object);
    if(system_d3d11_address(v[0]))return DeviceOrigin::Native;
    return recognized_reshade(owner_path(v[0]))?DeviceOrigin::ReShade:DeviceOrigin::Unknown;
}
bool adapter(IUnknown* object,LUID& id){
    ComPtr<IDXGIDevice> device;ComPtr<IDXGIAdapter> gpu;DXGI_ADAPTER_DESC desc{};
    if(FAILED(object->QueryInterface(IID_PPV_ARGS(&device)))||FAILED(device->GetAdapter(&gpu))||FAILED(gpu->GetDesc(&desc)))return false;
    id=desc.AdapterLuid;return true;
}
ComPtr<ID3D11Device> resolve(IUnknown* object,DeviceOrigin(*classifier)(IUnknown*),NativeDeviceInfo* output){
    if(output)*output={};if(!object)return {};
    const auto initial=classifier(object);if(initial==DeviceOrigin::Unknown)return {};
    LUID source{};if(!adapter(object,source))return {};
    ComPtr<IUnknown> current=object;std::array<IUnknown*,5> seen{};unsigned hops=0;
    for(unsigned depth=0;depth<seen.size();++depth){
        for(unsigned i=0;i<depth;++i)if(seen[i]==current.Get())return {};seen[depth]=current.Get();
        const auto origin=classifier(current.Get());
        if(origin==DeviceOrigin::Native){
            ComPtr<ID3D11Device> device;if(FAILED(current.As(&device)))return {};
            auto v=*reinterpret_cast<void***>(device.Get());LUID actual{};
            if(!system_d3d11_address(v[12])||!system_d3d11_address(v[15])||!adapter(device.Get(),actual)||
               source.LowPart!=actual.LowPart||source.HighPart!=actual.HighPart)return {};
            if(output)*output={hops,actual,initial};return device;
        }
        if(origin!=DeviceOrigin::ReShade||depth+1==seen.size())return {};
        ComPtr<IUnknown> next;if(FAILED(current->QueryInterface(unwrapped,reinterpret_cast<void**>(next.GetAddressOf())))||!next)return {};
        current=std::move(next);++hops;
    }return {};
}

template<class T>ComPtr<ID3D11Device> owner_device(T* object){
    ComPtr<ID3D11Device> device;
    if constexpr(std::is_same_v<T,ID3D11DeviceContext>)object->GetDevice(&device);
    else if(FAILED(object->GetDevice(IID_PPV_ARGS(&device))))return {};
    return native_d3d11_device(device.Get());
}
bool same_device(ID3D11Device* left,ID3D11Device* right){
    ComPtr<IUnknown> a,b;return left&&right&&SUCCEEDED(left->QueryInterface(IID_PPV_ARGS(&a)))&&
        SUCCEEDED(right->QueryInterface(IID_PPV_ARGS(&b)))&&a.Get()==b.Get();
}
DeviceOrigin context_origin(IUnknown* object){
    if(!object)return DeviceOrigin::Unknown;auto v=*reinterpret_cast<void***>(object);
    if(system_d3d11_address(v[0]))return DeviceOrigin::Native;
    return recognized_reshade(owner_path(v[0]))?DeviceOrigin::ReShade:DeviceOrigin::Unknown;
}
DeviceOrigin chain_origin(IUnknown* object){
    if(!object)return DeviceOrigin::Unknown;auto v=*reinterpret_cast<void***>(object);
    if(system_dxgi_address(v[0]))return DeviceOrigin::Native;
    return recognized_reshade(owner_path(v[0]))?DeviceOrigin::ReShade:DeviceOrigin::Unknown;
}
template<class T>ComPtr<T> resolve_child(IUnknown* object,DeviceOrigin(*classifier)(IUnknown*),NativeDeviceInfo* output){
    if(output)*output={};if(!object)return {};
    const auto initial=classifier(object);if(initial==DeviceOrigin::Unknown)return {};
    ComPtr<T> source;if(FAILED(object->QueryInterface(IID_PPV_ARGS(&source))))return {};
    auto expected=owner_device(source.Get());if(!expected)return {};
    LUID sourceAdapter{};if(!adapter(expected.Get(),sourceAdapter))return {};
    ComPtr<IUnknown> current=object;std::array<IUnknown*,5> seen{};unsigned hops=0;
    for(unsigned depth=0;depth<seen.size();++depth){
        for(unsigned i=0;i<depth;++i)if(seen[i]==current.Get())return {};seen[depth]=current.Get();
        const auto origin=classifier(current.Get());
        if(origin==DeviceOrigin::Native){
            ComPtr<T> result;if(FAILED(current.As(&result)))return {};
            auto device=owner_device(result.Get());if(!same_device(expected.Get(),device.Get()))return {};
            if constexpr(std::is_same_v<T,ID3D11DeviceContext>){
                auto v=*reinterpret_cast<void***>(result.Get());
                if(!system_d3d11_address(v[12])||!system_d3d11_address(v[58])||source->GetType()!=result->GetType())return {};
            }
            if(output)*output={hops,sourceAdapter,initial};return result;
        }
        if(origin!=DeviceOrigin::ReShade||depth+1==seen.size())return {};
        ComPtr<IUnknown> next;if(FAILED(current->QueryInterface(unwrapped,reinterpret_cast<void**>(next.GetAddressOf())))||!next)return {};
        current=std::move(next);++hops;
    }return {};
}
}
bool system_d3d11_address(const void* address){
    wchar_t directory[32768]{};auto length=GetSystemDirectoryW(directory,32768);
    if(!length||length>=32768)return false;
    const auto expected=std::filesystem::path(directory)/L"d3d11.dll";
    const auto actual=owner_path(address);return !actual.empty()&&!_wcsicmp(expected.c_str(),actual.c_str());
}
ComPtr<ID3D11Device> native_d3d11_device(IUnknown* object,NativeDeviceInfo* info){return resolve(object,&classify,info);}
bool system_dxgi_address(const void* address){
    wchar_t directory[32768]{};const auto length=GetSystemDirectoryW(directory,32768);
    if(!length||length>=32768)return false;
    const auto actual=owner_path(address),expected=std::filesystem::path(directory)/L"dxgi.dll";
    return !actual.empty()&&!_wcsicmp(expected.c_str(),actual.c_str());
}
ComPtr<ID3D11DeviceContext> native_d3d11_context(IUnknown* object,NativeDeviceInfo* info){return resolve_child<ID3D11DeviceContext>(object,&context_origin,info);}
ComPtr<IDXGISwapChain> native_dxgi_swapchain(IUnknown* object,NativeDeviceInfo* info){return resolve_child<IDXGISwapChain>(object,&chain_origin,info);}
#ifdef P5RVR_NATIVE_TESTING
ComPtr<ID3D11Device> test_native_d3d11_device(IUnknown* object,DeviceClassifier classifier,NativeDeviceInfo* info){return resolve(object,classifier,info);}
ComPtr<ID3D11DeviceContext> test_native_d3d11_context(IUnknown* object,DeviceClassifier classifier,NativeDeviceInfo* info){return resolve_child<ID3D11DeviceContext>(object,classifier,info);}
ComPtr<IDXGISwapChain> test_native_dxgi_swapchain(IUnknown* object,DeviceClassifier classifier,NativeDeviceInfo* info){return resolve_child<IDXGISwapChain>(object,classifier,info);}
#endif
}
