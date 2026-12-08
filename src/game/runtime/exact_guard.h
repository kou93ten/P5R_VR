#pragma once
#include "src/renderer/shared/diagnostics.h"
#include <bcrypt.h>
#include <array>
#include <cstdio>
#include <string>
namespace exact_guard {
inline std::wstring sha(const wchar_t* path){
    BCRYPT_ALG_HANDLE alg{};BCRYPT_HASH_HANDLE hash{};
    if(BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)return {};
    if(BCryptCreateHash(alg,&hash,nullptr,0,nullptr,0,0)<0){BCryptCloseAlgorithmProvider(alg,0);return {};}
    FILE* file{};_wfopen_s(&file,path,L"rb");bool ok=file!=nullptr;std::array<unsigned char,65536> bytes{};
    if(file){for(;;){const auto n=fread(bytes.data(),1,bytes.size(),file);if(n&&BCryptHashData(hash,bytes.data(),ULONG(n),0)<0){ok=false;break;}if(n<bytes.size()){ok=ok&&!ferror(file);break;}}fclose(file);}
    std::array<unsigned char,32> digest{};ok=ok&&BCryptFinishHash(hash,digest.data(),ULONG(digest.size()),0)>=0;
    BCryptDestroyHash(hash);BCryptCloseAlgorithmProvider(alg,0);if(!ok)return {};
    std::wstring result;constexpr wchar_t chars[]=L"0123456789abcdef";for(auto b:digest){result+=chars[b>>4];result+=chars[b&15];}return result;
}
inline bool executable(HMODULE module,uintptr_t address){
    const auto base=reinterpret_cast<uintptr_t>(module);IMAGE_DOS_HEADER dos{};IMAGE_NT_HEADERS64 nt{};
    if(!p5rvr::safe_copy(&dos,module,sizeof(dos))||dos.e_magic!=IMAGE_DOS_SIGNATURE||dos.e_lfanew<=0||dos.e_lfanew>0x100000)return false;
    if(!p5rvr::safe_copy(&nt,reinterpret_cast<void*>(base+dos.e_lfanew),sizeof(nt))||nt.Signature!=IMAGE_NT_SIGNATURE||nt.FileHeader.Machine!=IMAGE_FILE_MACHINE_AMD64||nt.FileHeader.NumberOfSections>96)return false;
    const auto sections=base+dos.e_lfanew+24+nt.FileHeader.SizeOfOptionalHeader;
    for(unsigned i=0;i<nt.FileHeader.NumberOfSections;++i){IMAGE_SECTION_HEADER section{};
        if(!p5rvr::safe_copy(&section,reinterpret_cast<void*>(sections+i*sizeof(section)),sizeof(section)))return false;
        const auto start=base+section.VirtualAddress;
        if((section.Characteristics&IMAGE_SCN_MEM_EXECUTE)&&address>=start&&address+16>=address&&address+16<=start+section.Misc.VirtualSize)return true;
    }return false;
}
inline bool matches(HMODULE module,uintptr_t address,const std::wstring& expected){
    if(expected.size()!=32||!executable(module,address))return false;
    std::array<unsigned char,16> bytes{};if(!p5rvr::safe_copy(bytes.data(),reinterpret_cast<void*>(address),bytes.size()))return false;
    constexpr wchar_t chars[]=L"0123456789abcdef";
    for(size_t i=0;i<bytes.size();++i)if(expected[i*2]!=chars[bytes[i]>>4]||expected[i*2+1]!=chars[bytes[i]&15])return false;
    return true;
}
inline uintptr_t integer(const std::wstring& value){wchar_t* end{};const auto n=wcstoull(value.c_str(),&end,0);return end&&end!=value.c_str()&&!*end?uintptr_t(n):0;}
}
