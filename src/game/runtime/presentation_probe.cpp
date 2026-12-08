#include "src/host/render_trace.h"
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include "src/renderer/shared/diagnostics.h"
#include "third_party/minhook/include/MinHook.h"
#include <bcrypt.h>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
namespace p5rvr {std::atomic<bool> capture_enabled{true};}
namespace {
HMODULE self{};std::atomic<bool> started{};
using Present=HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*,UINT,UINT);
using Present1=HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*,UINT,UINT,const DXGI_PRESENT_PARAMETERS*);
using Observe=p5rvr::Presentation(*)(IDXGISwapChain*,uint64_t,UINT);
Present original{};Present1 original1{};Observe originalObserve{};
std::atomic<unsigned> proxyCount{},nativeCount{};
thread_local IDXGISwapChain* parentProxy{};
constexpr GUID idGuid{0xb9ba7a91,0x56df,0x4317,{0xaf,0x02,0x79,0x40,0x92,0x08,0x18,0xc1}};
void describe(IDXGISwapChain* chain,const char* layer,unsigned n){
 if(n>=24)return;Microsoft::WRL::ComPtr<ID3D11Texture2D> image;const auto hr=chain->GetBuffer(0,IID_PPV_ARGS(&image));
 Microsoft::WRL::ComPtr<IUnknown> unknown;Microsoft::WRL::ComPtr<ID3D11Device> device;D3D11_TEXTURE2D_DESC desc{};uint64_t id{};UINT size=sizeof(id);
 if(image){image.As(&unknown);image->GetDevice(&device);image->GetDesc(&desc);image->GetPrivateData(idGuid,&size,&id);}
 p5rvr::log("PRESENTATION_PROBE layer=%s chain=%p outer_proxy=%p buffer0=%p unknown=%p device=%p resource_id=%llu size=%ux%u format=%u buffer_hr=0x%08lx",layer,chain,parentProxy,image.Get(),unknown.Get(),device.Get(),id,desc.Width,desc.Height,desc.Format,hr);
}
struct ProxyScope{IDXGISwapChain* previous{};ProxyScope(IDXGISwapChain* chain):previous(parentProxy){parentProxy=chain;}~ProxyScope(){parentProxy=previous;}};
std::wstring setting(const wchar_t* key){wchar_t text[32768]{};GetPrivateProfileStringW(L"Bridge",key,L"",text,32768,(p5rvr::module_dir()/L"presentation-probe.ini").c_str());return text;}
std::wstring sha(const wchar_t* path){
 BCRYPT_ALG_HANDLE alg{};BCRYPT_HASH_HANDLE hash{};if(BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)return {};
 if(BCryptCreateHash(alg,&hash,nullptr,0,nullptr,0,0)<0){BCryptCloseAlgorithmProvider(alg,0);return {};}
 FILE* file{};_wfopen_s(&file,path,L"rb");bool ok=file!=nullptr;std::array<unsigned char,65536> bytes{};
 if(file){for(;;){const auto n=fread(bytes.data(),1,bytes.size(),file);if(n&&BCryptHashData(hash,bytes.data(),ULONG(n),0)<0){ok=false;break;}if(n<bytes.size()){ok=ok&&!ferror(file);break;}}fclose(file);}
 std::array<unsigned char,32> digest{};ok=ok&&BCryptFinishHash(hash,digest.data(),ULONG(digest.size()),0)>=0;BCryptDestroyHash(hash);BCryptCloseAlgorithmProvider(alg,0);
 if(!ok)return {};std::wstring result;constexpr wchar_t chars[]=L"0123456789abcdef";for(auto b:digest){result+=chars[b>>4];result+=chars[b&15];}return result;
}
bool matches(uintptr_t address,const std::wstring& expected){
 if(expected.size()!=32)return false;std::array<unsigned char,16> bytes{};if(!p5rvr::safe_copy(bytes.data(),reinterpret_cast<void*>(address),bytes.size()))return false;
 constexpr wchar_t chars[]=L"0123456789abcdef";for(size_t i=0;i<bytes.size();++i)if(expected[i*2]!=chars[bytes[i]>>4]||expected[i*2+1]!=chars[bytes[i]&15])return false;return true;
}
uintptr_t core_function(uintptr_t base,const wchar_t* rvaKey,const wchar_t* prefixKey){
 const auto value=setting(rvaKey);wchar_t* next{};const auto rva=wcstoull(value.c_str(),&next,0);if(!rva||!next||*next||rva>=0x2000000)return 0;
 return matches(base+rva,setting(prefixKey))?base+rva:0;
}
HRESULT STDMETHODCALLTYPE present(IDXGISwapChain* chain,UINT sync,UINT flags){ProxyScope scope(chain);try{describe(chain,"APPLICATION",proxyCount.fetch_add(1));}catch(...){}return original(chain,sync,flags);}
HRESULT STDMETHODCALLTYPE present1(IDXGISwapChain1* chain,UINT sync,UINT flags,const DXGI_PRESENT_PARAMETERS* parameters){ProxyScope scope(chain);try{describe(chain,"APPLICATION1",proxyCount.fetch_add(1));}catch(...){}return original1(chain,sync,flags,parameters);}
p5rvr::Presentation observe(IDXGISwapChain* chain,uint64_t frame,UINT flags){try{describe(chain,"NATIVE_RECORDER",nativeCount.fetch_add(1));}catch(...){}return originalObserve(chain,frame,flags);}
}
extern "C" __declspec(dllexport) DWORD WINAPI P5RDebugStart(void*){
 if(started.exchange(true))return 0;
 if(!p5rvr::init_log(self)||!p5rvr::validated_host())return 1;
 if(wcstoul(setting(L"Pid").c_str(),nullptr,10)!=GetCurrentProcessId())return 2;
 const auto core=GetModuleHandleW(L"P5R_VR.dll");wchar_t corePath[32768]{};
 if(!core||!GetModuleFileNameW(core,corePath,32768)||sha(corePath)!=setting(L"CoreSha256"))return 3;
 const auto base=reinterpret_cast<uintptr_t>(core);
 const auto observeTarget=core_function(base,L"PresentRva",L"PresentPrefix");if(!observeTarget)return 4;
 const auto instance=GetModuleHandleW(nullptr);WNDCLASSW wc{};wc.lpfnWndProc=DefWindowProcW;wc.hInstance=instance;wc.lpszClassName=L"P5RVrPresentationProbe";
 if(!RegisterClassW(&wc)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)return 5;
 auto window=CreateWindowW(wc.lpszClassName,L"Owned presentation probe",WS_OVERLAPPEDWINDOW,0,0,64,64,nullptr,nullptr,instance,nullptr);if(!window)return 5;
 struct Window{HWND value;~Window(){DestroyWindow(value);}}owned{window};
 DXGI_SWAP_CHAIN_DESC desc{};desc.BufferDesc.Width=desc.BufferDesc.Height=64;desc.BufferDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;desc.BufferCount=1;desc.OutputWindow=window;desc.Windowed=TRUE;
 Microsoft::WRL::ComPtr<IDXGISwapChain> chain;Microsoft::WRL::ComPtr<ID3D11Device> device;Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
 if(FAILED(D3D11CreateDeviceAndSwapChain(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&desc,&chain,&device,nullptr,&context)))return 6;
 auto table=*reinterpret_cast<void***>(chain.Get());HMODULE owner{};wchar_t ownerPath[32768]{};
 if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCWSTR>(table[8]),&owner)||!GetModuleFileNameW(owner,ownerPath,32768))return 7;
 wchar_t gamePath[32768]{},systemPath[MAX_PATH]{};if(!GetModuleFileNameW(nullptr,gamePath,32768)||!GetSystemDirectoryW(systemPath,MAX_PATH))return 8;auto expected=std::filesystem::path(gamePath).parent_path()/L"dxgi.dll";auto native=std::filesystem::path(systemPath)/L"dxgi.dll";expected.make_preferred();native.make_preferred();if(_wcsicmp(ownerPath,expected.c_str())&&_wcsicmp(ownerPath,native.c_str()))return 8;
 Microsoft::WRL::ComPtr<IDXGISwapChain1> chain1;chain.As(&chain1);void* extra=chain1?(*reinterpret_cast<void***>(chain1.Get()))[22]:nullptr;
 HMODULE pinned{};if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&P5RDebugStart),&pinned))return 9;
 const auto status=MH_Initialize();if(status!=MH_OK&&status!=MH_ERROR_ALREADY_INITIALIZED)return 10;
 const bool a=MH_CreateHook(table[8],reinterpret_cast<void*>(&present),reinterpret_cast<void**>(&original))==MH_OK;
 const bool b=!extra||MH_CreateHook(extra,reinterpret_cast<void*>(&present1),reinterpret_cast<void**>(&original1))==MH_OK;
 const bool c=MH_CreateHook(reinterpret_cast<void*>(observeTarget),reinterpret_cast<void*>(&observe),reinterpret_cast<void**>(&originalObserve))==MH_OK;
 if(!a||!b||!c){if(a)MH_RemoveHook(table[8]);if(extra&&b)MH_RemoveHook(extra);if(c)MH_RemoveHook(reinterpret_cast<void*>(observeTarget));return 11;}
 bool ok=MH_QueueEnableHook(table[8])==MH_OK;if(extra)ok=(MH_QueueEnableHook(extra)==MH_OK)&&ok;ok=(MH_QueueEnableHook(reinterpret_cast<void*>(observeTarget))==MH_OK)&&ok;ok=(MH_ApplyQueued()==MH_OK)&&ok;
 if(!ok){MH_DisableHook(table[8]);if(extra)MH_DisableHook(extra);MH_DisableHook(reinterpret_cast<void*>(observeTarget));return 12;}
 p5rvr::log("PRESENTATION_PROBE installed proxy_present=%p native_observer=%p mode=METADATA_ONLY",table[8],reinterpret_cast<void*>(observeTarget));return 0;
}
BOOL WINAPI DllMain(HINSTANCE module,DWORD reason,LPVOID){if(reason==DLL_PROCESS_ATTACH){self=module;DisableThreadLibraryCalls(module);}return TRUE;}

extern "C" __declspec(dllexport) DWORD WINAPI P5RPresentationSites(void** output){void* sites[]={reinterpret_cast<void*>(&observe),reinterpret_cast<void*>(&present),reinterpret_cast<void*>(&present1)};return p5rvr::safe_copy(output,sites,sizeof(sites))?0:ERROR_INVALID_PARAMETER;}
