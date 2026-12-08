#include "src/host/shader_capture.h"
#include "src/renderer/shared/diagnostics.h"
#include "src/renderer/shared/trace_queue.h"
#include "src/renderer/shared/native_d3d11.h"
#include "src/renderer/shared/hook_lock.h"
#include "src/renderer/shared/dxbc_signature.h"
#include "src/renderer/shared/vertex_fetch.h"
#include "src/renderer/shared/input_layout_declaration.h"
#include "third_party/minhook/include/MinHook.h"
#include <bcrypt.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <wrl/client.h>
#include <share.h>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>
#include <unordered_set>
#include <type_traits>
using Microsoft::WRL::ComPtr;
namespace p5rvr {
namespace {
constexpr GUID factsGuid{0x0cfbe922,0x9071,0x43ed,{0xb7,0x0b,0x79,0xaf,0xc4,0xdd,0x26,0x65}};
constexpr size_t budget=64*1024*1024,maxShader=8*1024*1024;
struct Job{ShaderFacts facts{};std::vector<unsigned char> bytes;};
trace::TraceQueue<Job*,16384> jobs;
std::atomic<size_t> outstanding{};
std::atomic<uint64_t> lost{};
std::mutex setupLock,archiveLock,scheduleLock;
std::atomic<HANDLE> archiveThread{},archiveWake{},archiveStop{};
std::atomic<bool> archiveStopping{},archiveFault{};
std::atomic<uint64_t> queued{},deduplicated{},enqueueRejected{},metadataAttached{},archiveFailed{},pending{};
std::unordered_set<std::string> scheduled;
#ifdef P5RVR_TRACE_TESTING
std::atomic<bool> rejectNextArchive{},rejectNextSnapshot{};
#endif
SRWLOCK factsLock=SRWLOCK_INIT;
BCRYPT_ALG_HANDLE algorithm{};
std::atomic<FILE*> catalog{};
std::filesystem::path directory;
std::unordered_set<std::string> written;
struct Slot {void* target{};void* original{};bool runtime{};};
std::array<std::array<Slot,8>,3> slots;
std::array<Slot,8> layoutSlots;
constexpr GUID layoutGuid{0x8d7b4ea1,0x1075,0x4fd2,{0x87,0x4a,0x65,0x31,0xa2,0x8b,0x40,0xf9}};
using DeviceFn=decltype(&D3D11CreateDevice);
using DeviceChainFn=decltype(&D3D11CreateDeviceAndSwapChain);
DeviceFn originalDevice{};DeviceChainFn originalDeviceChain{};
std::atomic<bool> factorySeen{};
thread_local unsigned factoryDepth{};
void created_device(HRESULT result,ID3D11Device** output,ID3D11DeviceContext** context,bool outermost) noexcept {
    if(FAILED(result)||!capture_enabled.load())return;
    try{
        ComPtr<ID3D11Device> device;
        if(output&&*output)device=*output;else if(context&&*context)(*context)->GetDevice(&device);
        if(device){if(!install_shader_capture(device.Get()))log("SHADER_FACTORY native/proxy capture partial");if(outermost)factorySeen.store(true,std::memory_order_release);}
    }catch(...){log("SHADER_FACTORY observation failed; original result preserved");}
}
HRESULT WINAPI created_device_only(IDXGIAdapter* adapter,D3D_DRIVER_TYPE type,HMODULE software,UINT flags,const D3D_FEATURE_LEVEL* levels,
    UINT count,UINT sdk,ID3D11Device** device,D3D_FEATURE_LEVEL* level,ID3D11DeviceContext** context){
    ++factoryDepth;const auto result=originalDevice(adapter,type,software,flags,levels,count,sdk,device,level,context);--factoryDepth;created_device(result,device,context,factoryDepth==0);return result;
}
HRESULT WINAPI created_device_chain(IDXGIAdapter* adapter,D3D_DRIVER_TYPE type,HMODULE software,UINT flags,const D3D_FEATURE_LEVEL* levels,
    UINT count,UINT sdk,const DXGI_SWAP_CHAIN_DESC* desc,IDXGISwapChain** chain,ID3D11Device** device,D3D_FEATURE_LEVEL* level,ID3D11DeviceContext** context){
    ++factoryDepth;const auto result=originalDeviceChain(adapter,type,software,flags,levels,count,sdk,desc,chain,device,level,context);--factoryDepth;created_device(result,device,context,factoryDepth==0);return result;
}
std::string hex(const unsigned char* data,size_t count){std::string s(count*2,'0');constexpr char chars[]="0123456789abcdef";for(size_t i=0;i<count;++i){s[i*2]=chars[data[i]>>4];s[i*2+1]=chars[data[i]&15];}return s;}
bool hash(const void* data,size_t bytes,std::array<unsigned char,32>& digest){return algorithm&&bytes<=0xffffffffu&&BCryptHash(algorithm,nullptr,0,reinterpret_cast<PUCHAR>(const_cast<void*>(data)),ULONG(bytes),digest.data(),ULONG(digest.size()))>=0;}
bool runtime_module(uintptr_t address){
    return system_d3d11_address(reinterpret_cast<void*>(address));
}
bool runtime_entry(void* pointer){

    auto address=reinterpret_cast<uintptr_t>(pointer);
    for(unsigned depth=0;depth<5;++depth){
        if(!runtime_module(address))return false;
        std::array<unsigned char,16> b{};if(!safe_copy(b.data(),reinterpret_cast<void*>(address),b.size()))return false;
        if(b[0]==0xe9){int32_t relative{};memcpy(&relative,b.data()+1,4);address=address+5+relative;continue;}
        if(b[0]==0xff&&b[1]==0x25){int32_t relative{};memcpy(&relative,b.data()+2,4);uintptr_t next{};if(!safe_copy(&next,reinterpret_cast<void*>(address+6+relative),8))return false;address=next;continue;}
        if(b[0]==0x48&&b[1]==0xb8&&b[10]==0xff&&b[11]==0xe0){memcpy(&address,b.data()+2,8);continue;}
        return true;
    }return false;
}
void dispose(Job* job){if(job){outstanding.fetch_sub(job->bytes.size());delete job;}}
bool hash_source(const void* bytes,size_t count,std::array<unsigned char,32>& digest) noexcept {
    if(!algorithm||!bytes||count<32||count>maxShader)return false;
    BCRYPT_HASH_HANDLE state{};if(BCryptCreateHash(algorithm,&state,nullptr,0,nullptr,0,0)<0)return false;
    std::array<unsigned char,65536> chunk{};bool ok=true;
    for(size_t offset=0;offset<count&&ok;){const auto size=std::min(chunk.size(),count-offset);
        ok=safe_copy(chunk.data(),static_cast<const unsigned char*>(bytes)+offset,size)&&BCryptHashData(state,chunk.data(),ULONG(size),0)>=0;offset+=size;
    }
    if(ok)ok=BCryptFinishHash(state,digest.data(),ULONG(digest.size()),0)>=0;
    BCryptDestroyHash(state);return ok;
}
Job* snapshot(const void* bytes,size_t count,uint32_t stage,bool runtime) noexcept {
#ifdef P5RVR_TRACE_TESTING
    if(rejectNextSnapshot.exchange(false)){++lost;return nullptr;}
#endif
    if(!bytes||count<32||count>maxShader){++lost;return nullptr;}
    size_t used=outstanding.load();do{if(used>budget-count){++lost;return nullptr;}}while(!outstanding.compare_exchange_weak(used,used+count));
    Job* job=nullptr;
    try{job=new Job;job->bytes.resize(count);job->facts.stage=stage;job->facts.runtimeEntry=uint32_t(runtime);
        if(!safe_copy(job->bytes.data(),bytes,count)||!hash(job->bytes.data(),count,job->facts.hash)){dispose(job);++lost;return nullptr;}
        return job;
    }catch(...){if(job)delete job;outstanding.fetch_sub(count);++lost;return nullptr;}
}
void attach(ID3D11DeviceChild* object,const ShaderFacts& captured){
    AcquireSRWLockExclusive(&factsLock);
    ShaderFacts old{};UINT bytes=sizeof(old);
    const bool known=SUCCEEDED(object->GetPrivateData(factsGuid,&bytes,&old))&&bytes==sizeof(old)&&old.magic==captured.magic;
    auto facts=captured;
    if(known){
        if(old.conflict)facts=old;
        else if(old.stage==facts.stage&&old.hash==facts.hash)facts.runtimeEntry=old.runtimeEntry|facts.runtimeEntry;
        else if(old.runtimeEntry>facts.runtimeEntry)facts=old;
        else if(old.runtimeEntry==facts.runtimeEntry){facts.conflict=1;facts.hash={};facts.runtimeEntry=0;}
    }
    object->SetPrivateData(factsGuid,sizeof(facts),&facts);
    ReleaseSRWLockExclusive(&factsLock);
}
void enqueue_archive(Job* job) noexcept {
    try{const auto key=hex(job->facts.hash.data(),32);std::scoped_lock lock(scheduleLock);
        if(archiveStopping.load()){dispose(job);return;}
        if(scheduled.contains(key)){++deduplicated;dispose(job);return;}
        if(scheduled.size()>=65536){++lost;++enqueueRejected;dispose(job);return;}
        scheduled.insert(key);pending.fetch_add(1);
        bool reject=false;
#ifdef P5RVR_TRACE_TESTING
        reject=rejectNextArchive.exchange(false);
#endif
        if(!reject&&jobs.try_push(job)){++queued;if(auto wake=archiveWake.load())SetEvent(wake);return;}
        pending.fetch_sub(1);scheduled.erase(key);++lost;++enqueueRejected;dispose(job);
    }catch(...){++lost;++enqueueRejected;dispose(job);}
}
DWORD WINAPI archive_writer(void*){
    HANDLE waits[]={archiveStop.load(),archiveWake.load()};
    try{for(;;){drain_shader_capture();
        if(archiveStopping.load()&&!pending.load())break;
        WaitForMultipleObjects(2,waits,FALSE,pending.load()?1:5);
    }return 0;}catch(...){archiveFault.store(true);archiveStopping.store(true);log("SHADER writer fault; archives remain incomplete and unknown");return 1;}
}
bool start_archive_writer(){
    if(auto thread=archiveThread.load())return WaitForSingleObject(thread,0)==WAIT_TIMEOUT;
    if(archiveStopping.load())return false;
    auto stop=CreateEventW(nullptr,TRUE,FALSE,nullptr),wake=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    if(!stop||!wake){if(stop)CloseHandle(stop);if(wake)CloseHandle(wake);return false;}
    archiveStop.store(stop);archiveWake.store(wake);
    auto thread=CreateThread(nullptr,0,&archive_writer,nullptr,0,nullptr);
    if(!thread){archiveStop.store(nullptr);archiveWake.store(nullptr);CloseHandle(stop);CloseHandle(wake);return false;}
    archiveThread.store(thread);log("SHADER writer=DEDICATED data=CPU_ONLY dedup=BEFORE_QUEUE metadata=INDEPENDENT_OF_QUEUE");return true;
}
template<unsigned Stage,size_t Index> HRESULT STDMETHODCALLTYPE created(ID3D11Device* device,const void* code,SIZE_T size,ID3D11ClassLinkage* linkage,
    std::conditional_t<Stage==0,ID3D11VertexShader,std::conditional_t<Stage==1,ID3D11PixelShader,ID3D11ComputeShader>>** output){
    using Shader=std::conditional_t<Stage==0,ID3D11VertexShader,std::conditional_t<Stage==1,ID3D11PixelShader,ID3D11ComputeShader>>;
    using Fn=HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*,const void*,SIZE_T,ID3D11ClassLinkage*,Shader**);
    auto& slot=slots[Stage][Index];const bool enabled=capture_enabled.load(std::memory_order_relaxed);
    auto job=enabled?snapshot(code,size,Stage,slot.runtime):nullptr;
    ShaderFacts fallback{};fallback.stage=Stage;fallback.runtimeEntry=uint32_t(slot.runtime);
    const bool hashOnly=enabled&&!job&&hash_source(code,size,fallback.hash);
    const auto hr=reinterpret_cast<Fn>(slot.original)(device,code,size,linkage,output);
    if(job||hashOnly){
        const auto facts=job?job->facts:fallback;
        if(SUCCEEDED(hr)&&output&&*output){

            auto known=shader_facts(*output);
            if(!facts.runtimeEntry&&known.magic&&known.runtimeEntry&&!known.conflict)dispose(job);
            else{attach(*output,facts);++metadataAttached;if(job){if(facts.runtimeEntry)(*output)->SetPrivateData(shaderBytecodeGuid,UINT(job->bytes.size()),job->bytes.data());enqueue_archive(job);}}
        }
        else dispose(job);
    }return hr;
}
bool semantic_equal(const char* source,const char* reflected){
    if(!source||!reflected)return false;std::array<char,256> text{};
    for(size_t i=0;i<text.size();++i){if(!safe_copy(&text[i],source+i,1))return false;if(!text[i])return _stricmp(text.data(),reflected)==0;}return false;
}
LayoutFacts reflect_layout(Job* job,const D3D11_INPUT_ELEMENT_DESC* elements,UINT count){
    LayoutFacts facts{};if(!job||count>32||(!elements&&count))return facts;
    std::array<D3D11_INPUT_ELEMENT_DESC,32> copied{};if(count&&!safe_copy(copied.data(),elements,size_t(count)*sizeof(copied[0])))return facts;
    InputSignature signature{};if(!input_signature(job->bytes,signature))return facts;
    for(UINT i=0;i<signature.count;++i){const auto& input=signature.parameters[i];
        if(input.system!=D3D_NAME_UNDEFINED||!input.reads)continue;
        bool found=false;for(UINT j=0;j<count;++j)if(copied[j].SemanticIndex==input.index&&semantic_equal(copied[j].SemanticName,input.semantic.data())){
            if(copied[j].InputSlot>=32||found)return LayoutFacts{};facts.vertexSlots|=1u<<copied[j].InputSlot;found=true;
        }if(!found)return LayoutFacts{};
    }
    if(!hash(signature.chunk.data(),signature.chunk.size(),facts.signatureHash))return LayoutFacts{};
    facts.shaderHash=job->facts.hash;facts.runtimeEntry=job->facts.runtimeEntry;facts.complete=1;return facts;
}
template<size_t Index>HRESULT STDMETHODCALLTYPE created_layout(ID3D11Device* device,const D3D11_INPUT_ELEMENT_DESC* elements,UINT count,const void* code,SIZE_T size,ID3D11InputLayout** output){
    using Fn=HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*,const D3D11_INPUT_ELEMENT_DESC*,UINT,const void*,SIZE_T,ID3D11InputLayout**);
    auto& slot=layoutSlots[Index];auto job=capture_enabled.load(std::memory_order_relaxed)?snapshot(code,size,0,slot.runtime):nullptr;
    const auto result=reinterpret_cast<Fn>(slot.original)(device,elements,count,code,size,output);
    if(job){if(SUCCEEDED(result)&&output&&*output){auto facts=reflect_layout(job,elements,count);
        if(facts.complete){AcquireSRWLockExclusive(&factsLock);LayoutFacts old{};UINT bytes=sizeof(old);
            const bool known=SUCCEEDED((*output)->GetPrivateData(layoutGuid,&bytes,&old))&&bytes==sizeof(old)&&old.magic==facts.magic&&old.complete;

            if(!known||old.runtimeEntry<facts.runtimeEntry)(*output)->SetPrivateData(layoutGuid,sizeof(facts),&facts);
            ReleaseSRWLockExclusive(&factsLock);
            if(facts.runtimeEntry){std::array<D3D11_INPUT_ELEMENT_DESC,32> copied{};if(count<=copied.size()&&(!count||safe_copy(copied.data(),elements,count*sizeof(copied[0])))){auto geometry=vertex_fetch_facts({copied.data(),count});const auto association=layout_facts(*output);if(geometry.complete&&association.runtimeEntry==1&&association.shaderHash==facts.shaderHash){geometry.runtimeEntry=1;geometry.shaderHash=facts.shaderHash;geometry.signatureHash=facts.signatureHash;(*output)->SetPrivateData(vertexFetchGuid,sizeof(geometry),&geometry);}}}
            if(facts.runtimeEntry){std::array<D3D11_INPUT_ELEMENT_DESC,32> copied{};if(count<=copied.size()&&(!count||safe_copy(copied.data(),elements,count*sizeof(copied[0])))){auto declaration=input_layout_declaration({copied.data(),count},&safe_copy);if(declaration.complete){declaration.runtimeEntry=1;declaration.shaderHash=facts.shaderHash;declaration.signatureHash=facts.signatureHash;(*output)->SetPrivateData(inputLayoutDeclarationGuid,sizeof(declaration),&declaration);}}}
        }

        ComPtr<ID3D11ShaderReflection> reflection;
        if(SUCCEEDED(D3DReflect(job->bytes.data(),job->bytes.size(),IID_PPV_ARGS(&reflection)))){
            enqueue_archive(job);
        }else dispose(job);
    }else dispose(job);}return result;
}
template<size_t... I>auto layout_callbacks(std::index_sequence<I...>){return std::array<void*,sizeof...(I)>{reinterpret_cast<void*>(&created_layout<I>)...};}
bool install_layout(void* target){
    for(const auto& slot:layoutSlots)if(slot.target==target)return true;size_t index=0;while(index<layoutSlots.size()&&layoutSlots[index].target)++index;if(index==layoutSlots.size())return false;
    static const auto functions=layout_callbacks(std::make_index_sequence<8>{});auto& slot=layoutSlots[index];slot.runtime=runtime_entry(target);
    if(MH_CreateHook(target,functions[index],&slot.original)!=MH_OK)return false;slot.target=target;return MH_QueueEnableHook(target)==MH_OK;
}
template<unsigned Stage,size_t... I> auto callbacks(std::index_sequence<I...>){return std::array<void*,sizeof...(I)>{reinterpret_cast<void*>(&created<Stage,I>)...};}
bool install_stage(void* target,unsigned stage){
    auto& list=slots[stage];for(const auto& s:list)if(s.target==target)return true;
    size_t index=0;while(index<list.size()&&list[index].target)++index;if(index==list.size())return false;
    static const auto vs=callbacks<0>(std::make_index_sequence<8>{});static const auto ps=callbacks<1>(std::make_index_sequence<8>{});static const auto cs=callbacks<2>(std::make_index_sequence<8>{});
    auto& slot=list[index];slot.runtime=runtime_entry(target);
    if(MH_CreateHook(target,stage==0?vs[index]:stage==1?ps[index]:cs[index],&slot.original)!=MH_OK)return false;
    slot.target=target;
    if(MH_QueueEnableHook(target)!=MH_OK)return false;
    log("SHADER_HOOK stage=%u target=%p runtime_entry=%u",stage,target,unsigned(slot.runtime));return true;
}
}
bool install_shader_capture(ID3D11Device* device){
    if(!device)return false;std::scoped_lock hookLock(host_hook_mutex());std::scoped_lock lock(setupLock);
    if(!algorithm&&BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)return false;
    if(!catalog.load(std::memory_order_acquire)){
        directory=module_dir()/L"logs"/L"shaders";std::error_code ec;std::filesystem::create_directories(directory,ec);
        auto stream=_wfsopen((directory/L"catalog.jsonl").c_str(),L"a",_SH_DENYNO);if(!stream)return false;
        catalog.store(stream,std::memory_order_release);
    }
    if(!start_archive_writer())return false;
    const auto status=MH_Initialize();if(status!=MH_OK&&status!=MH_ERROR_ALREADY_INITIALIZED)return false;
    NativeDeviceInfo info{};auto native=native_d3d11_device(device,&info);
    auto v=*reinterpret_cast<void***>(device);bool ok=true;
    static std::unordered_set<void*> observed;
    if(observed.insert(v[12]).second)log("SHADER_DEVICE proxy=%p native=%p hops=%u adapter=%08lx:%08lx native_access=%s",device,native.Get(),info.hops,static_cast<unsigned long>(info.adapter.HighPart),info.adapter.LowPart,native?"VERIFIED":"UNKNOWN");
    if(native){auto n=*reinterpret_cast<void***>(native.Get());ok=install_stage(n[12],0)&&install_stage(n[15],1)&&install_stage(n[18],2)&&install_layout(n[11]);}
    ok=install_stage(v[12],0)&&install_stage(v[15],1)&&install_stage(v[18],2)&&install_layout(v[11])&&ok;
    return ok&&MH_ApplyQueued()==MH_OK;
}
bool bootstrap_native_shader_capture(DeviceFn overrideFactory=nullptr){

    wchar_t systemPath[32768]{};const auto count=GetSystemDirectoryW(systemPath,32768);
    if(!count||count>=32768)return false;
    const auto path=std::filesystem::path(systemPath)/L"d3d11.dll";
    auto module=LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!module)return false;
    auto function=reinterpret_cast<DeviceFn>(GetProcAddress(module,"D3D11CreateDevice"));
    if(!function)return false;

    const bool directEntry=runtime_entry(reinterpret_cast<void*>(function));
    if(overrideFactory)function=overrideFactory;
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    const auto hr=function(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context);
    NativeDeviceInfo info{};auto native=SUCCEEDED(hr)?native_d3d11_device(device.Get(),&info):ComPtr<ID3D11Device>{};
    const bool ok=native&&install_shader_capture(device.Get());
    log("SHADER_BOOTSTRAP early_native_device=%s factory_entry=%s native_hops=%u hr=0x%08lx",ok?"VERIFIED":"UNAVAILABLE",directEntry&&!overrideFactory?"SYSTEM":"FORWARDED",info.hops,hr);return ok;
}
bool install_shader_factory_capture(){
    static std::once_flag bootstrap;std::call_once(bootstrap,[]{if(!bootstrap_native_shader_capture())log("SHADER_BOOTSTRAP early native coverage unavailable; factory fallback remains");});
    std::scoped_lock hookLock(host_hook_mutex());
    if(originalDevice&&originalDeviceChain)return true;
    const auto status=MH_Initialize();if(status!=MH_OK&&status!=MH_ERROR_ALREADY_INITIALIZED)return false;
    const auto module=GetModuleHandleW(L"d3d11.dll");if(!module)return false;
    auto device=reinterpret_cast<void*>(GetProcAddress(module,"D3D11CreateDevice"));
    auto chain=reinterpret_cast<void*>(GetProcAddress(module,"D3D11CreateDeviceAndSwapChain"));
    if(!device||!chain)return false;
    if(MH_CreateHook(device,reinterpret_cast<void*>(&created_device_only),reinterpret_cast<void**>(&originalDevice))!=MH_OK||
       MH_CreateHook(chain,reinterpret_cast<void*>(&created_device_chain),reinterpret_cast<void**>(&originalDeviceChain))!=MH_OK)return false;
    return MH_QueueEnableHook(device)==MH_OK&&MH_QueueEnableHook(chain)==MH_OK&&MH_ApplyQueued()==MH_OK;
}
bool shader_factory_seen(){return factorySeen.load(std::memory_order_acquire);}
ShaderFacts shader_facts(ID3D11DeviceChild* shader){
    ShaderFacts result{};result.magic=0;if(!shader)return result;UINT bytes=sizeof(result);
    AcquireSRWLockShared(&factsLock);const auto hr=shader->GetPrivateData(factsGuid,&bytes,&result);ReleaseSRWLockShared(&factsLock);
    if(FAILED(hr)||bytes!=sizeof(result)||result.magic!=ShaderFacts{}.magic){result={};result.magic=0;}return result;
}
LayoutFacts layout_facts(ID3D11InputLayout* layout){
    LayoutFacts facts{};facts.magic=0;if(!layout)return facts;UINT bytes=sizeof(facts);AcquireSRWLockShared(&factsLock);
    const auto result=layout->GetPrivateData(layoutGuid,&bytes,&facts);ReleaseSRWLockShared(&factsLock);
    if(FAILED(result)||bytes!=sizeof(facts)||facts.magic!=LayoutFacts{}.magic){facts={};facts.magic=0;}return facts;
}
void drain_shader_capture(){
    std::scoped_lock lock(archiveLock);
    auto archive=catalog.load(std::memory_order_acquire);if(!archive)return;Job* job{};
    for(unsigned count=0;count<512&&jobs.try_pop(job);++count){
        const auto key=hex(job->facts.hash.data(),32);
        if(!written.contains(key)){
            ComPtr<ID3DBlob> assembly;const auto hr=D3DDisassemble(job->bytes.data(),job->bytes.size(),D3D_DISASM_DISABLE_DEBUG_INFO,nullptr,&assembly);
            std::array<unsigned char,32> assemblyHash{};bool ok=false;
            try{
                std::ofstream bytes(directory/(key+".dxbc"),std::ios::binary|std::ios::trunc);bytes.write(reinterpret_cast<const char*>(job->bytes.data()),std::streamsize(job->bytes.size()));ok=bool(bytes);
                if(SUCCEEDED(hr)&&assembly){size_t size=assembly->GetBufferSize();auto text=static_cast<const char*>(assembly->GetBufferPointer());if(size&&text[size-1]=='\0')--size;
                    ok=ok&&hash(text,size,assemblyHash);std::ofstream file(directory/(key+".asm"),std::ios::binary|std::ios::trunc);file.write(text,std::streamsize(size));ok=ok&&bool(file);
                }else ok=false;
            }catch(...){ok=false;}
            fprintf(archive,"{\"hash\":\"%s\",\"stage\":%u,\"bytes\":%zu,\"assembly_hash\":\"%s\",\"disassemble_result\":%ld,\"archive_ok\":%s}\n",key.c_str(),job->facts.stage,job->bytes.size(),hex(assemblyHash.data(),32).c_str(),hr,ok?"true":"false");
            if(ok)written.insert(key);
            else{++archiveFailed;std::scoped_lock scheduledLock(scheduleLock);scheduled.erase(key);}
        }dispose(job);pending.fetch_sub(1);
    }
    const auto count=lost.exchange(0);if(count)fprintf(archive,"{\"capture_loss\":%llu}\n",count);
    static ShaderCaptureStats last{};const auto stats=shader_capture_stats();
    if(stats.queued!=last.queued||stats.deduplicated!=last.deduplicated||stats.enqueueRejected!=last.enqueueRejected||stats.metadataAttached!=last.metadataAttached||stats.archiveFailed!=last.archiveFailed||stats.pending!=last.pending||stats.fault!=last.fault){
        fprintf(archive,"{\"capture_stats\":{\"queued\":%llu,\"deduplicated\":%llu,\"enqueue_rejected\":%llu,\"metadata_attached\":%llu,\"archive_failed\":%llu,\"pending\":%llu,\"fault\":%llu}}\n",stats.queued,stats.deduplicated,stats.enqueueRejected,stats.metadataAttached,stats.archiveFailed,stats.pending,stats.fault);last=stats;
    }fflush(archive);
}
ShaderCaptureStats shader_capture_stats(){return {queued.load(),deduplicated.load(),enqueueRejected.load(),metadataAttached.load(),archiveFailed.load(),pending.load(),uint64_t(archiveFault.load())};}
void stop_shader_capture_writer(){
    {std::scoped_lock lock(scheduleLock);archiveStopping.store(true);}
    if(auto stop=archiveStop.load())SetEvent(stop);
    if(auto thread=archiveThread.load())if(WaitForSingleObject(thread,2000)!=WAIT_OBJECT_0)log("SHADER writer drain pending; pinned thread and files retained");
}
#ifdef P5RVR_TRACE_TESTING
void test_reject_next_shader_archive(){rejectNextArchive.store(true);}
void test_reject_next_shader_snapshot(){rejectNextSnapshot.store(true);}
bool test_bootstrap_shader_capture(decltype(&D3D11CreateDevice) factory){return factory&&bootstrap_native_shader_capture(factory);}
#endif
}
