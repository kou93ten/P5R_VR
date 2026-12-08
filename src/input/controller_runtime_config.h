#pragma once
#include "src/openxr/xr_runtime.h"
namespace p5rvr {
inline XrRuntime::Config game_controller_config(XrRuntime::Config config){
    auto core=GetModuleHandleW(L"P5R_VR.dll");if(!core)return config;
    auto get=reinterpret_cast<controllers::GetSettings>(GetProcAddress(core,"P5RVRGetControllerSettings"));
    auto publish=reinterpret_cast<controllers::Publish>(GetProcAddress(core,"P5RVRSubmitControllerState"));
    if(get&&publish&&get(&config.controllerSettings)==ERROR_SUCCESS){config.controllerSink=publish;config.controllerRumble=reinterpret_cast<controllers::GetRumble>(GetProcAddress(core,"P5RVRGetControllerRumble"));config.controllerReport=reinterpret_cast<controllers::Report>(GetProcAddress(core,"P5RVRReportControllerStatus"));}
    return config;
}
}
