#pragma once

#include <d3d11_1.h>
#include <d3d11_4.h>
#include <wrl/client.h>
#include <intrin.h>
#include <atomic>
#include <cstdint>
#include <cmath>
#include "src/game/runtime/depth_semantics.h"
#include "src/game/runtime/bridge_api.h"
#include "src/game/runtime/context_coverage.h"
namespace protected_bridge {
using C = ID3D11DeviceContext;
struct Recorder {
    void (*draw)(C*,uint32_t,uint32_t,bool,uint64_t,ID3D11Buffer*,UINT){};
    void (*pipeline)(C*,uint32_t,uint32_t,uint32_t){};
    void (*touch)(C*,unsigned,unsigned,UINT,UINT){};
    void (*resource)(C*,ID3D11Resource*,ID3D11Resource*,uint32_t,bool,uint32_t,uint32_t){};
    void (*invalidate)(C*,ID3D11Resource*){};
    bool (*uavPartial)(ID3D11UnorderedAccessView*){};
    bool (*floatClear)(ID3D11UnorderedAccessView*){};
    bool (*busy)(){};
    void (*failure)(){};
    execution_bridge::Begin begin{};
    execution_bridge::End end{};
    void (*coverage)(C*){};
};
inline Recorder recorder;
inline thread_local unsigned nesting{};
inline std::atomic<uint64_t> hits[134]{};
struct Scope {
    bool observe;
    Microsoft::WRL::ComPtr<ID3D11Multithread> threading;
    C* context;
    explicit Scope(unsigned slot,C* c):observe(nesting++==0&&recorder.busy&&recorder.busy()),context(c) {
        if(observe){
            ++hits[slot];

            if(SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(&threading)))){threading->Enter();if(recorder.coverage)recorder.coverage(context);}
            else{recorder.failure();observe=false;}
        }
    }
    ~Scope(){if(observe&&recorder.coverage)recorder.coverage(context);if(threading)threading->Leave();--nesting;}
};
template<class F>void observe(bool active,F&& f)noexcept {
    if(!active)return;
    try{f();}catch(...){if(recorder.failure)recorder.failure();}
}
inline void pipeline(C* c,uint32_t mask,UINT start=16,UINT count=0){recorder.pipeline(c,mask,start,count);}
inline void touch(C* c,unsigned stage,unsigned category,UINT start=0,UINT count=0){recorder.touch(c,stage,category,start,count);}
inline void resource(C* c,ID3D11Resource* s,ID3D11Resource* d,uint32_t op,bool partial=false,UINT ss=0,UINT ds=0){recorder.resource(c,s,d,op,partial,ss,ds);}
template<class V>void view(C* c,V* v,uint32_t op,bool partial=false){
    if(!v)return;Microsoft::WRL::ComPtr<ID3D11Resource> r;v->GetResource(&r);resource(c,nullptr,r.Get(),op,partial);
}
inline void dsv(C* c,ID3D11DepthStencilView* v,UINT flags,FLOAT depth){
    if(!v)return;D3D11_DEPTH_STENCIL_VIEW_DESC d{};v->GetDesc(&d);
    if(depth_bridge::normalize_both_flags(d,flags,depth)){view(c,v,3);return;}
    const UINT aspects=(d.Format==DXGI_FORMAT_D32_FLOAT||d.Format==DXGI_FORMAT_D16_UNORM)?D3D11_CLEAR_DEPTH:
        (d.Format==DXGI_FORMAT_D24_UNORM_S8_UINT||d.Format==DXGI_FORMAT_D32_FLOAT_S8X24_UINT)?3u:0u;
    const bool valid=aspects&&flags&&!(flags&~aspects)&&
        !((flags&D3D11_CLEAR_DEPTH)&&(d.Flags&D3D11_DSV_READ_ONLY_DEPTH))&&
        !((flags&D3D11_CLEAR_STENCIL)&&(d.Flags&D3D11_DSV_READ_ONLY_STENCIL))&&
        (!(flags&D3D11_CLEAR_DEPTH)||(std::isfinite(depth)&&depth>=0&&depth<=1));
    view(c,v,valid?3u:5u,valid&&flags!=aspects);
}
inline void clearState(C* c){
    pipeline(c,511,0,128);
    for(unsigned stage=0;stage<3;++stage){touch(c,stage,0,0,128);touch(c,stage,1,0,14);}
    touch(c,0,2,0,32);touch(c,0,3);touch(c,0,4);touch(c,2,5);

}
#define EXPAND(...) __VA_ARGS__
#define HOOK(N,SIGNATURE,ARGS,BEFORE,AFTER) \
template<unsigned Variant=0>struct H##N { \
    using Fn=void(STDMETHODCALLTYPE*) SIGNATURE; \
    inline static Fn original{}; \
    static void STDMETHODCALLTYPE call SIGNATURE { \
        const auto caller=reinterpret_cast<uintptr_t>(_ReturnAddress());(void)caller; \
        Scope scope(N,c); \
        observe(scope.observe,[&]{EXPAND BEFORE;}); \
        original ARGS; \
        observe(scope.observe,[&]{EXPAND AFTER;}); \
    } \
};
HOOK(7,(C* c,UINT a,UINT n,ID3D11Buffer*const* b),(c,a,n,b),(),(touch(c,0,1,a,n)))
HOOK(8,(C* c,UINT a,UINT n,ID3D11ShaderResourceView*const* v),(c,a,n,v),(),(pipeline(c,0,a,n)))
HOOK(9,(C* c,ID3D11PixelShader* s,ID3D11ClassInstance*const* i,UINT n),(c,s,i,n),(),(pipeline(c,8)))
HOOK(11,(C* c,ID3D11VertexShader* s,ID3D11ClassInstance*const* i,UINT n),(c,s,i,n),(),(pipeline(c,4)))
HOOK(12,(C* c,UINT a,UINT b,INT d),(c,a,b,d),(recorder.draw(c,1,a,true,caller,nullptr,0)),())
HOOK(13,(C* c,UINT a,UINT b),(c,a,b),(recorder.draw(c,2,a,true,caller,nullptr,0)),())

template<unsigned Variant=0>struct H14 {
    using Fn=HRESULT(STDMETHODCALLTYPE*)(C*,ID3D11Resource*,UINT,D3D11_MAP,UINT,D3D11_MAPPED_SUBRESOURCE*);
    inline static Fn original{};
    static HRESULT STDMETHODCALLTYPE call(C* c,ID3D11Resource* r,UINT sub,D3D11_MAP t,UINT flags,D3D11_MAPPED_SUBRESOURCE* out){
        Scope scope(14,c);const auto hr=original(c,r,sub,t,flags,out);
        observe(scope.observe&&SUCCEEDED(hr)&&t!=D3D11_MAP_READ,[&]{resource(c,nullptr,r,5,false,0,sub);recorder.invalidate(c,r);});return hr;
    }
};
HOOK(15,(C* c,ID3D11Resource* r,UINT sub),(c,r,sub),(resource(c,nullptr,r,5,false,0,sub);recorder.invalidate(c,r)),())
HOOK(16,(C* c,UINT a,UINT n,ID3D11Buffer*const* b),(c,a,n,b),(),(touch(c,1,1,a,n)))
HOOK(17,(C* c,ID3D11InputLayout* l),(c,l),(),(touch(c,0,4)))
HOOK(18,(C* c,UINT a,UINT n,ID3D11Buffer*const* b,const UINT* s,const UINT* o),(c,a,n,b,s,o),(),(touch(c,0,2,a,n)))
HOOK(19,(C* c,ID3D11Buffer* b,DXGI_FORMAT f,UINT o),(c,b,f,o),(),(touch(c,0,3)))
HOOK(20,(C* c,UINT a,UINT b,UINT d,INT e,UINT f),(c,a,b,d,e,f),(recorder.draw(c,3,a,true,caller,nullptr,0)),())
HOOK(21,(C* c,UINT a,UINT b,UINT d,UINT e),(c,a,b,d,e),(recorder.draw(c,4,a,true,caller,nullptr,0)),())
HOOK(24,(C* c,D3D11_PRIMITIVE_TOPOLOGY t),(c,t),(),(pipeline(c,256)))
HOOK(25,(C* c,UINT a,UINT n,ID3D11ShaderResourceView*const* v),(c,a,n,v),(),(touch(c,0,0,a,n)))
HOOK(33,(C* c,UINT n,ID3D11RenderTargetView*const* v,ID3D11DepthStencilView* d),(c,n,v,d),(),(pipeline(c,1)))
HOOK(34,(C* c,UINT n,ID3D11RenderTargetView*const* v,ID3D11DepthStencilView* d,UINT a,UINT k,ID3D11UnorderedAccessView*const* u,const UINT* initial),(c,n,v,d,a,k,u,initial),(),(if(n!=D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL)pipeline(c,1)))
HOOK(35,(C* c,ID3D11BlendState* s,const FLOAT* f,UINT m),(c,s,f,m),(),(pipeline(c,16)))
HOOK(36,(C* c,ID3D11DepthStencilState* s,UINT r),(c,s,r),(),(pipeline(c,32)))
HOOK(38,(C* c),(c),(recorder.draw(c,5,0,false,caller,nullptr,0)),())
HOOK(39,(C* c,ID3D11Buffer* b,UINT o),(c,b,o),(recorder.draw(c,6,0,false,caller,b,o)),())
HOOK(40,(C* c,ID3D11Buffer* b,UINT o),(c,b,o),(recorder.draw(c,7,0,false,caller,b,o)),())
HOOK(41,(C* c,UINT x,UINT y,UINT z),(c,x,y,z),(resource(c,nullptr,nullptr,6)),())
HOOK(42,(C* c,ID3D11Buffer* b,UINT o),(c,b,o),(resource(c,b,nullptr,6,true,o)),())
HOOK(43,(C* c,ID3D11RasterizerState* s),(c,s),(),(pipeline(c,64)))
HOOK(44,(C* c,UINT n,const D3D11_VIEWPORT* v),(c,n,v),(),(pipeline(c,2)))
HOOK(45,(C* c,UINT n,const D3D11_RECT* r),(c,n,r),(),(pipeline(c,128)))
HOOK(46,(C* c,ID3D11Resource* d,UINT ds,UINT x,UINT y,UINT z,ID3D11Resource* s,UINT ss,const D3D11_BOX* b),(c,d,ds,x,y,z,s,ss,b),(resource(c,s,d,1,true,ss,ds);recorder.invalidate(c,d)),())
HOOK(47,(C* c,ID3D11Resource* d,ID3D11Resource* s),(c,d,s),(resource(c,s,d,1);recorder.invalidate(c,d)),())
HOOK(48,(C* c,ID3D11Resource* r,UINT sub,const D3D11_BOX* b,const void* p,UINT row,UINT dep),(c,r,sub,b,p,row,dep),(resource(c,nullptr,r,5,b!=nullptr,0,sub);recorder.invalidate(c,r)),())
HOOK(49,(C* c,ID3D11Buffer* b,UINT o,ID3D11UnorderedAccessView* v),(c,b,o,v),(Microsoft::WRL::ComPtr<ID3D11Resource> r;if(v)v->GetResource(&r);resource(c,r.Get(),b,8,true,0,o);recorder.invalidate(c,b)),())
HOOK(50,(C* c,ID3D11RenderTargetView* v,const FLOAT* f),(c,v,f),(view(c,v,3)),())
HOOK(51,(C* c,ID3D11UnorderedAccessView* v,const UINT* f),(c,v,f),(view(c,v,3,recorder.uavPartial(v))),())
HOOK(52,(C* c,ID3D11UnorderedAccessView* v,const FLOAT* f),(c,v,f),(view(c,v,recorder.floatClear(v)?3u:5u,recorder.uavPartial(v))),())
HOOK(53,(C* c,ID3D11DepthStencilView* v,UINT f,FLOAT d,UINT8 s),(c,v,f,d,s),(dsv(c,v,f,d)),())
HOOK(54,(C* c,ID3D11ShaderResourceView* v),(c,v),(view(c,v,5)),())
HOOK(57,(C* c,ID3D11Resource* d,UINT ds,ID3D11Resource* s,UINT ss,DXGI_FORMAT f),(c,d,ds,s,ss,f),(resource(c,s,d,4,false,ss,ds)),())
template<unsigned Variant=0>struct H58 {
    using Fn=execution_bridge::Execute;
    inline static Fn original{};
    static void STDMETHODCALLTYPE call(C* c,ID3D11CommandList* l,BOOL restore){
        Scope scope(58,c);
        if(scope.observe)execution_bridge::forward(c,l,restore,original,recorder.begin,recorder.end,recorder.failure);
        else original(c,l,restore);
    }
};
HOOK(67,(C* c,UINT a,UINT n,ID3D11ShaderResourceView*const* v),(c,a,n,v),(),(touch(c,2,0,a,n)))
HOOK(68,(C* c,UINT a,UINT n,ID3D11UnorderedAccessView*const* v,const UINT* initial),(c,a,n,v,initial),(),())
HOOK(69,(C* c,ID3D11ComputeShader* s,ID3D11ClassInstance*const* i,UINT n),(c,s,i,n),(),(touch(c,2,5)))
HOOK(71,(C* c,UINT a,UINT n,ID3D11Buffer*const* b),(c,a,n,b),(),(touch(c,2,1,a,n)))
HOOK(110,(C* c),(c),(),(clearState(c)))
HOOK(115,(C* c,ID3D11Resource* d,UINT ds,UINT x,UINT y,UINT z,ID3D11Resource* s,UINT ss,const D3D11_BOX* b,UINT f),(c,d,ds,x,y,z,s,ss,b,f),(resource(c,s,d,1,true,ss,ds);recorder.invalidate(c,d)),())
HOOK(116,(C* c,ID3D11Resource* r,UINT sub,const D3D11_BOX* b,const void* p,UINT row,UINT dep,UINT f),(c,r,sub,b,p,row,dep,f),(resource(c,nullptr,r,5,b!=nullptr,0,sub);recorder.invalidate(c,r)),())
HOOK(117,(C* c,ID3D11Resource* r),(c,r),(resource(c,nullptr,r,5)),())
HOOK(118,(C* c,ID3D11View* v),(c,v),(view(c,v,5)),())
HOOK(119,(C* c,UINT a,UINT n,ID3D11Buffer*const* b,const UINT* first,const UINT* count),(c,a,n,b,first,count),(),(touch(c,0,1,a,n)))
HOOK(123,(C* c,UINT a,UINT n,ID3D11Buffer*const* b,const UINT* first,const UINT* count),(c,a,n,b,first,count),(),(touch(c,1,1,a,n)))
HOOK(124,(C* c,UINT a,UINT n,ID3D11Buffer*const* b,const UINT* first,const UINT* count),(c,a,n,b,first,count),(),(touch(c,2,1,a,n)))
HOOK(132,(C* c,ID3D11View* v,const FLOAT* f,const D3D11_RECT* r,UINT n),(c,v,f,r,n),(Microsoft::WRL::ComPtr<ID3D11RenderTargetView> color;const bool ok=v&&SUCCEEDED(v->QueryInterface(IID_PPV_ARGS(&color)));view(c,v,ok?3u:5u,n!=0)),())
HOOK(133,(C* c,ID3D11View* v,const D3D11_RECT* r,UINT n),(c,v,r,n),(view(c,v,5)),())
#undef HOOK
#undef EXPAND
struct Entry{unsigned slot;void* detour;void** original;};
template<unsigned Variant=0>inline const Entry entries[53]={
#define ENTRY(N) {N,reinterpret_cast<void*>(&H##N<Variant>::call),reinterpret_cast<void**>(&H##N<Variant>::original)},
    ENTRY(7) ENTRY(8) ENTRY(9) ENTRY(11) ENTRY(12) ENTRY(13) ENTRY(14) ENTRY(15)
    ENTRY(16) ENTRY(17) ENTRY(18) ENTRY(19) ENTRY(20) ENTRY(21) ENTRY(24) ENTRY(25)
    ENTRY(33) ENTRY(34) ENTRY(35) ENTRY(36) ENTRY(38) ENTRY(39) ENTRY(40) ENTRY(41)
    ENTRY(42) ENTRY(43) ENTRY(44) ENTRY(45) ENTRY(46) ENTRY(47) ENTRY(48) ENTRY(49)
    ENTRY(50) ENTRY(51) ENTRY(52) ENTRY(53) ENTRY(54) ENTRY(57) ENTRY(58) ENTRY(67)
    ENTRY(68) ENTRY(69) ENTRY(71) ENTRY(110) ENTRY(115) ENTRY(116) ENTRY(117)
    ENTRY(118) ENTRY(119) ENTRY(123) ENTRY(124) ENTRY(132) ENTRY(133)
#undef ENTRY
};
inline const Entry* variant(unsigned n,unsigned slot){
    const Entry* arrays[]={entries<0>,entries<1>,entries<2>,entries<3>,entries<4>,entries<5>,entries<6>,entries<7>};
    if(n>=variantCount)return nullptr;
    for(unsigned i=0;i<std::size(entries<0>);++i)if(arrays[n][i].slot==slot)return &arrays[n][i];
    return nullptr;
}
}
