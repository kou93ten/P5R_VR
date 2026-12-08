#include "src/settings/launch_render_settings.h"
#include "src/settings/virtual_key_code.h"
#include <algorithm>
#include <cmath>
#include <cwctype>
#include <cwchar>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <charconv>
#include <limits>

namespace p5rvr {
namespace {
std::wstring token(const std::filesystem::path& path,const wchar_t* section,const wchar_t* key,const wchar_t* fallback) {
    wchar_t value[128]{};
    const auto length=GetPrivateProfileStringW(section,key,fallback,value,128,path.c_str());
    if(length>=127)throw std::invalid_argument("Render setting exceeds maximum length");
    std::wstring result(value);

    result.erase(result.find_first_of(L";#")==result.npos?result.size():result.find_first_of(L";#"));
    const auto first=result.find_first_not_of(L" \t\r\n");
    result=first==result.npos?L"":result.substr(first,result.find_last_not_of(L" \t\r\n")-first+1);
    std::transform(result.begin(),result.end(),result.begin(),[](wchar_t c){return wchar_t(std::towlower(c));});
    return result;
}
uint32_t choice(const std::wstring& value,std::initializer_list<const wchar_t*> values,const char* error) {
    uint32_t index{};for(const auto* candidate:values){if(value==candidate)return index;++index;}
    throw std::invalid_argument(error);
}
}
uint32_t read_mono_stereo_toggle_key(const std::filesystem::path& path){return virtual_key_code(token(std::filesystem::absolute(path),L"VR",L"MonoStereoToggleKey",L"VK_F3"));}
LaunchRenderSettings read_launch_render_settings(const std::filesystem::path& file) {
    const auto path=std::filesystem::absolute(file);LaunchRenderSettings result;
    result.vrEnabled=choice(token(path,L"VR",L"Enabled",L"true"),{L"false",L"true",L"0",L"1"},"VR.Enabled must be true or false")%2;
    result.monoStereoToggleKey=read_mono_stereo_toggle_key(path);
    result.recenterKey=virtual_key_code(token(path,L"VR",L"RecenterKey",L"VK_F2"));
    result.alternateEyeRendering=choice(token(path,L"VR",L"AlternateEyeRendering",L"false"),{L"false",L"true",L"0",L"1"},"VR.AlternateEyeRendering must be true or false")%2;
    result.alternateEyeBlackFrames=choice(token(path,L"VR",L"AlternateEyeBlackFrames",L"false"),{L"false",L"true",L"0",L"1"},"VR.AlternateEyeBlackFrames must be true or false")%2;
    const auto percent=token(path,L"Rendering",L"OpenXRRenderPercent",L"70");
    if(percent.empty()||percent.size()>3||!std::all_of(percent.begin(),percent.end(),[](wchar_t c){return c>=L'0'&&c<=L'9';}))
        throw std::invalid_argument("Rendering.OpenXRRenderPercent must be an integer from 10 to 200");
    result.openxrRenderPercent=uint32_t(std::stoul(percent));
    if(result.openxrRenderPercent<10||result.openxrRenderPercent>200)
        throw std::invalid_argument("Rendering.OpenXRRenderPercent must be from 10 to 200");
    result.upscaler=RenderUpscaler(choice(token(path,L"Upscaling",L"Method",L"Native"),{L"native",L"dlss",L"fsr3.1"},"Upscaling.Method must be Native, DLSS or FSR3.1"));
    result.dlssQuality=RenderDlssQuality(choice(token(path,L"DLSS",L"Quality",L"Quality"),{L"quality",L"balanced",L"performance",L"ultraperformance",L"dlaa"},"Unknown DLSS.Quality"));
    result.dlssPreset=RenderDlssPreset(choice(token(path,L"DLSS",L"ModelPreset",L"Default"),{L"default",L"j",L"k",L"l",L"m"},"Unknown DLSS.ModelPreset"));
    result.fsrQuality=RenderFsrQuality(choice(token(path,L"FSR",L"Quality",L"Balanced"),{L"nativeaa",L"quality",L"balanced",L"performance",L"ultraperformance"},"Unknown FSR.Quality"));
    result.fsrSharpening=choice(token(path,L"FSR",L"Sharpening",L"true"),{L"false",L"true",L"0",L"1"},"FSR.Sharpening must be true or false")%2;
    const auto sharpness=token(path,L"FSR",L"Sharpness",L"0.2");wchar_t* end{};result.fsrSharpness=std::wcstof(sharpness.c_str(),&end);
    if(end==sharpness.c_str()||!end||*end||!std::isfinite(result.fsrSharpness)||result.fsrSharpness<0||result.fsrSharpness>1)
        throw std::invalid_argument("FSR.Sharpness must be from 0 to 1");
    result.uiAnchor=RenderUiAnchor(choice(token(path,L"UI",L"Anchor",L"GameCamera"),{L"gamecamera",L"head"},"UI.Anchor must be GameCamera or Head"));
    try{
        result.experimentalFgBackend=FrameGenerationBackend(choice(token(path,L"Experimental.FrameGeneration",L"Backend",L"DLSS"),{L"dlss",L"fsr3.1"},"Experimental FG.Backend must be DLSS or FSR3.1"));
        result.experimentalFgEnabled=choice(token(path,L"Experimental.FrameGeneration",L"Enabled",L"false"),{L"false",L"true",L"0",L"1"},"Experimental FG.Enabled must be true or false")%2;
        result.experimentalFgAutoGameFrameLimit=choice(token(path,L"Experimental.FrameGeneration",L"AutoGameFrameLimit",L"true"),{L"false",L"true",L"0",L"1"},"Experimental FG.AutoGameFrameLimit must be true or false")%2;
        auto value=token(path,L"Experimental.FrameGeneration",L"Multiplier",L"2");
        if(value.starts_with(L'x'))value.erase(0,1);else if(value.ends_with(L'x'))value.pop_back();
        if(value.empty()||!std::all_of(value.begin(),value.end(),[](wchar_t c){return c>=L'0'&&c<=L'9';}))throw std::invalid_argument("Invalid experimental FG multiplier");
        uint32_t multiplier{};const std::string digits(value.begin(),value.end());const auto parsed=std::from_chars(digits.data(),digits.data()+digits.size(),multiplier);
        if(parsed.ec==std::errc::result_out_of_range)multiplier=UINT32_MAX;
        if(multiplier<2)throw std::invalid_argument("Experimental FG multiplier must be at least 2");
        result.experimentalFgMultiplier=multiplier;
    }catch(const std::exception&){result.experimentalFgEnabled=0;result.experimentalFgInvalid=1;}
    return result;
}
}
