#include "src/renderer/shared/stereo_replay.h"
#include <wrl/client.h>
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <filesystem>
using Microsoft::WRL::ComPtr;
namespace p5rvr {
namespace {
HRESULT query(ID3D11DeviceContext* c,ID3D11Query* q,BOOL* done){return c->GetData(q,done,sizeof(*done),D3D11_ASYNC_GETDATA_DONOTFLUSH);}
unsigned color_bytes(DXGI_FORMAT f){switch(f){
    case DXGI_FORMAT_R8G8B8A8_UNORM:case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_UNORM:case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_R10G10B10A2_UNORM:return 4;
    case DXGI_FORMAT_R16G16B16A16_FLOAT:return 8;
    default:return 0;
}}
bool valid(StereoReplay::Stamp s){return s.sourceFrame&&s.sourceFrame<UINT64_MAX&&s.simulation&&s.camera&&s.tracking&&s.sceneEpoch;}
bool valid_view(const Matrix& m){
    for(const auto v:m)if(!std::isfinite(v))return false;
    const double determinant=double(m[0])*(double(m[5])*m[10]-double(m[9])*m[6])-double(m[4])*(double(m[1])*m[10]-double(m[9])*m[2])+double(m[8])*(double(m[1])*m[6]-double(m[5])*m[2]);
    return std::isfinite(determinant)&&std::abs(determinant)>1e-8&&std::abs(m[3])<1e-5f&&std::abs(m[7])<1e-5f&&std::abs(m[11])<1e-5f&&std::abs(m[15]-1)<1e-5f;
}
bool native_interface(IUnknown* value){
    if(!value)return false;HMODULE module{};wchar_t path[32768]{},system[32768]{};
    const auto address=(*reinterpret_cast<void***>(value))[0];
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCWSTR>(address),&module)||
        !GetModuleFileNameW(module,path,32768)||!GetSystemDirectoryW(system,32768))return false;
    return _wcsicmp(path,(std::filesystem::path(system)/L"d3d11.dll").c_str())==0;
}
void check(HRESULT hr){if(FAILED(hr))throw std::runtime_error("Stereo replay resource allocation failed");}
}
struct StereoReplay::State {
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> immediate;Config config{};uint64_t lastSource{};
    enum class Phase {Free,Recording,Submitted,Ready,Leased,Reading};
    struct Eye {
        ComPtr<ID3D11DeviceContext> context;ComPtr<ID3D11Texture2D> color,depth;
        ComPtr<ID3D11RenderTargetView> rtv;ComPtr<ID3D11DepthStencilView> dsv;
        ComPtr<ID3D11ShaderResourceView> sampled,depthSampled;ComPtr<ID3D11Buffer> camera;
        ComPtr<ID3D11CommandList> commands;Uniforms uniforms{};bool sealed{};
    };
    struct Slot {
        Phase phase{};Token token{};Frame frame{};std::array<Eye,2> eyes;
        ComPtr<ID3D11Query> rendered,read;
        int history{-1};unsigned pins{};uint64_t lease{},presentation{};bool retiring{};
    };
    std::array<Slot,slotCount> slots;
};
StereoReplay::StereoReplay(Poll poll,BeforeConfigureCommit before):poll_(poll?poll:&query),beforeCommit_(before){}
StereoReplay::~StereoReplay(){

    if(state_&&std::any_of(state_->slots.begin(),state_->slots.end(),[](const auto& s){return s.phase!=State::Phase::Free&&s.phase!=State::Phase::Ready;}))state_.release();
}
StereoReplay::Result StereoReplay::owner()const{
    if(owner_&&owner_!=GetCurrentThreadId())return Result::WrongThread;
    if(fault_)return Result::Fault;
    return state_?Result::Ok:Result::NotConfigured;
}
StereoReplay::Result StereoReplay::token(Token t,unsigned& slot)const{
    const auto result=owner();if(result!=Result::Ok)return result;
    if(t.generation!=generation_||!t.serial||t.slot>=slotCount)return Result::Stale;
    const auto& s=state_->slots[t.slot];if(s.phase==State::Phase::Free||s.token!=t)return Result::Stale;
    slot=t.slot;return Result::Ok;
}
StereoReplay::Result StereoReplay::configure(ID3D11Device* device,ID3D11DeviceContext* immediate,const Config& config){
    if(owner_&&owner_!=GetCurrentThreadId())return Result::WrongThread;
    if(fault_)return Result::Fault;
    const auto admission=control_.load();
    if(state_&&std::any_of(state_->slots.begin(),state_->slots.end(),[](const auto& s){return s.phase!=State::Phase::Free;}))return Result::Busy;
    if(!native_interface(device)||!native_interface(immediate)||immediate->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||
        device->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED||device->GetFeatureLevel()<D3D_FEATURE_LEVEL_11_0)return Result::Invalid;
    ComPtr<ID3D11Device> parent;immediate->GetDevice(&parent);if(parent.Get()!=device)return Result::WrongDevice;
    ComPtr<ID3D11DeviceContext> native;device->GetImmediateContext(&native);if(native.Get()!=immediate)return Result::WrongDevice;
    const auto bytes=color_bytes(config.color);if(!bytes||!config.budgetBytes||config.presentationDelay>=slotCount||generation_==UINT64_MAX)return Result::Invalid;
    uint64_t estimate{};for(const auto extent:config.eyes){
        if(!extent.width||!extent.height||extent.width>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION||extent.height>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)return Result::Invalid;
        estimate+=uint64_t(extent.width)*extent.height*(bytes+4)*slotCount;
    }
    if(estimate>config.budgetBytes)return Result::Invalid;
    UINT support{};const UINT required=D3D11_FORMAT_SUPPORT_TEXTURE2D|D3D11_FORMAT_SUPPORT_RENDER_TARGET|D3D11_FORMAT_SUPPORT_SHADER_SAMPLE;
    if(FAILED(device->CheckFormatSupport(config.color,&support))||(support&required)!=required)return Result::Invalid;
    auto next=std::make_unique<State>();next->device=device;next->immediate=immediate;next->config=config;
    try{
        for(auto& slot:next->slots){
            const D3D11_QUERY_DESC q{D3D11_QUERY_EVENT,0};check(device->CreateQuery(&q,&slot.rendered));check(device->CreateQuery(&q,&slot.read));
            for(unsigned i=0;i<eyeCount;++i){auto& eye=slot.eyes[i];check(device->CreateDeferredContext(0,&eye.context));
                D3D11_TEXTURE2D_DESC d{};d.Width=config.eyes[i].width;d.Height=config.eyes[i].height;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;d.Format=config.color;d.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
                check(device->CreateTexture2D(&d,nullptr,&eye.color));check(device->CreateRenderTargetView(eye.color.Get(),nullptr,&eye.rtv));check(device->CreateShaderResourceView(eye.color.Get(),nullptr,&eye.sampled));
                d.Format=DXGI_FORMAT_R32_TYPELESS;d.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;check(device->CreateTexture2D(&d,nullptr,&eye.depth));
                D3D11_DEPTH_STENCIL_VIEW_DESC ds{};ds.Format=DXGI_FORMAT_D32_FLOAT;ds.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;check(device->CreateDepthStencilView(eye.depth.Get(),&ds,&eye.dsv));
                D3D11_SHADER_RESOURCE_VIEW_DESC sr{};sr.Format=DXGI_FORMAT_R32_FLOAT;sr.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sr.Texture2D.MipLevels=1;check(device->CreateShaderResourceView(eye.depth.Get(),&sr,&eye.depthSampled));
                const D3D11_BUFFER_DESC cb{sizeof(Uniforms),D3D11_USAGE_DEFAULT,D3D11_BIND_CONSTANT_BUFFER,0,0,0};check(device->CreateBuffer(&cb,nullptr,&eye.camera));
            }
        }
    }catch(...){return Result::Fault;}
    if(beforeCommit_)beforeCommit_();
    auto expected=admission;
    if(!control_.compare_exchange_strong(expected,admission&~uint64_t(1)))return Result::Draining;
    state_=std::move(next);owner_=GetCurrentThreadId();++generation_;drained_=false;return Result::Ok;
}
StereoReplay::Result StereoReplay::begin(const Frame& frame,Token& out,const Token* history){
    out={};const auto result=owner();if(result!=Result::Ok)return result;if(draining())return Result::Draining;
    auto& s=*state_;if(!valid(frame.stamp)||frame.stamp.sourceFrame<=s.lastSource||serial_==UINT64_MAX)return Result::Invalid;
    std::array<Uniforms,2> uniforms{};
    try{for(unsigned i=0;i<eyeCount;++i){if(!valid_view(frame.eyes[i].view))return Result::Invalid;
        uniforms[i]={frame.eyes[i].view,projection(frame.eyes[i].fov,frame.eyes[i].nearZ,frame.eyes[i].farZ,DepthRange::D3D)};
        for(const auto v:uniforms[i].projection)if(!std::isfinite(v))return Result::Invalid;
    }}
    catch(...){return Result::Invalid;}
    int previous=-1;
    if(history){unsigned index{};const auto r=token(*history,index);if(r!=Result::Ok)return r;
        const auto& slot=s.slots[index];if(slot.retiring||slot.phase==State::Phase::Recording||slot.frame.stamp.sourceFrame+1!=frame.stamp.sourceFrame||slot.frame.stamp.sceneEpoch!=frame.stamp.sceneEpoch)return Result::Invalid;
        previous=int(index);
    }
    auto it=std::find_if(s.slots.begin(),s.slots.end(),[](const auto& slot){return slot.phase==State::Phase::Free;});if(it==s.slots.end())return Result::Busy;
    const auto index=unsigned(it-s.slots.begin());auto& slot=*it;slot.phase=State::Phase::Recording;slot.token={generation_,++serial_,index};slot.frame=frame;slot.retiring=false;slot.history=previous;
    if(previous>=0)++s.slots[previous].pins;
    const float black[4]={0,0,0,1};
    for(unsigned i=0;i<eyeCount;++i){auto& eye=slot.eyes[i];eye.sealed=false;eye.uniforms=uniforms[i];

        ComPtr<ID3D11CommandList> abandoned;
        if(FAILED(eye.context->FinishCommandList(FALSE,&abandoned))){fault_=1;return Result::Fault;}
        eye.context->ClearState();
        eye.context->ClearRenderTargetView(eye.rtv.Get(),black);eye.context->ClearDepthStencilView(eye.dsv.Get(),D3D11_CLEAR_DEPTH,1,0);
        eye.context->UpdateSubresource(eye.camera.Get(),0,nullptr,&eye.uniforms,0,0);
    }
    s.lastSource=frame.stamp.sourceFrame;out=slot.token;return Result::Ok;
}
StereoReplay::Result StereoReplay::recording(Token t,unsigned eye,Recording& out){
    out={};unsigned index{};const auto r=token(t,index);if(r!=Result::Ok)return r;if(draining())return Result::Draining;
    auto& slot=state_->slots[index];if(eye>=eyeCount)return Result::Invalid;if(slot.phase!=State::Phase::Recording||slot.eyes[eye].sealed)return Result::Busy;
    auto& e=slot.eyes[eye];out={t,slot.frame.stamp,eye,e.context.Get(),e.rtv.Get(),e.dsv.Get(),e.camera.Get(),nullptr,nullptr,e.uniforms,state_->config.eyes[eye]};
    if(slot.history>=0){auto& previous=state_->slots[slot.history].eyes[eye];out.historyColor=previous.sampled.Get();out.historyDepth=previous.depthSampled.Get();}
    return Result::Ok;
}
StereoReplay::Result StereoReplay::seal(Token t,unsigned eye){
    unsigned index{};const auto r=token(t,index);if(r!=Result::Ok)return r;if(draining())return Result::Draining;
    auto& slot=state_->slots[index];if(eye>=eyeCount)return Result::Invalid;if(slot.phase!=State::Phase::Recording||slot.eyes[eye].sealed)return Result::Busy;
    auto& e=slot.eyes[eye];const auto hr=e.context->FinishCommandList(FALSE,&e.commands);
    if(FAILED(hr)||!e.commands){fault_=1;return Result::Fault;}e.sealed=true;return Result::Ok;
}
StereoReplay::Result StereoReplay::submit(Token t){
    unsigned index{};const auto r=token(t,index);if(r!=Result::Ok)return r;if(draining())return Result::Draining;
    auto& s=*state_;auto& slot=s.slots[index];if(slot.phase!=State::Phase::Recording)return Result::Busy;
    if(!slot.eyes[0].sealed||!slot.eyes[1].sealed)return Result::Incomplete;

    for(const auto& other:s.slots)if(other.phase==State::Phase::Recording&&other.frame.stamp.sourceFrame<slot.frame.stamp.sourceFrame)return Result::Busy;
    s.immediate->ExecuteCommandList(slot.eyes[0].commands.Get(),TRUE);s.immediate->ExecuteCommandList(slot.eyes[1].commands.Get(),TRUE);
    s.immediate->End(slot.rendered.Get());slot.phase=State::Phase::Submitted;++submitted_;
    if(FAILED(s.device->GetDeviceRemovedReason())){fault_=2;return Result::Fault;}return Result::Ok;
}
void StereoReplay::release_history(unsigned index){auto& slot=state_->slots[index];if(slot.history>=0){--state_->slots[slot.history].pins;slot.history=-1;}}
void StereoReplay::collect(){
    for(auto& s:state_->slots)if(s.retiring&&s.phase==State::Phase::Ready&&!s.pins){
        for(auto& e:s.eyes)e.commands.Reset();s.phase=State::Phase::Free;s.frame={};s.token={};s.retiring=false;s.lease=s.presentation=0;
    }
}
StereoReplay::Result StereoReplay::discard(unsigned index){
    auto& slot=state_->slots[index];if(slot.phase!=State::Phase::Recording)return Result::Busy;
    for(auto& e:slot.eyes){if(!e.sealed){ComPtr<ID3D11CommandList> abandoned;if(FAILED(e.context->FinishCommandList(FALSE,&abandoned))){fault_=3;return Result::Fault;}}e.commands.Reset();e.sealed=false;}
    release_history(index);slot.phase=State::Phase::Ready;slot.retiring=true;collect();return Result::Ok;
}
StereoReplay::Result StereoReplay::cancel(Token t){unsigned index{};const auto r=token(t,index);return r==Result::Ok?discard(index):r;}
StereoReplay::Result StereoReplay::retire(Token t){
    unsigned index{};const auto r=token(t,index);if(r!=Result::Ok)return r;auto& slot=state_->slots[index];
    if(slot.phase==State::Phase::Leased)return Result::Busy;if(slot.phase==State::Phase::Recording)return discard(index);
    slot.retiring=true;collect();return Result::Ok;
}
StereoReplay::Result StereoReplay::acquire(Stamp expected,uint64_t presentationFrame,Lease& out){
    out={};const auto r=owner();if(r!=Result::Ok)return r;if(draining())return Result::Draining;
    const auto delay=state_->config.presentationDelay;
    if(!valid(expected)||expected.sourceFrame>UINT64_MAX-delay||presentationFrame!=expected.sourceFrame+delay||leaseSerial_==UINT64_MAX)return Result::Invalid;
    auto it=std::find_if(state_->slots.begin(),state_->slots.end(),[&](const auto& s){return s.phase!=State::Phase::Free&&s.frame.stamp==expected;});
    if(it==state_->slots.end())return Result::Stale;if(it->retiring||it->presentation)return Result::Stale;if(it->phase!=State::Phase::Ready)return Result::NotReady;
    auto& slot=*it;slot.phase=State::Phase::Leased;slot.lease=++leaseSerial_;slot.presentation=presentationFrame;out={slot.token,slot.frame.stamp,slot.lease,presentationFrame,{}};
    for(unsigned i=0;i<eyeCount;++i)out.eyes[i]={slot.eyes[i].color.Get(),slot.eyes[i].sampled.Get(),state_->config.eyes[i]};
    return Result::Ok;
}
StereoReplay::Result StereoReplay::release(const Lease& lease,bool keepHistory){
    unsigned index{};const auto r=token(lease.token,index);if(r!=Result::Ok)return r;auto& slot=state_->slots[index];
    if(slot.phase!=State::Phase::Leased||slot.lease!=lease.serial||slot.presentation!=lease.presentationFrame||slot.frame.stamp!=lease.stamp)return Result::Stale;
    state_->immediate->End(slot.read.Get());slot.phase=State::Phase::Reading;slot.retiring=!keepHistory||draining();return Result::Ok;
}
StereoReplay::Result StereoReplay::pump(ID3D11DeviceContext* context){
    const auto result=owner();if(result!=Result::Ok)return result;
    if(context!=state_->immediate.Get())return Result::WrongDevice;
    auto& s=*state_;
    for(unsigned i=0;i<slotCount;++i){auto& slot=s.slots[i];
        if(draining()){if(slot.phase==State::Phase::Recording){const auto r=discard(i);if(r!=Result::Ok)return r;}else slot.retiring=true;}
        if(slot.phase==State::Phase::Submitted||slot.phase==State::Phase::Reading){
            const bool rendered=slot.phase==State::Phase::Submitted;BOOL done{};const auto hr=poll_(context,rendered?slot.rendered.Get():slot.read.Get(),&done);
            if(FAILED(hr)){fault_=4;return Result::Fault;}
            if(hr==S_OK&&done){if(rendered){++completed_;release_history(i);for(auto& e:slot.eyes)e.commands.Reset();}else ++consumed_;slot.phase=State::Phase::Ready;}
        }
    }
    collect();
    if(draining()&&std::all_of(s.slots.begin(),s.slots.end(),[](const auto& slot){return slot.phase==State::Phase::Free;})){state_.reset();drained_=true;}
    return Result::Ok;
}
void StereoReplay::request_drain()noexcept{control_.fetch_add(2);control_.fetch_or(1);}
bool StereoReplay::needs_pump()const{if(fault_||!state_)return false;if(draining())return true;return std::any_of(state_->slots.begin(),state_->slots.end(),[](const auto& s){return s.phase==State::Phase::Submitted||s.phase==State::Phase::Reading;});}
StereoReplay::Status StereoReplay::status()const{
    Status out{generation_,submitted_,completed_,consumed_,0,0,0,0,fault_,draining(),drained_};
    if(state_)for(const auto& s:state_->slots){out.active+=s.phase!=State::Phase::Free;out.pending+=s.phase==State::Phase::Submitted||s.phase==State::Phase::Reading;out.leased+=s.phase==State::Phase::Leased;out.historyPins+=s.pins;}
    return out;
}
}
