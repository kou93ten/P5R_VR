#include "src/renderer/shared/native_snapshot_lease.h"
#pragma once
#include "src/renderer/shared/draw_snapshot.h"
#include <d3d11_1.h>
#include <d3d11_4.h>
#include <wrl/client.h>
namespace frame_api {
using C=ID3D11DeviceContext;
struct Events {
    bool(*active)(C*){};
    void(*draw)(C*,p5rvr::DrawSnapshot::Args){};
    void(*write)(C*,ID3D11Resource*){};
    void(*copy)(C*,ID3D11Resource*,ID3D11Resource*){};
    void(*region)(C*,ID3D11Resource*,UINT,UINT,UINT,UINT,ID3D11Resource*,UINT,const D3D11_BOX*){};
    void(*color)(C*,ID3D11RenderTargetView*,const float*){};
    void(*depth)(C*,ID3D11DepthStencilView*,UINT,float,UINT8){};
    void(*mips)(C*,ID3D11ShaderResourceView*){};
    void(*execute)(C*,ID3D11CommandList*){};
    void(*unsupported)(C*,const char*){};
    void(*dispatch)(C*,UINT,UINT,UINT){};
    void(*uintClear)(C*,ID3D11UnorderedAccessView*,const UINT*){};
    void(*floatClear)(C*,ID3D11UnorderedAccessView*,const float*){};
    void(*update)(C*,ID3D11Resource*,UINT,const D3D11_BOX*,const void*){};
    void(*mapped)(C*,ID3D11Resource*,UINT,D3D11_MAP,UINT,D3D11_MAPPED_SUBRESOURCE*,HRESULT){};
    void(*beforeExecute)(C*,ID3D11CommandList*){};
    bool(*skipUpdate)(C*,ID3D11Resource*,UINT,const D3D11_BOX*,const void*){};
    void(*stateChanged)(C*,UINT groups){};
    void(*afterDraw)(C*){};
    void(*nestedCall)(C*,unsigned parent,unsigned child){};

    void(*afterExecute)(C*,ID3D11CommandList*){};
    void(*beforeUnmap)(C*,ID3D11Resource*,UINT){};void(*beforeMap)(C*,ID3D11Resource*,UINT,D3D11_MAP){};
    void(*inputLayout)(C*,ID3D11InputLayout*){};void(*vertexBuffers)(C*,UINT,UINT,ID3D11Buffer*const*,const UINT*,const UINT*){};void(*indexBuffer)(C*,ID3D11Buffer*,DXGI_FORMAT,UINT){};void(*topology)(C*,D3D11_PRIMITIVE_TOPOLOGY){};

    void(*updated)(C*,ID3D11Resource*){};
};
inline Events events;inline thread_local unsigned nesting{};
#ifdef P5R_FRAME_NESTED_AUDIT
inline thread_local unsigned currentMethod=~0u,nativeMethod=~0u;
inline void audit_nested(C* c,unsigned slot){if(nesting&&nativeMethod<134&&slot<134&&slot!=nativeMethod&&events.nestedCall)events.nestedCall(c,nativeMethod,slot);}
#else
inline void audit_nested(C*,unsigned){}
#endif
struct Scope{bool outer;Microsoft::WRL::ComPtr<ID3D11Multithread> threading;
#ifdef P5R_FRAME_NESTED_AUDIT
    unsigned previous=currentMethod,previousNative=nativeMethod;
#endif
    explicit Scope(C* c,unsigned slot=~0u):outer(nesting++==0){
#ifdef P5R_FRAME_NESTED_AUDIT
        if(!outer)audit_nested(c,slot);currentMethod=slot;
#endif
        if(outer&&events.active&&events.active(c)&&c->GetType()==D3D11_DEVICE_CONTEXT_IMMEDIATE&&SUCCEEDED(c->QueryInterface(IID_PPV_ARGS(&threading))))threading->Enter();}
    void enter_native(){
#ifdef P5R_FRAME_NESTED_AUDIT
        nativeMethod=currentMethod;
#endif
    }
    void leave_native(){
#ifdef P5R_FRAME_NESTED_AUDIT
        nativeMethod=previousNative;
#endif
    }
    ~Scope(){if(threading)threading->Leave();--nesting;
#ifdef P5R_FRAME_NESTED_AUDIT
        currentMethod=previous;nativeMethod=previousNative;
#endif
    }
};
using Kind=p5rvr::DrawSnapshot::Kind;
#define EXPAND(...) __VA_ARGS__
#define API(N,SIGNATURE,ARGS,BEFORE,AFTER) template<unsigned Variant>struct H##N{using Fn=void(STDMETHODCALLTYPE*)SIGNATURE;inline static Fn original{};static void STDMETHODCALLTYPE call SIGNATURE{Scope scope(c,N);if(scope.outer){EXPAND BEFORE;}scope.enter_native();original ARGS;scope.leave_native();if(scope.outer){EXPAND AFTER;}}};
#define STATE_API(N,SIGNATURE,ARGS,BEFORE,AFTER) template<unsigned Variant>struct H##N{using Fn=void(STDMETHODCALLTYPE*)SIGNATURE;inline static Fn original{};static void STDMETHODCALLTYPE call SIGNATURE{audit_nested(c,N);EXPAND BEFORE;original ARGS;EXPAND AFTER;}};

STATE_API(11,(C* c,ID3D11VertexShader* s,ID3D11ClassInstance*const* a,UINT n),(c,s,a,n),(if(events.stateChanged)events.stateChanged(c,1024)),())
STATE_API(9,(C* c,ID3D11PixelShader* s,ID3D11ClassInstance*const* a,UINT n),(c,s,a,n),(if(events.stateChanged)events.stateChanged(c,2048)),())
STATE_API(23,(C* c,ID3D11GeometryShader* s,ID3D11ClassInstance*const* a,UINT n),(c,s,a,n),(if(events.stateChanged)events.stateChanged(c,1)),())
STATE_API(60,(C* c,ID3D11HullShader* s,ID3D11ClassInstance*const* a,UINT n),(c,s,a,n),(if(events.stateChanged)events.stateChanged(c,1)),())
STATE_API(64,(C* c,ID3D11DomainShader* s,ID3D11ClassInstance*const* a,UINT n),(c,s,a,n),(if(events.stateChanged)events.stateChanged(c,1)),())
STATE_API(30,(C* c,ID3D11Predicate* p,BOOL value),(c,p,value),(if(events.stateChanged)events.stateChanged(c,1)),())
STATE_API(37,(C* c,UINT n,ID3D11Buffer*const* b,const UINT* o),(c,n,b,o),(if(events.stateChanged)events.stateChanged(c,1)),())
STATE_API(34,(C* c,UINT n,ID3D11RenderTargetView*const* r,ID3D11DepthStencilView* d,UINT first,UINT count,ID3D11UnorderedAccessView*const* u,const UINT* initial),(c,n,r,d,first,count,u,initial),(if(events.stateChanged)events.stateChanged(c,1)),())
STATE_API(110,(C* c),(c),(if(events.stateChanged)events.stateChanged(c,4095)),())
STATE_API(43,(C* c,ID3D11RasterizerState* s),(c,s),(if(events.stateChanged)events.stateChanged(c,2)),())
STATE_API(44,(C* c,UINT n,const D3D11_VIEWPORT* v),(c,n,v),(if(events.stateChanged)events.stateChanged(c,4)),())
STATE_API(45,(C* c,UINT n,const D3D11_RECT* r),(c,n,r),(if(events.stateChanged)events.stateChanged(c,8)),())
STATE_API(35,(C* c,ID3D11BlendState* b,const FLOAT* f,UINT mask),(c,b,f,mask),(if(events.stateChanged)events.stateChanged(c,16)),())
STATE_API(36,(C* c,ID3D11DepthStencilState* d,UINT stencil),(c,d,stencil),(if(events.stateChanged)events.stateChanged(c,32)),())
STATE_API(7,(C* c,UINT first,UINT n,ID3D11Buffer*const* b),(c,first,n,b),(if(events.stateChanged)events.stateChanged(c,64)),())
STATE_API(16,(C* c,UINT first,UINT n,ID3D11Buffer*const* b),(c,first,n,b),(if(events.stateChanged)events.stateChanged(c,128)),())
STATE_API(119,(C* c,UINT first,UINT n,ID3D11Buffer*const* b,const UINT* offset,const UINT* count),(c,first,n,b,offset,count),(if(events.stateChanged)events.stateChanged(c,64)),())
STATE_API(123,(C* c,UINT first,UINT n,ID3D11Buffer*const* b,const UINT* offset,const UINT* count),(c,first,n,b,offset,count),(if(events.stateChanged)events.stateChanged(c,128)),())
STATE_API(26,(C* c,UINT first,UINT n,ID3D11SamplerState*const* s),(c,first,n,s),(if(events.stateChanged)events.stateChanged(c,256)),())
STATE_API(10,(C* c,UINT first,UINT n,ID3D11SamplerState*const* s),(c,first,n,s),(if(events.stateChanged)events.stateChanged(c,512)),())

STATE_API(8,(C* c,UINT first,UINT n,ID3D11ShaderResourceView*const* v),(c,first,n,v),(if(events.stateChanged)events.stateChanged(c,8192)),())
STATE_API(25,(C* c,UINT first,UINT n,ID3D11ShaderResourceView*const* v),(c,first,n,v),(if(events.stateChanged)events.stateChanged(c,4096)),())
STATE_API(33,(C* c,UINT n,ID3D11RenderTargetView*const* v,ID3D11DepthStencilView* d),(c,n,v,d),(if(events.stateChanged)events.stateChanged(c,61440)),())
STATE_API(68,(C* c,UINT first,UINT n,ID3D11UnorderedAccessView*const* v,const UINT* initial),(c,first,n,v,initial),(if(events.stateChanged)events.stateChanged(c,61440)),())
STATE_API(131,(C* c,ID3DDeviceContextState* state,ID3DDeviceContextState** previous),(c,state,previous),(if(events.stateChanged)events.stateChanged(c,65535)),())
STATE_API(17,(C* c,ID3D11InputLayout* v),(c,v),(),(if(events.inputLayout)events.inputLayout(c,v)))
STATE_API(18,(C* c,UINT first,UINT n,ID3D11Buffer*const* v,const UINT* strides,const UINT* offsets),(c,first,n,v,strides,offsets),(),(if(events.vertexBuffers)events.vertexBuffers(c,first,n,v,strides,offsets)))
STATE_API(19,(C* c,ID3D11Buffer* v,DXGI_FORMAT format,UINT offset),(c,v,format,offset),(),(if(events.indexBuffer)events.indexBuffer(c,v,format,offset)))
STATE_API(24,(C* c,D3D11_PRIMITIVE_TOPOLOGY v),(c,v),(),(if(events.topology)events.topology(c,v)))
#undef STATE_API
#ifdef P5R_FRAME_DRAW_TILES
#define DRAW_AFTER if(events.afterDraw)events.afterDraw(c)
#else
#define DRAW_AFTER
#endif
API(12,(C* c,UINT a,UINT b,INT d),(c,a,b,d),(events.draw(c,{Kind::Indexed,a,b,1,0,d})),(DRAW_AFTER))
API(13,(C* c,UINT a,UINT b),(c,a,b),(events.draw(c,{Kind::Draw,a,b})),(DRAW_AFTER))
API(20,(C* c,UINT a,UINT b,UINT d,INT e,UINT f),(c,a,b,d,e,f),(events.draw(c,{Kind::IndexedInstanced,a,d,b,f,e})),(DRAW_AFTER))
API(21,(C* c,UINT a,UINT b,UINT d,UINT e),(c,a,b,d,e),(events.draw(c,{Kind::Instanced,a,d,b,e})),(DRAW_AFTER))
#undef DRAW_AFTER
API(15,(C* c,ID3D11Resource* r,UINT sub),(c,r,sub),(if(events.beforeUnmap)events.beforeUnmap(c,r,sub)),(events.write(c,r)))
API(47,(C* c,ID3D11Resource* d,ID3D11Resource* s),(c,d,s),(events.copy(c,d,s)),())
API(46,(C* c,ID3D11Resource* d,UINT sub,UINT x,UINT y,UINT z,ID3D11Resource* s,UINT ss,const D3D11_BOX* box),(c,d,sub,x,y,z,s,ss,box),(events.region(c,d,sub,x,y,z,s,ss,box)),())
API(115,(C* c,ID3D11Resource* d,UINT sub,UINT x,UINT y,UINT z,ID3D11Resource* s,UINT ss,const D3D11_BOX* box,UINT flags),(c,d,sub,x,y,z,s,ss,box,flags),(if(flags)events.unsupported(c,"CopyRegion1 flags");else events.region(c,d,sub,x,y,z,s,ss,box)),())
API(50,(C* c,ID3D11RenderTargetView* v,const FLOAT* f),(c,v,f),(events.color(c,v,f)),())
API(53,(C* c,ID3D11DepthStencilView* v,UINT f,FLOAT d,UINT8 s),(c,v,f,d,s),(events.depth(c,v,f,d,s)),())
API(54,(C* c,ID3D11ShaderResourceView* v),(c,v),(events.mips(c,v)),())
template<unsigned V>struct H58 {
 using Fn=void(STDMETHODCALLTYPE*)(C*,ID3D11CommandList*,BOOL);inline static Fn original{};
 static void STDMETHODCALLTYPE call(C* c,ID3D11CommandList* l,BOOL restore){bool outer{};{Scope scope(c,58);outer=scope.outer;p5rvr::NativeSnapshotExecution snapshot(scope.outer?c:nullptr,scope.outer?l:nullptr);if(scope.outer&&events.beforeExecute)events.beforeExecute(c,l);scope.enter_native();original(c,l,restore);scope.leave_native();if(scope.outer)events.execute(c,l);}if(outer&&events.afterExecute)events.afterExecute(c,l);}
};
API(38,(C* c),(c),(events.unsupported(c,"DrawAuto")),())
API(39,(C* c,ID3D11Buffer* b,UINT offset),(c,b,offset),(events.unsupported(c,"DrawIndexedIndirect")),())
API(40,(C* c,ID3D11Buffer* b,UINT offset),(c,b,offset),(events.unsupported(c,"DrawIndirect")),())
API(41,(C* c,UINT x,UINT y,UINT z),(c,x,y,z),(events.dispatch(c,x,y,z)),())
API(42,(C* c,ID3D11Buffer* b,UINT offset),(c,b,offset),(events.unsupported(c,"indirect compute inside graphics recording")),())
API(49,(C* c,ID3D11Buffer* b,UINT offset,ID3D11UnorderedAccessView* v),(c,b,offset,v),(),(events.write(c,b)))
API(51,(C* c,ID3D11UnorderedAccessView* v,const UINT* f),(c,v,f),(events.uintClear(c,v,f)),())
API(52,(C* c,ID3D11UnorderedAccessView* v,const FLOAT* f),(c,v,f),(events.floatClear(c,v,f)),())
API(57,(C* c,ID3D11Resource* d,UINT ds,ID3D11Resource* s,UINT ss,DXGI_FORMAT f),(c,d,ds,s,ss,f),(events.unsupported(c,"multisample resolve")),())
API(117,(C* c,ID3D11Resource* r),(c,r),(events.unsupported(c,"DiscardResource")),())
API(118,(C* c,ID3D11View* v),(c,v),(events.unsupported(c,"DiscardView")),())
API(132,(C* c,ID3D11View* v,const FLOAT* f,const D3D11_RECT* r,UINT n),(c,v,f,r,n),(events.unsupported(c,"ClearView")),())
API(133,(C* c,ID3D11View* v,const D3D11_RECT* r,UINT n),(c,v,r,n),(events.unsupported(c,"DiscardView1")),())
#undef API
#undef EXPAND

template<unsigned Variant>struct H48{using Fn=void(STDMETHODCALLTYPE*)(C*,ID3D11Resource*,UINT,const D3D11_BOX*,const void*,UINT,UINT);inline static Fn original{};
    static void STDMETHODCALLTYPE call(C* c,ID3D11Resource* resource,UINT sub,const D3D11_BOX* box,const void* data,UINT row,UINT depth){Scope scope(c,48);if(scope.outer&&events.skipUpdate&&events.skipUpdate(c,resource,sub,box,data))return;if(scope.outer&&events.update)events.update(c,resource,sub,box,data);scope.enter_native();original(c,resource,sub,box,data,row,depth);scope.leave_native();if(scope.outer){if(events.updated)events.updated(c,resource);else if(events.write)events.write(c,resource);}}};
template<unsigned Variant>struct H116{using Fn=void(STDMETHODCALLTYPE*)(C*,ID3D11Resource*,UINT,const D3D11_BOX*,const void*,UINT,UINT,UINT);inline static Fn original{};
    static void STDMETHODCALLTYPE call(C* c,ID3D11Resource* resource,UINT sub,const D3D11_BOX* box,const void* data,UINT row,UINT depth,UINT flags){Scope scope(c,116);if(scope.outer&&!flags&&events.skipUpdate&&events.skipUpdate(c,resource,sub,box,data))return;if(scope.outer&&events.update)events.update(c,resource,sub,box,data);scope.enter_native();original(c,resource,sub,box,data,row,depth,flags);scope.leave_native();if(scope.outer){if(events.updated)events.updated(c,resource);else if(events.write)events.write(c,resource);}}};
template<unsigned Variant>struct H14{using Fn=HRESULT(STDMETHODCALLTYPE*)(C*,ID3D11Resource*,UINT,D3D11_MAP,UINT,D3D11_MAPPED_SUBRESOURCE*);inline static Fn original{};static HRESULT STDMETHODCALLTYPE call(C* c,ID3D11Resource* r,UINT sub,D3D11_MAP type,UINT flags,D3D11_MAPPED_SUBRESOURCE* out){Scope scope(c,14);if(scope.outer&&events.beforeMap)events.beforeMap(c,r,sub,type);scope.enter_native();const auto hr=original(c,r,sub,type,flags,out);scope.leave_native();if(scope.outer&&events.mapped)events.mapped(c,r,sub,type,flags,out,hr);return hr;}};
struct Entry{unsigned slot;void* detour;void** original;};
template<unsigned N>const Entry sites[57]={
#define ITEM(S) {S,reinterpret_cast<void*>(&H##S<N>::call),reinterpret_cast<void**>(&H##S<N>::original)}
ITEM(17),ITEM(18),ITEM(19),ITEM(24),ITEM(8),ITEM(25),ITEM(33),ITEM(68),ITEM(131),ITEM(9),ITEM(11),ITEM(7),ITEM(16),ITEM(119),ITEM(123),ITEM(26),ITEM(10),ITEM(43),ITEM(44),ITEM(45),ITEM(35),ITEM(36),ITEM(23),ITEM(60),ITEM(64),ITEM(30),ITEM(37),ITEM(34),ITEM(110),ITEM(14),ITEM(12),ITEM(13),ITEM(20),ITEM(21),ITEM(15),ITEM(48),ITEM(116),ITEM(47),ITEM(46),ITEM(115),ITEM(50),ITEM(53),ITEM(54),ITEM(58),ITEM(38),ITEM(39),ITEM(40),ITEM(41),ITEM(42),ITEM(49),ITEM(51),ITEM(52),ITEM(57),ITEM(117),ITEM(118),ITEM(132),ITEM(133)
#undef ITEM
};
inline const Entry* site(unsigned n,unsigned slot){const Entry* all[]={sites<0>,sites<1>,sites<2>,sites<3>,sites<4>,sites<5>,sites<6>,sites<7>,sites<8>};if(n>=9)return nullptr;for(unsigned i=0;i<std::size(sites<0>);++i)if(all[n][i].slot==slot)return all[n]+i;return nullptr;}
}
