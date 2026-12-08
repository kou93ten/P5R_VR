#include "src/upscaling/fsr_settings.h"
#include <windows.h>
#include <cwctype>
namespace p5rvr {
namespace {std::wstring token(const std::filesystem::path& path,const wchar_t* section,const wchar_t* key,const wchar_t* fallback){wchar_t text[128]{};const auto n=GetPrivateProfileStringW(section,key,fallback,text,128,path.c_str());if(n>=127)throw std::invalid_argument("FSR setting too long");std::wstring result(text);for(auto& c:result)c=wchar_t(std::towlower(c));return result;}}
FsrPreferences read_fsr_preferences(const std::filesystem::path& file){const auto path=std::filesystem::absolute(file);FsrPreferences result;const auto method=token(path,L"Upscaling",L"Method",L"Native");if(method==L"fsr3.1")result.enabled=true;else if(method!=L"native"&&method!=L"dlss")throw std::invalid_argument("Upscaling Method must be Native, DLSS or FSR3.1");
    const auto q=token(path,L"FSR",L"Quality",L"Quality");if(q==L"quality")result.options.quality=FsrD3D11::Quality::Quality;else if(q==L"balanced")result.options.quality=FsrD3D11::Quality::Balanced;else if(q==L"performance")result.options.quality=FsrD3D11::Quality::Performance;else if(q==L"ultraperformance")result.options.quality=FsrD3D11::Quality::UltraPerformance;else if(q==L"nativeaa")result.options.quality=FsrD3D11::Quality::NativeAA;else throw std::invalid_argument("Unknown FSR Quality");
    const auto sharpen=token(path,L"FSR",L"Sharpening",L"true");if(sharpen==L"true"||sharpen==L"1")result.options.sharpening=true;else if(sharpen==L"false"||sharpen==L"0")result.options.sharpening=false;else throw std::invalid_argument("FSR Sharpening must be true or false");const auto sharpness=token(path,L"FSR",L"Sharpness",L"0.2");wchar_t* end{};result.options.sharpness=wcstof(sharpness.c_str(),&end);if(end==sharpness.c_str()||!end||*end||!std::isfinite(result.options.sharpness)||result.options.sharpness<0||result.options.sharpness>1)throw std::invalid_argument("FSR Sharpness must be in [0,1]");return result;
}
}
