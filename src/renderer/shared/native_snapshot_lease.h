#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <memory>
#include <mutex>
#include <atomic>
#include <vector>
#include <algorithm>
#include <new>

namespace p5rvr {

inline constexpr GUID nativeSnapshotTag{0xd721f3ba,0x1318,0x4aca,{0x92,0xcf,0xc2,0xd1,0x17,0x62,0x58,0x50}};
inline constexpr GUID nativeSnapshotInterface{0x91824f81,0xf960,0x4e64,{0x8d,0xb2,0x5a,0x82,0x9c,0x35,0x12,0xf0}};
struct INativeSnapshotMarker: IUnknown {
    virtual HRESULT STDMETHODCALLTYPE before(ID3D11DeviceContext*,void**) noexcept=0;
    virtual void STDMETHODCALLTYPE after(void*) noexcept=0;
    virtual void STDMETHODCALLTYPE invalidate(HRESULT) noexcept=0;
};
class NativeSnapshotLease:public std::enable_shared_from_this<NativeSnapshotLease>{
    using Resource=Microsoft::WRL::ComPtr<ID3D11Resource>;
    struct Image{Resource landing,backup;};
    struct Ticket {
        std::shared_ptr<NativeSnapshotLease> owner;
        std::unique_lock<std::mutex> lock;
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
        bool restore{};
        Ticket(std::shared_ptr<NativeSnapshotLease> lease,ID3D11DeviceContext* c):owner(std::move(lease)),lock(owner->mutex_),context(c){}
    };
    std::mutex mutex_;std::vector<Image> images_;std::atomic<bool> executed_{};
    std::atomic<HRESULT> failure_{S_OK};
    static HRESULT clone(ID3D11Device* device,ID3D11Resource* source,Resource& output){
        D3D11_RESOURCE_DIMENSION type{};source->GetType(&type);
        if(type==D3D11_RESOURCE_DIMENSION_BUFFER){Microsoft::WRL::ComPtr<ID3D11Buffer> from,to;auto hr=source->QueryInterface(IID_PPV_ARGS(&from));if(FAILED(hr))return hr;D3D11_BUFFER_DESC d{};from->GetDesc(&d);d.Usage=D3D11_USAGE_DEFAULT;d.CPUAccessFlags=0;hr=device->CreateBuffer(&d,nullptr,&to);if(SUCCEEDED(hr))output=to;return hr;}
        if(type==D3D11_RESOURCE_DIMENSION_TEXTURE2D){Microsoft::WRL::ComPtr<ID3D11Texture2D> from,to;auto hr=source->QueryInterface(IID_PPV_ARGS(&from));if(FAILED(hr))return hr;D3D11_TEXTURE2D_DESC d{};from->GetDesc(&d);d.Usage=D3D11_USAGE_DEFAULT;d.CPUAccessFlags=0;hr=device->CreateTexture2D(&d,nullptr,&to);if(SUCCEEDED(hr))output=to;return hr;}
        return E_INVALIDARG;
    }
    HRESULT before(ID3D11DeviceContext* context,void** out)noexcept{
        *out=nullptr;
        try{
            auto ticket=std::make_unique<Ticket>(shared_from_this(),context);
            if(!valid())return failure_.load();
            if(executed_){
                Microsoft::WRL::ComPtr<ID3D11Device> device;context->GetDevice(&device);

                for(auto& image:images_)if(!image.backup){const auto hr=clone(device.Get(),image.landing.Get(),image.backup);if(FAILED(hr)){failure_=hr;return hr;}}
                for(const auto& image:images_)context->CopyResource(image.backup.Get(),image.landing.Get());
                ticket->restore=true;
            }else executed_=true;
            *out=ticket.release();return S_OK;
        }catch(...){failure_=E_OUTOFMEMORY;return E_OUTOFMEMORY;}
    }
    static void after(void* opaque)noexcept{
        std::unique_ptr<Ticket> ticket(static_cast<Ticket*>(opaque));
        if(ticket&&ticket->restore)for(const auto& image:ticket->owner->images_)ticket->context->CopyResource(image.landing.Get(),image.backup.Get());
    }
    class Marker final:public INativeSnapshotMarker {
        std::atomic<ULONG> refs_{1};std::weak_ptr<NativeSnapshotLease> lease_;
    public:
        explicit Marker(std::weak_ptr<NativeSnapshotLease> lease):lease_(std::move(lease)){}
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** out)override{if(!out)return E_POINTER;*out=nullptr;if(id!=IID_IUnknown&&id!=nativeSnapshotInterface)return E_NOINTERFACE;*out=static_cast<INativeSnapshotMarker*>(this);AddRef();return S_OK;}
        ULONG STDMETHODCALLTYPE AddRef()override{return ++refs_;}
        ULONG STDMETHODCALLTYPE Release()override{const auto n=--refs_;if(!n)delete this;return n;}
        HRESULT STDMETHODCALLTYPE before(ID3D11DeviceContext* c,void** ticket)noexcept override{if(auto lease=lease_.lock())return lease->before(c,ticket);*ticket=nullptr;return S_FALSE;}
        void STDMETHODCALLTYPE after(void* ticket)noexcept override{NativeSnapshotLease::after(ticket);}
        void STDMETHODCALLTYPE invalidate(HRESULT hr)noexcept override{if(auto lease=lease_.lock())lease->failure_=hr;}
    };
public:

    void add(Resource landing){images_.push_back({std::move(landing),{}});}
    bool valid()const noexcept{return SUCCEEDED(failure_.load());}
    bool observed_execution()const noexcept{return executed_.load();}
    HRESULT attach(ID3D11CommandList* list){
        if(weak_from_this().expired())return E_UNEXPECTED;
        UINT bytes{};if(list->GetPrivateData(nativeSnapshotTag,&bytes,nullptr)!=DXGI_ERROR_NOT_FOUND)return E_UNEXPECTED;
        auto* marker=new Marker(weak_from_this());const auto hr=list->SetPrivateDataInterface(nativeSnapshotTag,marker);marker->Release();return hr;
    }
};

class NativeSnapshotExecution {
    inline static thread_local std::vector<ID3D11CommandList*> active_;
    Microsoft::WRL::ComPtr<INativeSnapshotMarker> marker_;void* ticket_{};ID3D11CommandList* list_{};
public:
    NativeSnapshotExecution(ID3D11DeviceContext* context,ID3D11CommandList* list)noexcept{
        if(!context||!list||std::find(active_.begin(),active_.end(),list)!=active_.end())return;
        IUnknown* raw{};UINT bytes=sizeof(raw);if(FAILED(list->GetPrivateData(nativeSnapshotTag,&bytes,&raw))||!raw)return;
        Microsoft::WRL::ComPtr<IUnknown> value;value.Attach(raw);
        if(FAILED(value->QueryInterface(nativeSnapshotInterface,reinterpret_cast<void**>(marker_.GetAddressOf()))))return;
        try{active_.push_back(list);list_=list;}catch(...){marker_->invalidate(E_OUTOFMEMORY);return;}
        marker_->before(context,&ticket_);
    }
    ~NativeSnapshotExecution(){if(ticket_)marker_->after(ticket_);if(list_){const auto found=std::find(active_.begin(),active_.end(),list_);if(found!=active_.end())active_.erase(found);}}
    NativeSnapshotExecution(const NativeSnapshotExecution&)=delete;
    NativeSnapshotExecution& operator=(const NativeSnapshotExecution&)=delete;
};
}
