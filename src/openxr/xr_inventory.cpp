#include "src/renderer/shared/diagnostics.h"
#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#define XR_NO_PROTOTYPES
#include <d3d11.h>
#include "third_party/openxr/include/openxr/openxr.h"
#include "third_party/openxr/include/openxr/openxr_platform.h"
#include <vector>
#include <cstring>
namespace p5rvr {
void inventory_xr() {

    HMODULE loader=GetModuleHandleW(L"openxr_loader.dll");
    if (!loader) {
        wchar_t exe[32768]{}; GetModuleFileNameW(nullptr,exe,32768);
        const auto path=std::filesystem::path(exe).parent_path()/L"openxr_loader.dll";
        loader=LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    }
    if (!loader) {log("XR inventory unavailable loader_error=%lu",GetLastError());return;}
    auto get=reinterpret_cast<PFN_xrGetInstanceProcAddr>(GetProcAddress(loader,"xrGetInstanceProcAddr"));
    if (!get) {log("XR inventory missing xrGetInstanceProcAddr");return;}
    PFN_xrEnumerateInstanceExtensionProperties enumerate{};
    PFN_xrCreateInstance create{};
    get(XR_NULL_HANDLE,"xrEnumerateInstanceExtensionProperties",reinterpret_cast<PFN_xrVoidFunction*>(&enumerate));
    get(XR_NULL_HANDLE,"xrCreateInstance",reinterpret_cast<PFN_xrVoidFunction*>(&create));
    if (!enumerate || !create) return;
    uint32_t count{}; auto result=enumerate(nullptr,0,&count,nullptr);
    if (XR_FAILED(result)) {log("XR enumerate_extensions result=%d",result);return;}
    std::vector<XrExtensionProperties> extensions(count,{XR_TYPE_EXTENSION_PROPERTIES});
    result=enumerate(nullptr,count,&count,extensions.data());
    if (XR_FAILED(result)) return;
    bool supported=false;
    for (const auto& e:extensions) if (!strcmp(e.extensionName,XR_KHR_D3D11_ENABLE_EXTENSION_NAME)) supported=true;
    if (!supported) {log("XR D3D11 extension unavailable");return;}
    const char* requested[]={XR_KHR_D3D11_ENABLE_EXTENSION_NAME};
    XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};
    strcpy_s(ci.applicationInfo.applicationName,"P5R VR Observer"); ci.applicationInfo.apiVersion=XR_MAKE_VERSION(1,0,0);
    ci.enabledExtensionCount=1; ci.enabledExtensionNames=requested;
    XrInstance instance{}; result=create(&ci,&instance);
    if (XR_FAILED(result)) {log("XR create_instance result=%d",result);return;}
    PFN_xrDestroyInstance destroy{}; PFN_xrGetSystem system{}; PFN_xrGetInstanceProperties properties{};
    PFN_xrGetD3D11GraphicsRequirementsKHR requirements{}; PFN_xrEnumerateViewConfigurationViews views{};
    get(instance,"xrDestroyInstance",reinterpret_cast<PFN_xrVoidFunction*>(&destroy));
    get(instance,"xrGetSystem",reinterpret_cast<PFN_xrVoidFunction*>(&system));
    get(instance,"xrGetInstanceProperties",reinterpret_cast<PFN_xrVoidFunction*>(&properties));
    get(instance,"xrGetD3D11GraphicsRequirementsKHR",reinterpret_cast<PFN_xrVoidFunction*>(&requirements));
    get(instance,"xrEnumerateViewConfigurationViews",reinterpret_cast<PFN_xrVoidFunction*>(&views));
    if (destroy && system && properties && requirements && views) {
        XrInstanceProperties ip{XR_TYPE_INSTANCE_PROPERTIES}; properties(instance,&ip);
        log("XR runtime=%s version=%llu session_created=NO",ip.runtimeName,ip.runtimeVersion);
        XrSystemGetInfo si{XR_TYPE_SYSTEM_GET_INFO}; si.formFactor=XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
        XrSystemId id{}; result=system(instance,&si,&id);
        if (XR_SUCCEEDED(result)) {
            XrGraphicsRequirementsD3D11KHR req{XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR};
            result=requirements(instance,id,&req);
            log("XR graphics_requirements result=%d adapter_luid=%08lx:%08lx min_feature_level=0x%x",result,static_cast<unsigned long>(req.adapterLuid.HighPart),req.adapterLuid.LowPart,req.minFeatureLevel);
            count=0; result=views(instance,id,XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,0,&count,nullptr);
            if (XR_SUCCEEDED(result) && count>0 && count<=16) {
                std::vector<XrViewConfigurationView> configs(count,{XR_TYPE_VIEW_CONFIGURATION_VIEW});
                result=views(instance,id,XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,count,&count,configs.data());
                if (XR_SUCCEEDED(result)) for (uint32_t i=0;i<count;++i) {
                    const auto& v=configs[i];
                    log("XR eye=%u recommended=%ux%u max=%ux%u samples=%u max_samples=%u",i,v.recommendedImageRectWidth,v.recommendedImageRectHeight,v.maxImageRectWidth,v.maxImageRectHeight,v.recommendedSwapchainSampleCount,v.maxSwapchainSampleCount);
                }
            }
        } else log("XR get_system result=%d headset_may_be_unavailable=YES",result);
    }
    if (destroy) destroy(instance);
}
}
