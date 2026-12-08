#pragma once
#include "third_party/openxr/include/openxr/openxr.h"

namespace p5rvr::xr_compat {
inline constexpr const char* viewChangeExtension="XR_EXT_view_configuration_views_change";
inline constexpr auto viewChangeType=static_cast<XrStructureType>(1000839000);
struct ViewChangeEvent {XrStructureType type;const void* next;XrSystemId systemId;XrViewConfigurationType viewConfigurationType;};
}
