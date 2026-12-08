#include "src/upscaling/dlss_settings.h"
#include <cwctype>
#include <stdexcept>
#include <windows.h>
namespace p5rvr {
namespace {
std::wstring token(const std::filesystem::path &path, const wchar_t *section,
                   const wchar_t *key, const wchar_t *fallback) {
  wchar_t text[128]{};
  const auto count = GetPrivateProfileStringW(
      section, key, fallback, text, DWORD(std::size(text)), path.c_str());
  if (count >= std::size(text) - 1)
    throw std::invalid_argument("DLSS setting exceeds maximum length");
  std::wstring value(text);
  for (auto &letter : value)
    letter = wchar_t(std::towlower(letter));
  return value;
}
}
DlssPreferences read_dlss_preferences(const std::filesystem::path &ini) {
  const auto path = std::filesystem::absolute(ini);
  DlssPreferences result;
  const auto method = token(path, L"Upscaling", L"Method", L"Native");
  if (method == L"dlss")
    result.enabled = true;
  else if (method != L"native")
    throw std::invalid_argument(
        "Upscaling Method must be Native or DLSS in this provider");
  const auto mode = token(path, L"DLSS", L"Quality", L"Quality");
  if (mode == L"quality")
    result.options.quality = DlssD3D11::Quality::Quality;
  else if (mode == L"balanced")
    result.options.quality = DlssD3D11::Quality::Balanced;
  else if (mode == L"performance")
    result.options.quality = DlssD3D11::Quality::Performance;
  else if (mode == L"ultraperformance")
    result.options.quality = DlssD3D11::Quality::UltraPerformance;
  else if (mode == L"dlaa")
    result.options.quality = DlssD3D11::Quality::DLAA;
  else
    throw std::invalid_argument("Unknown DLSS Quality setting");
  const auto model = token(path, L"DLSS", L"ModelPreset", L"Default");
  if (model == L"default")
    result.options.preset = DlssD3D11::Preset::Default;
  else if (model == L"j")
    result.options.preset = DlssD3D11::Preset::J;
  else if (model == L"k")
    result.options.preset = DlssD3D11::Preset::K;
  else if (model == L"l")
    result.options.preset = DlssD3D11::Preset::L;
  else if (model == L"m")
    result.options.preset = DlssD3D11::Preset::M;
  else
    throw std::invalid_argument("Unknown DLSS ModelPreset setting");
  return result;
}
}
