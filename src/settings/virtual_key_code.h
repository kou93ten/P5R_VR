#pragma once
#include <windows.h>
#include <cstdint>
#include <cwchar>
#include <cwctype>
#include <stdexcept>
#include <string>

namespace p5rvr {
inline uint32_t virtual_key_code(const std::wstring& name){
    struct Key{const wchar_t* name;uint32_t code;};
    static constexpr Key keys[]{
#define P5R_VIRTUAL_KEY(key) {L"" #key,key},
#include "src/settings/virtual_key_names.inc"
#undef P5R_VIRTUAL_KEY
    };
    for(const auto& key:keys)if(!_wcsicmp(name.c_str(),key.name))return key.code;
    throw std::invalid_argument("VR key bindings must be a Microsoft virtual-key constant name, for example VK_F2");
}
inline uint32_t first_person_virtual_key_code(const std::wstring& name){
    if(name.size()==4&&!_wcsnicmp(name.c_str(),L"VK_",3)){
        const auto c=static_cast<wchar_t>(towupper(name[3]));
        if((c>=L'A'&&c<=L'Z')||(c>=L'0'&&c<=L'9'))return uint32_t(c);
    }
    return virtual_key_code(name);
}
}
