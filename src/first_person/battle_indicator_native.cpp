#include "src/first_person/battle_indicator_native.h"
#include "src/first_person/battle_indicator.h"
#include "src/first_person/battle_indicator_ownership.h"
#include "third_party/minhook/include/MinHook.h"
#include <intrin.h>
#include <atomic>
#include <cstring>
#include <mutex>
#include <unordered_map>
namespace fp::battle_hud {
namespace {
uintptr_t base{};CameraProvider provider{};std::atomic<bool> ready{};
std::atomic<uint64_t> projected{},clamped{},streams{},dispatched{};
template<class T>bool load(uintptr_t p,T& out)noexcept{__try{memcpy(&out,reinterpret_cast<const void*>(p),sizeof(out));return true;}__except(EXCEPTION_EXECUTE_HANDLER){return false;}}
template<class T>bool store(T* p,const T& value)noexcept{__try{memcpy(p,&value,sizeof(value));return true;}__except(EXCEPTION_EXECUTE_HANDLER){return false;}}
struct Scope {Scope* previous{};uint32_t kind{};DrawAnchor anchor;};
thread_local Scope* scope{};thread_local DrawAnchor dispatchAnchor;
struct ScopeGuard {Scope value;ScopeGuard(uint32_t kind):value{scope,kind}{scope=&value;}~ScopeGuard(){scope=value.previous;}};
using Project=bool(*)(void*,const float*,float*);Project originalProject{};
using Ring=uintptr_t(*)(void*,void*,void*,uint64_t,uint64_t,uint64_t);Ring originalRing{};

using Heart=uintptr_t(*)(void*,void*,void*,float,uint64_t,uint64_t,uint64_t,uint64_t);Heart originalHeart{};
using Stream=void*(*)(void*,uint8_t,uint32_t,const void*,uint32_t,uint32_t,void*);Stream originalStream{};

using IndexedStream=void*(*)(void*,uint8_t,uint32_t,void*,uint32_t,uint16_t,const void*,uint32_t,uint32_t,void*);IndexedStream originalIndexedStream{};
using Dispatch=void(*)(void*);Dispatch originalDispatch{};
Dispatch originalDraw{};
thread_local uintptr_t expectedDraw{};thread_local DrawAnchor boundAnchor;
struct StreamRecord {DrawAnchor anchor;ULONGLONG time{};std::array<unsigned char,0x38> command{};};
std::mutex streamMutex;std::unordered_map<uintptr_t,StreamRecord> records;
bool project(void* camera,const float* world,float* screen){
    const auto caller=reinterpret_cast<uintptr_t>(_ReturnAddress())-base;
    const bool native=originalProject(camera,world,screen);
    if(!ready||!indicator_caller(caller))return native;
    Camera cam;std::array<float,3> point{};
    if(!provider(reinterpret_cast<uintptr_t>(camera),cam)||!load(reinterpret_cast<uintptr_t>(world),point))return native;
    float width=float(reinterpret_cast<int(*)()>(base+0x1a3dd0)()),height=float(reinterpret_cast<int(*)()>(base+0x1a3dc0)());
    if(reinterpret_cast<bool(*)()>(base+0x1ab950)()){width/=reinterpret_cast<float(*)()>(base+0x1a3aa0)();height/=reinterpret_cast<float(*)()>(base+0x1a3ab0)();}
    const auto value=battle_hud::project(cam.view,cam.projection,point,width,height,safe_insets(width,height));
    if(!value)return native;const std::array<float,2> output{value->x,value->y};if(!store(reinterpret_cast<std::array<float,2>*>(screen),output))return native;
    ++projected;const auto edge=battle_hud::project(cam.view,cam.projection,point,width,height);if(edge&&(edge->x!=value->x||edge->y!=value->y))++clamped;
    if(scope&&scope->kind==(caller==0xaf3af4?1u:2u)){
        DrawAnchor a;a.valid=1;a.kind=scope->kind;a.sequence=cam.sequence;a.width=width;a.height=height;a.centerX=value->x;a.centerY=value->y;
        for(unsigned row=0;row<3;++row)a.cameraPoint[row]=cam.view[row]*point[0]+cam.view[4+row]*point[1]+cam.view[8+row]*point[2]+cam.view[12+row];
        scope->anchor=a;
    }
    return true;
}
uintptr_t ring(void* a,void* b,void* c,uint64_t d,uint64_t e,uint64_t f){ScopeGuard guard(1);return originalRing(a,b,c,d,e,f);}
uintptr_t heart(void* a,void* b,void* c,float d,uint64_t e,uint64_t f,uint64_t g,uint64_t h){ScopeGuard guard(2);return originalHeart(a,b,c,d,e,f,g,h);}
void remember_stream(void* result,bool owned){
    const auto key=reinterpret_cast<uintptr_t>(result);
    try{if(ready&&result&&owned&&scope&&scope->anchor.valid){
        StreamRecord record{scope->anchor,GetTickCount64()};
        if(load(key,record.command)){
            std::lock_guard lock(streamMutex);

            if(records.size()>1024)std::erase_if(records,[&](const auto& p){return record.time-p.second.time>2000;});
            if(records.size()<16384||records.contains(key)){records[key]=record;++streams;}
        }
    }else if(ready&&streams.load(std::memory_order_relaxed)){
        std::lock_guard lock(streamMutex);records.erase(key);
    }}catch(...){ }
}
void* stream(void* allocator,uint8_t primitive,uint32_t count,const void* vertices,uint32_t stride,uint32_t flags,void* indices){
    auto result=originalStream(allocator,primitive,count,vertices,stride,flags,indices);

    remember_stream(result,scope&&scope->kind==1);return result;
}
void* indexed_stream(void* allocator,uint8_t primitive,uint32_t count,void* indices,uint32_t indexCount,uint16_t indexSize,const void* vertices,uint32_t stride,uint32_t flags,void* externalIndices){
    auto result=originalIndexedStream(allocator,primitive,count,indices,indexCount,indexSize,vertices,stride,flags,externalIndices);
    bool owned=ready&&scope&&scope->anchor.valid&&scope->kind==1;
    if(ready&&scope&&scope->anchor.valid&&scope->kind==2){
        std::array<uintptr_t,12> stack{};const auto frames=CaptureStackBackTrace(0,USHORT(stack.size()),reinterpret_cast<void**>(stack.data()),nullptr);
        owned=indexed_indicator_owner(scope->kind,std::span<const uintptr_t>(stack.data(),frames),base);
    }
    remember_stream(result,owned);return result;
}
void dispatch(void* work){
    expectedDraw=0;boundAnchor=DrawAnchor{};
    uintptr_t descriptor{};std::array<unsigned char,0x38> command{};
    try{if(ready&&load(reinterpret_cast<uintptr_t>(work)+8,descriptor)&&descriptor&&load(descriptor,command)){
        std::lock_guard lock(streamMutex);auto found=records.find(descriptor);
        if(found!=records.end()&&GetTickCount64()-found->second.time<=2000&&found->second.command==command){boundAnchor=found->second.anchor;expectedDraw=descriptor+0x38;}
    }
    }catch(...){expectedDraw=0;boundAnchor=DrawAnchor{};}
    originalDispatch(work);
}
void draw(void* work){
    struct Restore {DrawAnchor before{dispatchAnchor};~Restore(){dispatchAnchor=before;}} restore;
    dispatchAnchor=DrawAnchor{};uintptr_t command{};
    if(ready&&expectedDraw&&load(reinterpret_cast<uintptr_t>(work)+8,command)&&command==expectedDraw){dispatchAnchor=boundAnchor;++dispatched;}
    expectedDraw=0;originalDraw(work);
}
}
bool draw_anchor(DrawAnchor& out)noexcept{if(!ready||!dispatchAnchor.valid)return false;out=dispatchAnchor;return true;}
Stats stats()noexcept{return {ready.load(),projected.load(),clamped.load(),streams.load(),dispatched.load()};}
bool install(uintptr_t gameBase,CameraProvider source){
    if(ready)return true;if(!gameBase||!source)return false;base=gameBase;provider=source;
    struct Hook {uintptr_t rva;std::array<unsigned char,16> bytes;void* detour;void** original;};
    const Hook hooks[]{
        {0x1b5030,{0x48,0x8b,0xc4,0x55,0x53,0x48,0x8d,0x6c,0x24,0x88,0x48,0x81,0xec,0x78,0x01,0x00},reinterpret_cast<void*>(static_cast<Project>(&project)),reinterpret_cast<void**>(&originalProject)},
        {0xaf3850,{0x48,0x8b,0xc4,0x44,0x88,0x48,0x20,0x55,0x48,0x8d,0xa8,0x48,0xff,0xff,0xff,0x48},reinterpret_cast<void*>(&ring),reinterpret_cast<void**>(&originalRing)},
        {0xab6400,{0xf3,0x0f,0x11,0x5c,0x24,0x20,0x4c,0x89,0x44,0x24,0x18,0x48,0x89,0x54,0x24,0x10},reinterpret_cast<void*>(&heart),reinterpret_cast<void**>(&originalHeart)},
        {0x1f5c80,{0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x6c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x48},reinterpret_cast<void*>(&stream),reinterpret_cast<void**>(&originalStream)},
        {0x1f5ba0,{0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xec,0x20,0x0f},reinterpret_cast<void*>(&indexed_stream),reinterpret_cast<void**>(&originalIndexedStream)},
        {0x1f7990,{0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x81,0xec,0xe0,0x00},reinterpret_cast<void*>(&dispatch),reinterpret_cast<void**>(&originalDispatch)},
        {0x1f7100,{0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xec,0x20,0x48,0x8b,0x05,0x0f,0xe4,0x33},reinterpret_cast<void*>(&draw),reinterpret_cast<void**>(&originalDraw)}
    };

    for(auto rva:{uintptr_t(0xaf3aef),uintptr_t(0xab6a03)}){std::array<unsigned char,5> call{};if(!load(base+rva,call)||call[0]!=0xe8)return false;int32_t offset{};memcpy(&offset,call.data()+1,4);if(base+rva+5+offset!=base+0x1b5030)return false;}
    for(auto rva:{uintptr_t(0xabb19d),uintptr_t(0xabb2cd),uintptr_t(0xabb5a1),uintptr_t(0xabb723),uintptr_t(0xabb89a)}){std::array<unsigned char,5> call{};if(!load(base+rva-5,call)||call[0]!=0xe8)return false;int32_t offset{};memcpy(&offset,call.data()+1,4);if(base+rva+offset!=base+0x13b9df0)return false;}
    for(const auto& h:hooks){std::array<unsigned char,16> actual{};if(!load(base+h.rva,actual)||actual!=h.bytes)return false;}
    size_t made{};
    for(const auto& h:hooks){if(MH_CreateHook(reinterpret_cast<void*>(base+h.rva),h.detour,h.original)!=MH_OK)break;++made;}
    if(made!=std::size(hooks)){for(size_t i=0;i<made;++i)MH_RemoveHook(reinterpret_cast<void*>(base+hooks[i].rva));return false;}
    for(const auto& h:hooks)MH_QueueEnableHook(reinterpret_cast<void*>(base+h.rva));
    if(MH_ApplyQueued()!=MH_OK){for(const auto& h:hooks){MH_DisableHook(reinterpret_cast<void*>(base+h.rva));MH_RemoveHook(reinterpret_cast<void*>(base+h.rva));}return false;}
    ready=true;return true;
}
}
