#include "src/renderer/shared/diagnostics.h"
#include <bcrypt.h>
#include <cstdio>
#include <cstdarg>
#include <vector>
#include <array>
#include <string>
#include <mutex>
#include <cstring>
#include <cmath>
#include <share.h>
namespace p5rvr {
uintptr_t game_base{};
static std::filesystem::path directory;
static FILE* output{};
static std::mutex logMutex;
namespace {
thread_local unsigned logBatchDepth{};
thread_local std::array<char,65536> logBatchBytes;
thread_local size_t logBatchUsed{};
void flush_log_batch() noexcept {
    if(!logBatchUsed)return;
    try{std::scoped_lock lock(logMutex);if(output){fwrite(logBatchBytes.data(),1,logBatchUsed,output);fflush(output);}}catch(...){}
    logBatchUsed=0;
}
}
LogBatch::LogBatch(bool enabled) noexcept:enabled_(enabled){if(enabled_)++logBatchDepth;}
LogBatch::~LogBatch() noexcept{if(enabled_&&!--logBatchDepth)flush_log_batch();}
std::filesystem::path module_dir() { return directory; }
bool init_log(HMODULE self) {
    wchar_t path[32768]{};
    if (!GetModuleFileNameW(self,path,32768)) return false;
    directory=std::filesystem::path(path).parent_path();
    std::error_code ec;
    std::filesystem::create_directories(directory/L"logs",ec);
    output=_wfsopen((directory/L"logs"/L"diagnostic.log").c_str(),L"a",_SH_DENYNO);
    return output!=nullptr;
}
void close_log() {
    std::scoped_lock lock(logMutex);
    if (output) {fclose(output); output=nullptr;}
}
void log(const char* fmt, ...) {
    if(logBatchDepth){
        char row[8192];LARGE_INTEGER q{};QueryPerformanceCounter(&q);
        const int prefix=snprintf(row,sizeof(row),"[%lld][%lu] ",q.QuadPart,GetCurrentThreadId());
        va_list args;va_start(args,fmt);const int count=vsnprintf(row+prefix,sizeof(row)-prefix,fmt,args);va_end(args);
        if(prefix>0&&count>=0&&size_t(prefix)+size_t(count)+1<=sizeof(row)){
            const size_t bytes=size_t(prefix)+size_t(count);row[bytes]='\n';
            if(bytes+1>logBatchBytes.size()-logBatchUsed)flush_log_batch();
            memcpy(logBatchBytes.data()+logBatchUsed,row,bytes+1);logBatchUsed+=bytes+1;return;
        }
        flush_log_batch();
    }
    std::scoped_lock lock(logMutex);
    if (!output) return;
    LARGE_INTEGER q{}; QueryPerformanceCounter(&q);
    fprintf(output,"[%lld][%lu] ",q.QuadPart,GetCurrentThreadId());
    va_list args; va_start(args,fmt); vfprintf(output,fmt,args); va_end(args);
    fputc('\n',output); fflush(output);
}
bool safe_copy(void* dst,const void* src,size_t bytes) noexcept {
    __try { memcpy(dst,src,bytes); return true; }
    __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static std::string file_sha256(const wchar_t* path) {
    BCRYPT_ALG_HANDLE alg{}; BCRYPT_HASH_HANDLE hash{};
    if (BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0) return {};
    DWORD objSize{},got{};
    if (BCryptGetProperty(alg,BCRYPT_OBJECT_LENGTH,reinterpret_cast<PUCHAR>(&objSize),sizeof(objSize),&got,0)<0) {
        BCryptCloseAlgorithmProvider(alg,0); return {};
    }
    std::vector<UCHAR> object(objSize),buffer(65536);
    if (BCryptCreateHash(alg,&hash,object.data(),objSize,nullptr,0,0)<0) {
        BCryptCloseAlgorithmProvider(alg,0); return {};
    }
    HANDLE file=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr);
    bool ok=file!=INVALID_HANDLE_VALUE;
    while (ok) {
        DWORD read{};
        if (!ReadFile(file,buffer.data(),DWORD(buffer.size()),&read,nullptr)) {ok=false;break;}
        if (!read) break;
        ok=BCryptHashData(hash,buffer.data(),read,0)>=0;
    }
    if (file!=INVALID_HANDLE_VALUE) CloseHandle(file);
    std::array<UCHAR,32> digest{};
    ok=ok && BCryptFinishHash(hash,digest.data(),DWORD(digest.size()),0)>=0;
    BCryptDestroyHash(hash); BCryptCloseAlgorithmProvider(alg,0);
    if (!ok) return {};
    char hex[65]{}; for (size_t i=0;i<digest.size();++i) sprintf_s(hex+2*i,3,"%02x",digest[i]);
    return hex;
}
bool validated_host() {
    wchar_t path[32768]{};
    GetModuleFileNameW(nullptr,path,32768);
    if (_wcsicmp(std::filesystem::path(path).filename().c_str(),L"P5R.exe")) return false;
    const auto sha=file_sha256(path);
    log("HOST path=%ls sha256=%s",path,sha.c_str());
    if (sha!="5d9e18c383700302d029c947ddf8c811ba6afa47e60ec1afa0554d452bdc0cbf") return false;
    game_base=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const unsigned char signature[]={0x48,0x8d,0x1d,0xf9,0x31,0x3b,0x02};
    std::array<unsigned char,sizeof(signature)> observed{};
    if (!safe_copy(observed.data(),reinterpret_cast<void*>(game_base+0x17b1b0),observed.size()) ||
        memcmp(observed.data(),signature,sizeof(signature))) return false;
    log("PROFILE accepted base=%p coordinator_table_reference_verified=YES game_mutations=DISABLED",reinterpret_cast<void*>(game_base));
    return true;
}
void observe_cameras() {

    std::array<uintptr_t,2> nodes{};
    if (!safe_copy(nodes.data(),reinterpret_cast<void*>(game_base+0x252e3b0),sizeof(nodes))) return;
    for (size_t slot=0;slot<nodes.size();++slot) {
        uintptr_t source{};
        if (!nodes[slot] || !safe_copy(&source,reinterpret_cast<void*>(nodes[slot]+0x10),sizeof(source)) || !source) continue;
        std::array<unsigned char,0x1c0> bytes{};
        if (!safe_copy(bytes.data(),reinterpret_cast<void*>(source),bytes.size())) continue;
        float view[16],proj[16],inputs[4];
        memcpy(view,bytes.data()+0x20,sizeof(view)); memcpy(proj,bytes.data()+0x60,sizeof(proj));
        memcpy(inputs,bytes.data()+0x1a0,sizeof(inputs));
        bool valid=true;
        for (float f:view) valid=valid && std::isfinite(f);
        for (float f:inputs) valid=valid && std::isfinite(f);
        log("CAMERA slot=%zu node=%p source=%p finite=%d near=%.6g far=%.6g fov_degrees=%.6g aspect=%.7g projection_m00=%.7g m11=%.7g m22=%.7g m23=%.7g m32=%.7g view=[%.7g,%.7g,%.7g,%.7g,%.7g,%.7g,%.7g,%.7g,%.7g,%.7g,%.7g,%.7g,%.7g,%.7g,%.7g,%.7g] mode=UNCLASSIFIED sampling=NONATOMIC_READ_ONLY",
            slot,reinterpret_cast<void*>(nodes[slot]),reinterpret_cast<void*>(source),valid,inputs[0],inputs[1],inputs[2],inputs[3],proj[0],proj[5],proj[10],proj[11],proj[14],
            view[0],view[1],view[2],view[3],view[4],view[5],view[6],view[7],view[8],view[9],view[10],view[11],view[12],view[13],view[14],view[15]);
    }
}
}
