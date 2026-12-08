#include "src/host/render_trace.h"
#include "src/renderer/shared/camera_interop.h"
namespace { p5rvr::camera_interop::Host cameraInterop; }
extern "C" __declspec(dllexport) p5rvr::camera_interop::Host* WINAPI P5RVRGetCameraInterop(){return &cameraInterop;}
#include "src/renderer/shared/runtime_startup.h"
#include "src/game/background_mode.h"
#include "src/renderer/shared/diagnostics.h"
#include "src/renderer/shared/trace_model.h"
#include "src/renderer/shared/field_provenance.h"
#include "src/renderer/shared/trace_queue.h"
#include "src/host/pass_capture.h"
#include "src/renderer/shared/hook_lock.h"
#include "src/renderer/shared/native_d3d11.h"
#include <vector>
#include <d3d11_1.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include "third_party/minhook/include/MinHook.h"
#include <intrin.h>
#include <cmath>
#include <share.h>
#include <array>
#include <atomic>
#include <cstdio>
#include <algorithm>
#include <stdexcept>
using Microsoft::WRL::ComPtr;
extern "C" {void* P5RVrOriginalMatrix{};void P5RVrMatrixBridge();
    void* P5RVrOriginalCpuCopy{};void* P5RVrOriginalCpuFill{};void P5RVrCpuCopyBridge();void P5RVrCpuFillBridge();std::atomic<uint32_t> P5RVrCpuCapture{};}
namespace p5rvr {
namespace {
using namespace trace;
constexpr GUID identityGuid{0xb9ba7a91,0x56df,0x4317,{0xaf,0x02,0x79,0x40,0x92,0x08,0x18,0xc1}};
constexpr GUID listGuid{0xa77296df,0x938c,0x48a9,{0xb0,0xc4,0x1c,0x2a,0x19,0x54,0x71,0xeb}};
std::atomic<uint64_t> ids{1},epochs{},generation{},deadline{},windowEnd{};
uint64_t frequency{};unsigned seconds{20},durationMilliseconds{20000},stride{60};
FILE* traceFile{};
std::atomic<bool> contextReady{};
std::atomic<bool> pendingArm{};
std::atomic<bool> ending{};
bool waitForForeground{true};
std::atomic<bool> continuous{};
std::atomic<HANDLE> writerWake{};HANDLE writerStop{},writerThread{};
std::atomic<bool> writerNotified{};std::mutex writerLock;
SRWLOCK stateLock=SRWLOCK_INIT,identityLock=SRWLOCK_INIT;
thread_local uint64_t scopeEpoch{};
thread_local unsigned updateDepth{};
std::array<Camera,64> cameraRing{};size_t cameraNext{};
PacketOwners packetOwners;
struct PacketLink{PacketOwner owner{};uint64_t read{};};
thread_local PacketLink packetLink;
thread_local PacketLink lastPacketRead;
struct LinkClear {uint64_t caller{},packet{};uint32_t reason{};};
thread_local LinkClear lastLinkClear;
RendererCopies rendererCopies;
thread_local FieldLedger cpuFields;
struct Mapping {uint64_t context{},resource{};void* data{};uint32_t bytes{},mapType{},subresource{};
    uint64_t caller{};std::array<uint64_t,6> stack{};uint32_t stackSize{},api{};};
std::array<Mapping,128> mappings{};
struct Bound {uint64_t resource{},version{},camera{},epoch{};uint32_t slot{},offset{},first{},count{};};
enum Kind {Begin,End,EpochBegin,EpochEnd,CameraEvent,WriteEvent,DrawEvent,FinishEvent,ExecuteEvent,DropEvent,PacketReadEvent,RendererCopyEvent,LinkClearEvent,FieldCopyEvent,FieldInvalidateEvent,PassEvent,ExecuteCompleteEvent,PresentBeginEvent,PresentEvent,ResourceEvent};
struct ResourceOp {uint64_t source{},destination{};uint32_t operation{},partial{},simple{},sourceSub{},destinationSub{};
    uint64_t uavKnown{},uavBound{};uint32_t uavSlots{},sourceDimension{},destinationDimension{},csClasses{},csKnown{},csConstantKnown{},argumentValid{};
    ShaderFacts csCode{};passes::ResourceRef sourceRef{},destinationRef{};
    std::array<passes::ResourceRef,128> csInputs{};std::array<passes::ResourceRef,14> csConstants{};
    std::array<uint64_t,2> csInputKnown{};std::array<uint32_t,64> uavFlags{},uavDimensions{};std::array<uint64_t,64> uavResources{};};
struct Event {
    uint64_t seq{},qpc{},gen{},epoch{},context{},pointer{},resource{},version{},execute{};
    uint32_t thread{},kind{},flags{},bytes{},count{},matched{},restore{},focused{};int32_t result{};
    Camera camera{};Match match{};Stamp stamp{};std::array<Bound,14> bound{};
    uint64_t packet{},packetRevision{},packetRead{};
    uint64_t lastRead{},lastCamera{},clearCaller{},clearPacket{},mapCaller{},unmapCaller{};
    uint32_t linkReason{},clearReason{},stackSize{};std::array<uint64_t,6> uploadStack{};
    uint64_t uploadSource{},uploadCaller{},fieldVersion{},fieldRoot{},fieldProof{},fieldScope{},fieldAddress{},sourceVersion{},cpuSource{},cpuDestination{};
    uint32_t uploadApi{};
    passes::Run pass{};
    Presentation present{};ResourceOp operation{};
};
struct ContextState {uint64_t identity{};Record record{};std::array<Event,128> writes{};std::array<bool,128> emitted{};
    passes::Knowledge knowledge{};passes::Run run{};};
std::array<ContextState,32> contexts{};
TraceQueue<Event,8192> queue;
std::array<Event,256> batch{};
Event pendingEnd{};bool hasPendingEnd{};
std::array<char,1024*1024> traceFileBuffer{};
enum Loss {QueueFull,ContextCapacity,RendererCapacity,CpuCopyDepth,FieldCapacity,MappingCapacity,ObserverFailure,LossCount};
std::array<std::atomic<uint64_t>,LossCount> losses{};
void lose(Loss reason){losses[reason].fetch_add(1,std::memory_order_relaxed);}
template<class T>T original_for(T (&functions)[2],ID3D11DeviceContext* context){return functions[context->GetType()==D3D11_DEVICE_CONTEXT_DEFERRED?1:0];}
std::array<void*,144> baseTargets{},baseOriginals{};
std::vector<void*> contextHookTargets;std::atomic<unsigned> nativeContexts{};
std::atomic<TargetObservation> targetObserver{};
uint64_t now(){LARGE_INTEGER t{};QueryPerformanceCounter(&t);return uint64_t(t.QuadPart);}
uint64_t next(){return ids.fetch_add(1,std::memory_order_relaxed);}
bool armed(){auto end=deadline.load(std::memory_order_relaxed);return capture_enabled.load(std::memory_order_relaxed)&&end&&now()<end;}
bool sampling(){return armed() && (continuous.load(std::memory_order_relaxed)||now()<=windowEnd.load(std::memory_order_relaxed));}
Event event(Kind kind){Event e{};e.seq=next();e.qpc=now();e.gen=generation.load();e.epoch=scopeEpoch;e.thread=GetCurrentThreadId();e.kind=kind;
    DWORD pid{};GetWindowThreadProcessId(GetForegroundWindow(),&pid);e.focused=uint32_t(pid==GetCurrentProcessId());return e;}
void push(const Event& e){
    if(!queue.try_push(e))lose(QueueFull);
    else if(auto wake=writerWake.load(std::memory_order_acquire))if(!writerNotified.exchange(true))SetEvent(wake);
}
void push_run(const passes::Run& run){
    if(!run.draws)return;auto e=event(PassEvent);e.gen=run.generation;e.context=run.context;e.pass=run;push(e);
}
template<class Object> uint64_t identity(Object* object){
    if(!object)return 0;
    AcquireSRWLockExclusive(&identityLock);
    uint64_t id{};UINT bytes=sizeof(id);
    if(FAILED(object->GetPrivateData(identityGuid,&bytes,&id))||bytes!=sizeof(id)||!id){
        id=next();if(FAILED(object->SetPrivateData(identityGuid,sizeof(id),&id)))id=0;
    }
    ReleaseSRWLockExclusive(&identityLock);return id;
}
ContextState* context_state(uint64_t id){
    if(!id)return nullptr;
    for(auto& c:contexts)if(c.identity==id)return &c;
    for(auto& c:contexts)if(!c.identity){c.identity=id;c.record.reset(generation.load(),next(),id);return &c;}
    lose(ContextCapacity);return nullptr;
}
ContextState* current_context(uint64_t id){
    auto c=context_state(id);
    if(c && c->record.stamp.generation!=generation.load()){
        c->record.reset(generation.load(),next(),id);c->knowledge={};c->run={};
    }
    return c;
}
bool buffer_desc(ID3D11Resource* resource,D3D11_BUFFER_DESC& desc){
    if(!resource)return false;
    ComPtr<ID3D11Buffer> buffer;
    if(FAILED(resource->QueryInterface(IID_PPV_ARGS(&buffer))))return false;
    buffer->GetDesc(&desc);
    return (desc.BindFlags&D3D11_BIND_CONSTANT_BUFFER)&&desc.ByteWidth>=64&&desc.ByteWidth<=65536;
}
bool packet_bytes(uint64_t pointer,const Camera& camera){
    std::array<unsigned char,256> raw{};
    return pointer&&safe_copy(raw.data(),reinterpret_cast<void*>(pointer),raw.size())&&
        !std::memcmp(raw.data()+64,camera.view,64)&&!std::memcmp(raw.data()+192,camera.projection,64);
}
LinkStatus packet_status(const PacketLink& link){
    if(!link.read)return LinkStatus::NoRead;
    if(!link.owner.valid)return LinkStatus::InvalidOwner;
    AcquireSRWLockShared(&stateLock);bool valid=packetOwners.unchanged(link.owner);ReleaseSRWLockShared(&stateLock);
    if(!valid)return LinkStatus::RevisionChanged;
    if(!packet_bytes(link.owner.pointer,link.owner.camera))return LinkStatus::PacketBytesChanged;
    AcquireSRWLockShared(&stateLock);valid=valid&&packetOwners.unchanged(link.owner);ReleaseSRWLockShared(&stateLock);
    return valid?LinkStatus::Valid:LinkStatus::RevisionChanged;
}
bool packet_current(const PacketLink& link){return packet_status(link)==LinkStatus::Valid;}
void emit_invalidations(const InvalidatedFields& invalid,uint32_t reason){
    for(size_t i=0;i<invalid.count;++i){auto e=event(FieldInvalidateEvent);const auto& f=invalid.values[i];
        e.pointer=f.address;e.fieldVersion=f.version;e.fieldScope=f.scope;e.result=int32_t(reason);push(e);}
}
void invalidate_fields(uint64_t destination,uint64_t bytes,uint32_t reason){emit_invalidations(cpuFields.invalidate(destination,bytes),reason);}
void clear_fields(uint32_t reason){
    InvalidatedFields invalid{};for(const auto& f:cpuFields.fields)if(f.version)invalid.values[invalid.count++]={f.address,f.version,f.scope};
    cpuFields.clear();emit_invalidations(invalid,reason);
}
bool field_bytes(const CpuField& field){
    std::array<unsigned char,64> first{},second{};
    return safe_copy(first.data(),reinterpret_cast<void*>(field.address),64)&&safe_copy(second.data(),reinterpret_cast<void*>(field.address),64)&&
        first==field.bytes&&second==field.bytes;
}
bool live_field_root(){
    const auto root=cpuFields.root_field();if(!root)return false;
    if(field_bytes(*root))return true;clear_fields(7);return false;
}
void write_buffer(ID3D11DeviceContext* context,ID3D11Resource* resource,const void* data,uint32_t size,bool complete,
                  const Mapping* mapping=nullptr,uint64_t caller=0){
    const auto cid=identity(context),rid=identity(resource);
    if(!cid||!rid)return;

    thread_local std::array<unsigned char,65536> copied;
    thread_local std::array<Camera,64> candidates;
    Match match{};bool owned=false;auto status=packet_status(packetLink);CpuField field{};
    cpuFields.ensure(generation.load());
    if(complete&&data&&size<=copied.size()&&safe_copy(copied.data(),data,size)){
        if(mapping&&(mapping->api==1||mapping->api==2)&&live_field_root()){
            const auto possible=cpuFields.gather(reinterpret_cast<uintptr_t>(data),size);
            if(possible.count==1){const auto& candidate=possible.values[0];
                if(std::memcmp(copied.data()+candidate.address-reinterpret_cast<uintptr_t>(data),candidate.bytes.data(),64))invalidate_fields(candidate.address,64,7);}
            field=cpuFields.select(reinterpret_cast<uintptr_t>(data),size,copied.data());
            if(field.version&&cpuFields.current(field)&&field_bytes(field)&&live_field_root())
                match={field.camera.id,field.camera.epoch,field.camera.source,uint32_t(field.address-reinterpret_cast<uintptr_t>(data)),1,1,field.camera.slot};
            else field={};
        }
        if(!match.camera&&status==LinkStatus::Valid){
            const auto& camera=packetLink.owner.camera;
            match=match_view(copied.data(),size,&camera,1,generation.load(),camera.epoch,now(),UINT64_MAX);
            owned=match.camera&&packet_current(packetLink);
            if(!owned){status=match.camera?LinkStatus::ChangedDuringUpload:LinkStatus::UploadMismatch;match={};}
        }
        if(!match.camera){
            AcquireSRWLockShared(&stateLock);candidates=cameraRing;ReleaseSRWLockShared(&stateLock);
            match=match_view(copied.data(),size,candidates.data(),candidates.size(),generation.load(),scopeEpoch,now(),frequency/2);
        }
    }
    auto e=event(WriteEvent);e.context=cid;e.pointer=reinterpret_cast<uintptr_t>(resource);
    e.resource=rid;e.version=next();e.bytes=size;e.flags=uint32_t(complete);e.match=match;
    e.linkReason=uint32_t(status);
    if(lastPacketRead.owner.generation==generation.load()){
        e.lastRead=lastPacketRead.read;e.lastCamera=lastPacketRead.owner.camera.id;
        e.clearCaller=lastLinkClear.caller;e.clearPacket=lastLinkClear.packet;e.clearReason=lastLinkClear.reason;
    }
    e.unmapCaller=caller;
    e.uploadSource=reinterpret_cast<uintptr_t>(data);
    if(mapping){e.uploadApi=mapping->api;e.uploadCaller=mapping->caller;e.uploadStack=mapping->stack;e.stackSize=mapping->stackSize;if(mapping->api==3)e.mapCaller=mapping->caller;}
    if(field.version){e.fieldVersion=field.version;e.fieldRoot=field.root;e.fieldProof=field.proof;e.fieldScope=field.scope;e.fieldAddress=field.address;}
    if(owned){e.packet=packetLink.owner.pointer;e.packetRevision=packetLink.owner.revision;e.packetRead=packetLink.read;}
    if(match.camera)std::memcpy(e.camera.view,copied.data()+match.offset,64);
    AcquireSRWLockExclusive(&stateLock);
    if(auto c=current_context(cid)){
        c->record.stamp.traced=1;c->record.write(rid,e.version,match);e.stamp.record=c->record.stamp.record;
        for(size_t i=0;i<c->record.count;++i)if(c->record.buffers[i].resource==rid){c->writes[i]=e;c->emitted[i]=false;break;}
    }

    ReleaseSRWLockExclusive(&stateLock);
}
using CoordinatorFn=void(*)();
using BuilderFn=void(*)(void*,uint32_t,uint32_t);
using PacketConsumerFn=void(*)(void*);
CoordinatorFn originalCoordinator{};BuilderFn originalBuilder{};PacketConsumerFn originalPacketConsumer{};
void reset_state_snapshot_knowledge();
void begin_trace(){
    reset_state_snapshot_knowledge();
    const auto gen=generation.fetch_add(1)+1;
    AcquireSRWLockExclusive(&stateLock);packetOwners={};rendererCopies={};mappings={};ReleaseSRWLockExclusive(&stateLock);
    windowEnd.store(0);const auto start=now();
    auto e=event(Begin);e.gen=gen;e.bytes=seconds;e.resource=durationMilliseconds;e.version=frequency;e.count=stride;push(e);
    deadline.store(start+frequency*durationMilliseconds/1000);
    P5RVrCpuCapture.store(1);
}
void coordinator(){
    if(pendingArm.load()){
        DWORD pid{};GetWindowThreadProcessId(GetForegroundWindow(),&pid);
        if(pid==GetCurrentProcessId()&&pendingArm.exchange(false))begin_trace();
    }
    const auto previous=scopeEpoch;
    scopeEpoch=epochs.fetch_add(1)+1;
    const bool selected=armed()&&(continuous.load(std::memory_order_relaxed)||(scopeEpoch-1)%stride<2);
    if(selected){windowEnd.store(now()+frequency/30);push(event(EpochBegin));}
    if(auto client=camera_interop::client(&cameraInterop))client->coordinator();else originalCoordinator();
    if(selected)push(event(EpochEnd));
    scopeEpoch=previous;
}
bool read_camera(Camera& c,void* source){
    std::array<unsigned char,0x1b8> bytes{};
    if(!safe_copy(bytes.data(),source,bytes.size()))return false;
    std::memcpy(c.view,bytes.data()+0x20,64);std::memcpy(c.projection,bytes.data()+0x60,64);
    std::memcpy(c.inputs,bytes.data()+0x1a0,16);
    std::memcpy(c.sourceView,c.view,64);std::memcpy(&c.roll,bytes.data()+0x1b0,4);
    std::memcpy(&c.parent,bytes.data()+8,8);
    if(c.parent&&!safe_copy(c.parentView,reinterpret_cast<void*>(c.parent+0x20),64))return false;
    if(!c.parent)std::fill_n(c.parentView,16,0.f);
    return valid_camera(c)&&std::isfinite(c.roll);
}
bool capture_completed_packet(Camera& output,const Camera& before,const Camera& after,bool sameDestination){
    std::array<unsigned char,256> first{},second{};
    if(!sameDestination||!before.packet||!safe_copy(first.data(),reinterpret_cast<void*>(before.packet),first.size())||
       !safe_copy(second.data(),reinterpret_cast<void*>(before.packet),second.size()))return false;
    return completed_packet(output,before,after,first.data(),second.data(),first.size(),sameDestination);
}
bool packet_destination(uint32_t nativeSlot,size_t packetSlot,uint64_t packet){
    uint32_t slotAfter{};uint64_t pointerAfter{};
    return packet&&packetSlot<4&&safe_copy(&slotAfter,reinterpret_cast<void*>(game_base+0x2530ea4),4)&&
        slotAfter==nativeSlot&&safe_copy(&pointerAfter,reinterpret_cast<void*>(game_base+0x252ef18+packetSlot*8),8)&&pointerAfter==packet;
}
void publish_camera(const Camera& c){
    AcquireSRWLockExclusive(&stateLock);
    bool replaced=false;
    for(auto& old:cameraRing)if(old.id==c.id){old=c;replaced=true;break;}
    if(!replaced){cameraRing[cameraNext++%cameraRing.size()]=c;}
    ReleaseSRWLockExclusive(&stateLock);
}
void builder(void* source,uint32_t index,uint32_t flags){
    const auto caller=reinterpret_cast<uintptr_t>(_ReturnAddress());
    Camera before{};const bool selected=sampling();
    uint32_t nativeSlot{};uint64_t packet{},revision{};size_t packetSlot=4;
    if(generation.load()&&index<2&&safe_copy(&nativeSlot,reinterpret_cast<void*>(game_base+0x2530ea4),4)&&nativeSlot<2){
        packetSlot=size_t(nativeSlot)*2+index;
        safe_copy(&packet,reinterpret_cast<void*>(game_base+0x252ef18+packetSlot*8),8);
        if(packet){revision=next();AcquireSRWLockExclusive(&stateLock);packetOwners.begin(packetSlot,packet,revision,generation.load());ReleaseSRWLockExclusive(&stateLock);}
    }
    bool valid=false;
    if(selected){
        before.id=next();before.epoch=scopeEpoch;before.generation=generation.load();before.qpc=now();
        before.thread=GetCurrentThreadId();before.source=reinterpret_cast<uintptr_t>(source);before.caller=caller;
        before.nativeIndex=index;before.nativeFlags=flags;
        before.packet=packet;before.packetRevision=revision;
        std::array<uintptr_t,2> nodes{};
        if(safe_copy(nodes.data(),reinterpret_cast<void*>(game_base+0x252e3b0),sizeof(nodes)))
            for(unsigned i=0;i<2;++i){uintptr_t s{};if(nodes[i]&&safe_copy(&s,reinterpret_cast<void*>(nodes[i]+0x10),8)&&s==before.source)before.slot=i;}
        valid=read_camera(before,source);
    }

    if(auto client=camera_interop::client(&cameraInterop))client->builder(source,index,flags);else originalBuilder(source,index,flags);
    if(valid){
        auto after=before;
        const bool post=read_camera(after,source);
        if(!post)after=before;
        const bool stable=post&&stable_source(before,after);
        Camera effective{};
        if(stable&&revision&&capture_completed_packet(effective,before,after,packet_destination(nativeSlot,packetSlot,packet))&&
           packet_destination(nativeSlot,packetSlot,packet))after=effective;

        after.qpc=now();auto e=event(CameraEvent);e.flags=uint32_t(stable);
        if(revision){AcquireSRWLockExclusive(&stateLock);packetOwners.publish(packetSlot,revision,after,after.packetValid!=0);ReleaseSRWLockExclusive(&stateLock);}
        e.camera=after;
        if(stable)publish_camera(after);
        push(e);
    }else if(revision){AcquireSRWLockExclusive(&stateLock);packetOwners.publish(packetSlot,revision,{},false);ReleaseSRWLockExclusive(&stateLock);}
}
void packet_consumer(void* pointer){
    const auto caller=reinterpret_cast<uintptr_t>(_ReturnAddress());
    PacketLink link{};uint32_t clearReason{};const bool active=armed();
    if(active){
        packetLink={};
        AcquireSRWLockShared(&stateLock);link.owner=packetOwners.lookup(reinterpret_cast<uintptr_t>(pointer),generation.load());ReleaseSRWLockShared(&stateLock);
        if(!link.owner.valid){clearReason=1;link={};}
        else if(!packet_bytes(link.owner.pointer,link.owner.camera)){clearReason=2;link={};}
    }
    originalPacketConsumer(pointer);
    if(link.owner.valid){
        auto e=event(PacketReadEvent);e.packet=link.owner.pointer;e.packetRevision=link.owner.revision;e.camera=link.owner.camera;e.resource=caller;
        link.read=e.seq;
        if(packet_current(link)){packetLink=link;lastPacketRead=link;lastLinkClear={};push(e);}
        else clearReason=3;
    }
    if(active&&clearReason){
        lastLinkClear={caller,reinterpret_cast<uintptr_t>(pointer),clearReason};
        if(sampling()&&lastPacketRead.owner.generation==generation.load()){
            auto e=event(LinkClearEvent);e.pointer=reinterpret_cast<uintptr_t>(pointer);e.resource=caller;e.result=int32_t(clearReason);
            e.lastRead=lastPacketRead.read;e.lastCamera=lastPacketRead.owner.camera.id;push(e);
        }
    }
}

struct PendingMatrix {uint64_t destination{},source{},caller{},revision{},scope{};PacketOwner owner{};uint64_t reader{};bool selected{},tracked{},fieldRoot{};};
thread_local std::array<PendingMatrix,4> pendingMatrices;
thread_local unsigned matrixDepth{};
#ifdef P5RVR_TRACE_TESTING
uint64_t matrixTestRenderer{},matrixTestCaller{};
#endif
extern "C" void P5RVrMatrixBefore(void* destination,const void* source,uint64_t caller){
    const auto depth=matrixDepth++;if(depth>=pendingMatrices.size())return;
    auto& p=pendingMatrices[depth];p={};
    if(!armed())return;
    cpuFields.ensure(generation.load());invalidate_fields(reinterpret_cast<uintptr_t>(destination),64,1);
    p.destination=reinterpret_cast<uintptr_t>(destination);p.source=reinterpret_cast<uintptr_t>(source);p.caller=caller;p.selected=sampling();
    uint64_t renderer{};
    bool rendererReadable=safe_copy(&renderer,reinterpret_cast<void*>(game_base+0x2535520),8);
#ifdef P5RVR_TRACE_TESTING
    if(matrixTestRenderer){renderer=matrixTestRenderer;rendererReadable=true;p.caller=matrixTestCaller;}
#endif
    const bool target=rendererReadable&&renderer&&p.destination==renderer+0xf0;
    if(target){clear_fields(4);cpuFields.begin_root(generation.load(),p.destination);p.scope=cpuFields.scope;p.fieldRoot=true;}
    bool known=target;
    if(!known){AcquireSRWLockShared(&stateLock);for(const auto& c:rendererCopies.copies)known=known||c.destination==p.destination;ReleaseSRWLockShared(&stateLock);}
    if(!known)return;
    AcquireSRWLockExclusive(&stateLock);
    if(known){p.revision=next();p.tracked=rendererCopies.begin(p.destination,p.revision,generation.load());if(!p.tracked)lose(RendererCapacity);}
    if(p.selected&&p.tracked&&p.source>=64)p.owner=packetOwners.lookup(p.source-64,generation.load());
    ReleaseSRWLockExclusive(&stateLock);
    if(p.owner.valid&&!packet_current({p.owner,1}))p.owner={};
    if(p.owner.valid&&packetLink.owner.revision==p.owner.revision&&packetLink.owner.pointer==p.owner.pointer)p.reader=packetLink.read;
}
extern "C" void P5RVrMatrixAfter(){
    if(!matrixDepth)return;const auto depth=--matrixDepth;if(depth>=pendingMatrices.size())return;
    auto& p=pendingMatrices[depth];if(!p.tracked)return;
    bool valid=p.selected&&p.owner.valid&&packet_current({p.owner,1});
    const bool knownCaller=p.caller==game_base+0x1a22db||p.caller==game_base+0x1a116a;
    std::array<float,16> copied{},expected{};
    bool readable=safe_copy(copied.data(),reinterpret_cast<void*>(p.destination),64);
    if(p.owner.valid)for(size_t row=0;row<4;++row)for(size_t col=0;col<4;++col)expected[row*4+col]=p.owner.camera.view[col*4+row];
    const bool bytesMatch=readable&&!std::memcmp(copied.data(),expected.data(),64);
    valid=valid&&knownCaller&&bytesMatch;
    RendererCopy copy{p.destination,p.revision,generation.load(),p.owner.camera.id,p.owner.camera.epoch,p.owner.pointer,p.owner.revision,p.reader,valid};
    AcquireSRWLockExclusive(&stateLock);const bool current=rendererCopies.publish(copy);ReleaseSRWLockExclusive(&stateLock);
    if(p.selected){auto e=event(RendererCopyEvent);e.pointer=p.destination;e.resource=p.source;e.version=p.revision;e.execute=p.caller;e.fieldScope=p.scope;
        e.camera=p.owner.camera;e.packet=p.owner.pointer;e.packetRevision=p.owner.revision;e.packetRead=p.reader;e.flags=uint32_t(valid&&current);
        e.result=!p.owner.valid?1:!knownCaller?2:!bytesMatch?3:!valid?4:!current?5:0;
        if(valid&&current&&p.fieldRoot&&p.scope==cpuFields.scope){
            CpuField root{};root.address=p.destination;root.version=p.revision;root.root=root.proof=e.seq;
            root.generation=generation.load();root.scope=cpuFields.scope;root.camera=p.owner.camera;
            std::memcpy(root.bytes.data(),copied.data(),64);if(!cpuFields.add(root))lose(FieldCapacity);
        }
        std::memcpy(e.camera.view,copied.data(),64);push(e);}
}

struct PendingCpuCopy {uint64_t destination{},source{},bytes{},caller{},scope{};FieldSet sources{};};
thread_local std::array<PendingCpuCopy,4> pendingCpuCopies;
thread_local unsigned cpuCopyDepth{};
void cpu_copy_before(void* destination,const void* source,uint64_t bytes,uint64_t caller,bool fill){
    const auto depth=cpuCopyDepth++;if(depth>=pendingCpuCopies.size()){if(armed()){cpuFields.clear();lose(CpuCopyDepth);}return;}
    auto& p=pendingCpuCopies[depth];p={};if(!armed())return;
    cpuFields.ensure(generation.load());if(!cpuFields.rootAddress)return;
    p.destination=reinterpret_cast<uintptr_t>(destination);p.source=reinterpret_cast<uintptr_t>(source);p.bytes=bytes;p.caller=caller;
    if(!fill&&p.destination==p.source)return;
    if(!fill&&address_range(p.source,bytes)&&bytes<=16*1024*1024&&!intersects(p.source,bytes,p.destination,bytes)&&live_field_root()){
        const auto found=cpuFields.gather(p.source,bytes);
        for(size_t i=0;i<found.count;++i)if(field_bytes(found.values[i]))p.sources.values[p.sources.count++]=found.values[i];
    }
    invalidate_fields(p.destination,bytes,fill?3:2);p.scope=cpuFields.scope;
}
extern "C" void P5RVrCpuCopyBefore(void* destination,const void* source,uint64_t bytes,uint64_t caller){cpu_copy_before(destination,source,bytes,caller,false);}
extern "C" void P5RVrCpuFillBefore(void* destination,uint64_t,uint64_t bytes,uint64_t caller){cpu_copy_before(destination,nullptr,bytes,caller,true);}
extern "C" void P5RVrCpuCopyAfter(){
    if(!cpuCopyDepth)return;const auto depth=--cpuCopyDepth;if(depth>=pendingCpuCopies.size())return;
    auto& p=pendingCpuCopies[depth];if(!p.sources.count||p.scope!=cpuFields.scope||!live_field_root())return;
    for(size_t i=0;i<p.sources.count;++i){const auto& source=p.sources.values[i];
        if(!cpuFields.current(source)||!field_bytes(source))continue;
        auto destination=source;destination.address=p.destination+(source.address-p.source);
        if(!field_bytes(destination))continue;
        auto e=event(FieldCopyEvent);destination.version=next();destination.proof=e.seq;
        e.pointer=destination.address;e.resource=source.address;e.fieldVersion=destination.version;e.sourceVersion=source.version;
        e.fieldRoot=source.root;e.fieldScope=source.scope;e.fieldProof=source.proof;e.cpuSource=p.source;e.cpuDestination=p.destination;
        e.bytes=uint32_t(p.bytes);e.execute=p.caller;e.camera=source.camera;e.flags=1;
        if(!cpuFields.add(destination)){lose(FieldCapacity);break;}
        std::memcpy(e.camera.view,destination.bytes.data(),64);push(e);
    }
}

using MapFn=HRESULT(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11Resource*,UINT,D3D11_MAP,UINT,D3D11_MAPPED_SUBRESOURCE*);
void resource_operation(ID3D11DeviceContext*,ID3D11Resource*,ID3D11Resource*,uint32_t,bool,uint32_t sourceSub=0,uint32_t destinationSub=0);
using UnmapFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11Resource*,UINT);
using UpdateFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11Resource*,UINT,const D3D11_BOX*,const void*,UINT,UINT);
using Update1Fn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*,ID3D11Resource*,UINT,const D3D11_BOX*,const void*,UINT,UINT,UINT);
using CopyFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11Resource*,ID3D11Resource*);
using CopyRegionFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11Resource*,UINT,UINT,UINT,UINT,ID3D11Resource*,UINT,const D3D11_BOX*);
using CopyRegion1Fn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*,ID3D11Resource*,UINT,UINT,UINT,UINT,ID3D11Resource*,UINT,const D3D11_BOX*,UINT);
using FinishFn=HRESULT(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,BOOL,ID3D11CommandList**);
MapFn originalMap[2]{};UnmapFn originalUnmap[2]{};UpdateFn originalUpdate[2]{};Update1Fn originalUpdate1[2]{};
CopyFn originalCopy[2]{};CopyRegionFn originalCopyRegion[2]{};FinishFn originalFinish[2]{};
CopyRegion1Fn originalCopyRegion1[2]{};
void invalidate_version(uint64_t cid,uint64_t rid){
    AcquireSRWLockExclusive(&stateLock);
    for(auto& c:contexts)if(c.identity==cid){
        auto existing=c.record.lookup(rid);if(existing.version)c.record.write(rid,next(),{});break;
    }
    ReleaseSRWLockExclusive(&stateLock);
}
HRESULT STDMETHODCALLTYPE mapped(ID3D11DeviceContext* ctx,ID3D11Resource* resource,UINT sub,D3D11_MAP type,UINT flags,D3D11_MAPPED_SUBRESOURCE* out){
    const auto hr=original_for(originalMap,ctx)(ctx,resource,sub,type,flags,out);
    if(SUCCEEDED(hr)&&out&&out->pData&&armed()){
        D3D11_BUFFER_DESC desc{};const bool cameraBuffer=sub==0&&buffer_desc(resource,desc);
        Mapping record{identity(ctx),identity(resource),out->pData,cameraBuffer?desc.ByteWidth:0u,uint32_t(type),sub};record.caller=reinterpret_cast<uintptr_t>(_ReturnAddress());record.api=3;
        if(cameraBuffer&&desc.ByteWidth==7168&&sampling()){void* frames[6]{};record.stackSize=CaptureStackBackTrace(0,6,frames,nullptr);for(uint32_t i=0;i<record.stackSize;++i)record.stack[i]=reinterpret_cast<uintptr_t>(frames[i]);}
        AcquireSRWLockExclusive(&stateLock);auto it=std::find_if(mappings.begin(),mappings.end(),[](const auto& m){return !m.context;});if(it!=mappings.end())*it=record;else lose(MappingCapacity);ReleaseSRWLockExclusive(&stateLock);
    }
    return hr;
}
void STDMETHODCALLTYPE unmapped(ID3D11DeviceContext* ctx,ID3D11Resource* resource,UINT sub){
    if(armed()){
        const auto cid=identity(ctx),rid=identity(resource);Mapping m{};
        AcquireSRWLockExclusive(&stateLock);for(auto& item:mappings)if(item.context==cid&&item.resource==rid&&item.subresource==sub){m=item;item={};break;}ReleaseSRWLockExclusive(&stateLock);
        if(m.context&&m.mapType!=D3D11_MAP_READ){
            if(m.mapType==D3D11_MAP_WRITE_DISCARD)resource_operation(ctx,nullptr,resource,2,false,0,sub);
            else if(m.mapType==D3D11_MAP_WRITE||m.mapType==D3D11_MAP_WRITE_NO_OVERWRITE)resource_operation(ctx,nullptr,resource,2,true,0,sub);
            else resource_operation(ctx,nullptr,resource,5,false,0,sub);
        }else if(!m.context)resource_operation(ctx,nullptr,resource,5,false,0,sub);
        D3D11_BUFFER_DESC desc{};
        if(sub==0&&buffer_desc(resource,desc)&&(!m.context||m.mapType!=D3D11_MAP_READ)){
            if(sampling()&&m.context)write_buffer(ctx,resource,m.data,desc.ByteWidth,m.mapType==D3D11_MAP_WRITE_DISCARD,&m,reinterpret_cast<uintptr_t>(_ReturnAddress()));
            else invalidate_version(cid,rid);
        }
    }
    original_for(originalUnmap,ctx)(ctx,resource,sub);
}
void update_observation(ID3D11DeviceContext* ctx,ID3D11Resource* resource,UINT sub,const D3D11_BOX* box,const void* data,uint32_t api,uint64_t caller){
    if(armed()&&sub==0){D3D11_BUFFER_DESC desc{};if(buffer_desc(resource,desc)){
        if(sampling()){
            Mapping info{};info.api=api;info.caller=caller;
            if(desc.ByteWidth==7168){void* frames[6]{};info.stackSize=CaptureStackBackTrace(0,6,frames,nullptr);
                for(uint32_t i=0;i<info.stackSize;++i)info.stack[i]=reinterpret_cast<uintptr_t>(frames[i]);}
            write_buffer(ctx,resource,data,desc.ByteWidth,!box,&info);
        }
        else invalidate_version(identity(ctx),identity(resource));
    }}
}
void resource_operation(ID3D11DeviceContext* ctx,ID3D11Resource* source,ID3D11Resource* destination,uint32_t operation,bool partial,uint32_t sourceSub,uint32_t destinationSub){
    if(!armed())return;
    ResourceOp op{};op.source=source?identity(source):0;op.destination=destination?identity(destination):0;op.operation=operation;
    op.partial=uint32_t(partial);op.sourceSub=sourceSub;op.destinationSub=destinationSub;op.simple=1;
    op.sourceRef=capture_resource_ref(source);op.destinationRef=capture_resource_ref(destination);op.sourceDimension=op.sourceRef.dimension;op.destinationDimension=op.destinationRef.dimension;
    if(operation!=6){
        if(!destination||!op.destinationDimension)return;
        if(!op.destinationRef.simple||(source&&!op.sourceRef.simple)||(source&&op.sourceDimension!=op.destinationDimension))op.simple=0;
        if(op.destinationDimension==D3D11_RESOURCE_DIMENSION_BUFFER){
            if(partial&&(operation==1||operation==2))op.simple=0;
            if(source&&operation==1&&!partial){ComPtr<ID3D11Buffer> sb,db;D3D11_BUFFER_DESC sd{},dd{};
                if(FAILED(source->QueryInterface(IID_PPV_ARGS(&sb)))||FAILED(destination->QueryInterface(IID_PPV_ARGS(&db))))op.simple=0;
                else{sb->GetDesc(&sd);db->GetDesc(&dd);if(sd.ByteWidth!=dd.ByteWidth)op.simple=0;}}
        }
        if(source&&operation==1&&!partial&&op.destinationDimension==D3D11_RESOURCE_DIMENSION_TEXTURE2D){
            ComPtr<ID3D11Texture2D> st,dt;D3D11_TEXTURE2D_DESC sd{},dd{};
            if(FAILED(source->QueryInterface(IID_PPV_ARGS(&st)))||FAILED(destination->QueryInterface(IID_PPV_ARGS(&dt))))op.simple=0;
            else{st->GetDesc(&sd);dt->GetDesc(&dd);if(sd.Width!=dd.Width||sd.Height!=dd.Height||sd.Format!=dd.Format)op.simple=0;}
        }
        if(operation==4||operation==8)op.simple=0;
    }
    if(operation==6){
        ComPtr<ID3D11Device> device;ctx->GetDevice(&device);op.uavSlots=device&&device->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1?64u:8u;
        ComPtr<ID3D11ComputeShader> cs;ctx->CSGetShader(&cs,nullptr,&op.csClasses);op.csCode=shader_facts(cs.Get());
        ID3D11ShaderResourceView* inputs[128]{};ID3D11Buffer* constants[14]{};ctx->CSGetShaderResources(0,128,inputs);ctx->CSGetConstantBuffers(0,14,constants);
        for(size_t i=0;i<128;++i){op.csInputs[i]=capture_srv_ref(inputs[i]);if(inputs[i])inputs[i]->Release();}
        for(size_t i=0;i<14;++i){op.csConstants[i]=capture_resource_ref(constants[i]);if(constants[i])constants[i]->Release();}
        ID3D11UnorderedAccessView* views[64]{};ctx->CSGetUnorderedAccessViews(0,op.uavSlots,views);
        for(uint32_t i=0;i<op.uavSlots;++i)if(views[i]){
            op.uavBound|=uint64_t(1)<<i;ComPtr<ID3D11Resource> r;views[i]->GetResource(&r);D3D11_UNORDERED_ACCESS_VIEW_DESC desc{};views[i]->GetDesc(&desc);views[i]->Release();
            auto ref=capture_resource_ref(r.Get());op.uavResources[i]=ref.resource;op.uavDimensions[i]=ref.dimension;
            if(desc.ViewDimension==D3D11_UAV_DIMENSION_BUFFER)op.uavFlags[i]=desc.Buffer.Flags;
            if(!ref.simple||op.uavFlags[i]&(D3D11_BUFFER_UAV_FLAG_APPEND|D3D11_BUFFER_UAV_FLAG_COUNTER))op.simple=0;
        }
        if(source){ComPtr<ID3D11Buffer> args;D3D11_BUFFER_DESC d{};if(SUCCEEDED(source->QueryInterface(IID_PPV_ARGS(&args))))args->GetDesc(&d);
            op.argumentValid=uint32_t(op.sourceRef.simple&&(d.MiscFlags&D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS)&&sourceSub%4==0&&sourceSub<=d.ByteWidth&&d.ByteWidth-sourceSub>=12);if(!op.argumentValid)op.simple=0;}
    }
    auto e=event(ResourceEvent);e.context=identity(ctx);passes::Run flushed{};
    AcquireSRWLockExclusive(&stateLock);if(auto c=current_context(e.context)){c->record.stamp.traced=1;e.stamp.record=c->record.stamp.record;flushed=c->run;c->run={};op.uavKnown=c->knowledge.computeUavs;op.csKnown=c->knowledge.computeShader;op.csInputKnown=c->knowledge.csInputs;op.csConstantKnown=c->knowledge.csConstants;}ReleaseSRWLockExclusive(&stateLock);
    if(operation==6){const auto required=op.uavSlots==64?~uint64_t(0):uint64_t(255);if((op.uavKnown&required)!=required)op.simple=0;}
    e.operation=op;
    push_run(flushed);push(e);
}
void STDMETHODCALLTYPE updated(ID3D11DeviceContext* ctx,ID3D11Resource* resource,UINT sub,const D3D11_BOX* box,const void* data,UINT row,UINT depth){
    if(updateDepth++==0){resource_operation(ctx,nullptr,resource,2,box!=nullptr,0,sub);update_observation(ctx,resource,sub,box,data,1,reinterpret_cast<uintptr_t>(_ReturnAddress()));}
    original_for(originalUpdate,ctx)(ctx,resource,sub,box,data,row,depth);--updateDepth;
}
void STDMETHODCALLTYPE updated1(ID3D11DeviceContext1* ctx,ID3D11Resource* resource,UINT sub,const D3D11_BOX* box,const void* data,UINT row,UINT depth,UINT flags){
    if(updateDepth++==0){resource_operation(ctx,nullptr,resource,2,box!=nullptr,0,sub);update_observation(ctx,resource,sub,box,data,2,reinterpret_cast<uintptr_t>(_ReturnAddress()));}
    original_for(originalUpdate1,ctx)(ctx,resource,sub,box,data,row,depth,flags);--updateDepth;
}
void invalidate_copy(ID3D11DeviceContext* ctx,ID3D11Resource* resource){
    if(armed()){D3D11_BUFFER_DESC desc{};if(buffer_desc(resource,desc)){
        if(sampling())write_buffer(ctx,resource,nullptr,desc.ByteWidth,false);
        else invalidate_version(identity(ctx),identity(resource));
    }}
}
void STDMETHODCALLTYPE copied(ID3D11DeviceContext* ctx,ID3D11Resource* dst,ID3D11Resource* src){resource_operation(ctx,src,dst,1,false);invalidate_copy(ctx,dst);original_for(originalCopy,ctx)(ctx,dst,src);}
void STDMETHODCALLTYPE copied_region(ID3D11DeviceContext* ctx,ID3D11Resource* dst,UINT sub,UINT x,UINT y,UINT z,ID3D11Resource* src,UINT sourceSub,const D3D11_BOX* box){
    resource_operation(ctx,src,dst,1,true,sourceSub,sub);invalidate_copy(ctx,dst);original_for(originalCopyRegion,ctx)(ctx,dst,sub,x,y,z,src,sourceSub,box);
}
void STDMETHODCALLTYPE copied_region1(ID3D11DeviceContext1* ctx,ID3D11Resource* dst,UINT sub,UINT x,UINT y,UINT z,ID3D11Resource* src,UINT sourceSub,const D3D11_BOX* box,UINT flags){
    resource_operation(ctx,src,dst,1,true,sourceSub,sub);invalidate_copy(ctx,dst);original_for(originalCopyRegion1,ctx)(ctx,dst,sub,x,y,z,src,sourceSub,box,flags);
}
using ClearRtvFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11RenderTargetView*,const FLOAT*);
using ClearUavUintFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11UnorderedAccessView*,const UINT*);
using ClearUavFloatFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11UnorderedAccessView*,const FLOAT*);
using ClearDsvFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11DepthStencilView*,UINT,FLOAT,UINT8);
using MipsFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11ShaderResourceView*);
using ResolveFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11Resource*,UINT,ID3D11Resource*,UINT,DXGI_FORMAT);
using DispatchFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,UINT,UINT);
using DispatchIndirectFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11Buffer*,UINT);
using DiscardResourceFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*,ID3D11Resource*);
using DiscardViewFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*,ID3D11View*);
using ClearViewFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*,ID3D11View*,const FLOAT*,const D3D11_RECT*,UINT);
using DiscardView1Fn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*,ID3D11View*,const D3D11_RECT*,UINT);
ClearRtvFn originalClearRtv[2]{};ClearUavUintFn originalClearUavUint[2]{};ClearUavFloatFn originalClearUavFloat[2]{};ClearDsvFn originalClearDsv[2]{};
MipsFn originalMips[2]{};ResolveFn originalResolve[2]{};DispatchFn originalDispatch[2]{};DispatchIndirectFn originalDispatchIndirect[2]{};
DiscardResourceFn originalDiscardResource[2]{};DiscardViewFn originalDiscardView[2]{};ClearViewFn originalClearView[2]{};DiscardView1Fn originalDiscardView1[2]{};
template<class View> void view_operation(ID3D11DeviceContext* c,View* view,uint32_t op,bool partial=false){if(!armed()||!view)return;ComPtr<ID3D11Resource> resource;view->GetResource(&resource);resource_operation(c,nullptr,resource.Get(),op,partial);}
void STDMETHODCALLTYPE clear_rtv(ID3D11DeviceContext* c,ID3D11RenderTargetView* v,const FLOAT* f){view_operation(c,v,3);original_for(originalClearRtv,c)(c,v,f);}
bool uav_partial(ID3D11UnorderedAccessView* view){
    if(!view)return true;ComPtr<ID3D11Resource> resource;view->GetResource(&resource);ComPtr<ID3D11Buffer> buffer;if(FAILED(resource.As(&buffer)))return false;
    D3D11_BUFFER_DESC bd{};buffer->GetDesc(&bd);D3D11_UNORDERED_ACCESS_VIEW_DESC vd{};view->GetDesc(&vd);UINT elementBytes=bd.StructureByteStride;
    if(!elementBytes){if(vd.Buffer.Flags&D3D11_BUFFER_UAV_FLAG_RAW)elementBytes=4;else switch(vd.Format){case DXGI_FORMAT_R32_UINT:case DXGI_FORMAT_R32_SINT:case DXGI_FORMAT_R32_FLOAT:elementBytes=4;break;case DXGI_FORMAT_R32G32B32A32_UINT:case DXGI_FORMAT_R32G32B32A32_FLOAT:elementBytes=16;break;default:break;}}
    return vd.ViewDimension!=D3D11_UAV_DIMENSION_BUFFER||vd.Buffer.FirstElement!=0||!elementBytes||uint64_t(vd.Buffer.NumElements)*elementBytes!=bd.ByteWidth;
}
void STDMETHODCALLTYPE clear_uav_uint(ID3D11DeviceContext* c,ID3D11UnorderedAccessView* v,const UINT* f){view_operation(c,v,3,uav_partial(v));original_for(originalClearUavUint,c)(c,v,f);}
bool float_clear_supported(ID3D11UnorderedAccessView* view){
    if(!view)return false;D3D11_UNORDERED_ACCESS_VIEW_DESC d{};view->GetDesc(&d);
    switch(d.Format){
    case DXGI_FORMAT_R32G32B32A32_FLOAT:case DXGI_FORMAT_R32G32B32_FLOAT:case DXGI_FORMAT_R32G32_FLOAT:case DXGI_FORMAT_R32_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_FLOAT:case DXGI_FORMAT_R16G16_FLOAT:case DXGI_FORMAT_R16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_UNORM:case DXGI_FORMAT_R16G16B16A16_SNORM:
    case DXGI_FORMAT_R16G16_UNORM:case DXGI_FORMAT_R16G16_SNORM:case DXGI_FORMAT_R16_UNORM:case DXGI_FORMAT_R16_SNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM:case DXGI_FORMAT_R8G8B8A8_SNORM:case DXGI_FORMAT_R8G8_UNORM:case DXGI_FORMAT_R8G8_SNORM:
    case DXGI_FORMAT_R8_UNORM:case DXGI_FORMAT_R8_SNORM:case DXGI_FORMAT_A8_UNORM:
    case DXGI_FORMAT_R10G10B10A2_UNORM:case DXGI_FORMAT_R11G11B10_FLOAT:return true;
    default:return false;
    }
}
void STDMETHODCALLTYPE clear_uav_float(ID3D11DeviceContext* c,ID3D11UnorderedAccessView* v,const FLOAT* f){view_operation(c,v,float_clear_supported(v)?3u:5u,uav_partial(v));original_for(originalClearUavFloat,c)(c,v,f);}
void STDMETHODCALLTYPE clear_dsv(ID3D11DeviceContext* c,ID3D11DepthStencilView* v,UINT f,FLOAT d,UINT8 s){
    D3D11_DEPTH_STENCIL_VIEW_DESC desc{};if(v)v->GetDesc(&desc);
    const bool depthOnly=desc.Format==DXGI_FORMAT_D16_UNORM||desc.Format==DXGI_FORMAT_D32_FLOAT;
    const bool combined=desc.Format==DXGI_FORMAT_D24_UNORM_S8_UINT||desc.Format==DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    const UINT aspects=depthOnly?D3D11_CLEAR_DEPTH:combined?(D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL):0;
    const bool readonlyDepth=(f&D3D11_CLEAR_DEPTH)&&(desc.Flags&D3D11_DSV_READ_ONLY_DEPTH);
    const bool readonlyStencil=(f&D3D11_CLEAR_STENCIL)&&(desc.Flags&D3D11_DSV_READ_ONLY_STENCIL);
    const bool valid=aspects&&f&&!(f&~aspects)&&!readonlyDepth&&!readonlyStencil&&
        (!(f&D3D11_CLEAR_DEPTH)||(std::isfinite(d)&&d>=0&&d<=1));
    view_operation(c,v,valid?3u:5u,valid&&f!=aspects);original_for(originalClearDsv,c)(c,v,f,d,s);
}
void STDMETHODCALLTYPE mips(ID3D11DeviceContext* c,ID3D11ShaderResourceView* v){view_operation(c,v,5);original_for(originalMips,c)(c,v);}
void STDMETHODCALLTYPE resolve(ID3D11DeviceContext* c,ID3D11Resource* dst,UINT ds,ID3D11Resource* src,UINT ss,DXGI_FORMAT f){resource_operation(c,src,dst,4,false,ss,ds);original_for(originalResolve,c)(c,dst,ds,src,ss,f);}
void STDMETHODCALLTYPE dispatch(ID3D11DeviceContext* c,UINT x,UINT y,UINT z){resource_operation(c,nullptr,nullptr,6,false);original_for(originalDispatch,c)(c,x,y,z);}
void STDMETHODCALLTYPE dispatch_indirect(ID3D11DeviceContext* c,ID3D11Buffer* b,UINT offset){resource_operation(c,b,nullptr,6,true,offset);original_for(originalDispatchIndirect,c)(c,b,offset);}
void STDMETHODCALLTYPE discard_resource(ID3D11DeviceContext1* c,ID3D11Resource* r){resource_operation(c,nullptr,r,5,false);original_for(originalDiscardResource,c)(c,r);}
void STDMETHODCALLTYPE discard_view(ID3D11DeviceContext1* c,ID3D11View* v){view_operation(c,v,5);original_for(originalDiscardView,c)(c,v);}
void STDMETHODCALLTYPE clear_view(ID3D11DeviceContext1* c,ID3D11View* v,const FLOAT* f,const D3D11_RECT* r,UINT n){
    if(armed()){ComPtr<ID3D11RenderTargetView> color;const bool supported=v&&SUCCEEDED(v->QueryInterface(IID_PPV_ARGS(&color)));
        view_operation(c,v,supported?3u:5u,n!=0);}
    original_for(originalClearView,c)(c,v,f,r,n);
}
void STDMETHODCALLTYPE discard_view1(ID3D11DeviceContext1* c,ID3D11View* v,const D3D11_RECT* r,UINT n){view_operation(c,v,5);original_for(originalDiscardView1,c)(c,v,r,n);}
void draw_observation(ID3D11DeviceContext* ctx,uint32_t kind,uint32_t elements,bool argsKnown,uint64_t caller,ID3D11Buffer* arguments=nullptr,UINT argumentOffset=0){
    if(!armed())return;
    const auto captureGeneration=generation.load();const auto cid=identity(ctx);const bool detailed=sampling();
    if(!detailed){
        passes::Run flushed{};
        AcquireSRWLockExclusive(&stateLock);
        if(auto c=current_context(cid)){++c->record.stamp.totalDraws;flushed=c->run;c->run={};}
        ReleaseSRWLockExclusive(&stateLock);push_run(flushed);return;
    }
    auto pipeline=capture_pass_state(ctx);
    if(arguments){D3D11_BUFFER_DESC desc{};arguments->GetDesc(&desc);pipeline.arguments=capture_resource_ref(arguments);pipeline.argumentOffset=argumentOffset;pipeline.argumentBytes=desc.ByteWidth;
        const uint32_t required=kind==6?20u:16u;pipeline.argumentValid=uint32_t(pipeline.arguments.simple&&(desc.MiscFlags&D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS)&&argumentOffset%4==0&&argumentOffset<=desc.ByteWidth&&desc.ByteWidth-argumentOffset>=required);}

    if(captureGeneration!=generation.load())return;
    const bool isDeferred=ctx->GetType()==D3D11_DEVICE_CONTEXT_DEFERRED;
    ID3D11Buffer* buffers[14]{};UINT first[14]{},counts[14]{};
    ComPtr<ID3D11DeviceContext1> extended;
    if(SUCCEEDED(ctx->QueryInterface(IID_PPV_ARGS(&extended))))extended->VSGetConstantBuffers1(0,14,buffers,first,counts);
    else{ctx->VSGetConstantBuffers(0,14,buffers);std::fill_n(counts,14,4096u);}
    std::array<uint64_t,14> resources{};
    for(size_t i=0;i<14;++i)if(buffers[i]){resources[i]=identity(buffers[i]);buffers[i]->Release();}
    auto e=event(DrawEvent);e.context=cid;
    thread_local std::array<Event,14> proofs{};size_t proofCount{};bool emit=false;
    std::array<BufferVersion,14> versions{};passes::Run flushed{};
    AcquireSRWLockExclusive(&stateLock);
    if(auto c=current_context(cid)){
        c->record.stamp.traced=1;e.stamp.record=c->record.stamp.record;
        ++c->record.stamp.totalDraws;++c->record.stamp.sampledDraws;
        for(size_t i=0;i<14;++i)if(resources[i]){
            auto v=c->record.lookup(resources[i]);
            const uint64_t start=uint64_t(first[i])*16,end=start+uint64_t(counts[i])*16;
            if(v.match.camera&&(v.match.offset<start||uint64_t(v.match.offset)+64>end))v.match={};
            versions[i]=v;
            if(v.match.camera){e.bound[e.count++]={resources[i],v.version,v.match.camera,v.match.epoch,uint32_t(i),v.match.offset,first[i],counts[i]};}
        }
        c->record.draw(versions.data(),versions.size());
        passes::Run run{};pipeline.resourceKnown=c->knowledge;pipeline.known=c->knowledge.mask;pipeline.inputKnown=c->knowledge.inputs;run.state=pipeline;
        run.generation=generation.load();run.record=e.stamp.record;run.context=cid;run.coreDraw=e.seq;
        run.firstOrdinal=run.lastOrdinal=c->record.stamp.totalDraws;run.draws=1;run.firstQpc=run.lastQpc=e.qpc;
        run.kind=kind;run.caller=caller;run.deferred=uint32_t(isDeferred);
        run.argumentsKnown=uint32_t(argsKnown);run.minimumElements=run.maximumElements=elements;
        for(uint32_t i=0;i<e.count;++i){const auto& v=e.bound[i];run.bindings.versions[v.slot]=v.version;run.bindings.first[v.slot]=v.first;run.bindings.count[v.slot]=v.count;}
        if(c->run.draws&&passes::same_key(c->run,run))passes::extend(c->run,run);
        else{flushed=c->run;c->run=run;emit=true;}
        if(emit)for(uint32_t i=0;i<e.count;++i)for(size_t j=0;j<c->record.count;++j)
            if(c->writes[j].version==e.bound[i].version&&!c->emitted[j]){proofs[proofCount++]=c->writes[j];c->emitted[j]=true;break;}
    }
    ReleaseSRWLockExclusive(&stateLock);
    push_run(flushed);
    if(emit){for(size_t i=0;i<proofCount;++i)push(proofs[i]);push(e);}
}
using DrawIndexedFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,UINT,INT);
using DrawFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,UINT);
using IndexedInstancesFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,UINT,UINT,INT,UINT);
using InstancesFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,UINT,UINT,UINT);
using AutoFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*);
using IndirectFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11Buffer*,UINT);
DrawIndexedFn originalIndexed[2]{};DrawFn originalDraw[2]{};IndexedInstancesFn originalIndexedInstances[2]{};InstancesFn originalInstances[2]{};
AutoFn originalAuto[2]{};IndirectFn originalIndexedIndirect[2]{},originalIndirect[2]{};
void STDMETHODCALLTYPE indexed(ID3D11DeviceContext* c,UINT a,UINT b,INT d){draw_observation(c,1,a,true,reinterpret_cast<uintptr_t>(_ReturnAddress()));original_for(originalIndexed,c)(c,a,b,d);}
void STDMETHODCALLTYPE drawn(ID3D11DeviceContext* c,UINT a,UINT b){draw_observation(c,2,a,true,reinterpret_cast<uintptr_t>(_ReturnAddress()));original_for(originalDraw,c)(c,a,b);}
void STDMETHODCALLTYPE indexed_instances(ID3D11DeviceContext* c,UINT a,UINT b,UINT d,INT e,UINT f){draw_observation(c,3,a,true,reinterpret_cast<uintptr_t>(_ReturnAddress()));original_for(originalIndexedInstances,c)(c,a,b,d,e,f);}
void STDMETHODCALLTYPE instances(ID3D11DeviceContext* c,UINT a,UINT b,UINT d,UINT e){draw_observation(c,4,a,true,reinterpret_cast<uintptr_t>(_ReturnAddress()));original_for(originalInstances,c)(c,a,b,d,e);}
void STDMETHODCALLTYPE automatic(ID3D11DeviceContext* c){draw_observation(c,5,0,false,reinterpret_cast<uintptr_t>(_ReturnAddress()));original_for(originalAuto,c)(c);}
void STDMETHODCALLTYPE indexed_indirect(ID3D11DeviceContext* c,ID3D11Buffer* b,UINT o){draw_observation(c,6,0,false,reinterpret_cast<uintptr_t>(_ReturnAddress()),b,o);original_for(originalIndexedIndirect,c)(c,b,o);}
void STDMETHODCALLTYPE indirect(ID3D11DeviceContext* c,ID3D11Buffer* b,UINT o){draw_observation(c,7,0,false,reinterpret_cast<uintptr_t>(_ReturnAddress()),b,o);original_for(originalIndirect,c)(c,b,o);}
void pipeline_touch(ID3D11DeviceContext* ctx,uint32_t mask,uint32_t start=16,uint32_t count=0){
    if(!armed())return;const auto cid=identity(ctx);
    AcquireSRWLockExclusive(&stateLock);
    if(auto c=current_context(cid)){c->knowledge.touch(mask);c->knowledge.resources(start,count);}
    ReleaseSRWLockExclusive(&stateLock);
}
using TargetsFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,ID3D11RenderTargetView*const*,ID3D11DepthStencilView*);
using TargetsUavFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,ID3D11RenderTargetView*const*,ID3D11DepthStencilView*,UINT,UINT,ID3D11UnorderedAccessView*const*,const UINT*);
using BlendFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11BlendState*,const FLOAT*,UINT);
using DepthFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11DepthStencilState*,UINT);
using RasterFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11RasterizerState*);
using ViewportsFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,const D3D11_VIEWPORT*);
using ScissorsFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,const D3D11_RECT*);
using VsFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11VertexShader*,ID3D11ClassInstance*const*,UINT);
using PsFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11PixelShader*,ID3D11ClassInstance*const*,UINT);
using InputsFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,UINT,ID3D11ShaderResourceView*const*);
using TopologyFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,D3D11_PRIMITIVE_TOPOLOGY);
using ClearFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*);
using SwapFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*,ID3DDeviceContextState*,ID3DDeviceContextState**);
TargetsFn originalTargets[2]{};TargetsUavFn originalTargetsUav[2]{};BlendFn originalBlend[2]{};DepthFn originalDepth[2]{};
RasterFn originalRaster[2]{};ViewportsFn originalViewports[2]{};ScissorsFn originalScissors[2]{};
VsFn originalVs[2]{};PsFn originalPs[2]{};InputsFn originalInputs[2]{};TopologyFn originalTopology[2]{};ClearFn originalClear[2]{};SwapFn originalSwap[2]{};
void STDMETHODCALLTYPE targets(ID3D11DeviceContext* c,UINT n,ID3D11RenderTargetView*const* v,ID3D11DepthStencilView* d){
    if(auto observer=targetObserver.load())observer(c,n,v,d,1);
    original_for(originalTargets,c)(c,n,v,d);pipeline_touch(c,passes::Targets);
}
void STDMETHODCALLTYPE targets_uav(ID3D11DeviceContext* c,UINT n,ID3D11RenderTargetView*const* v,ID3D11DepthStencilView* d,UINT start,UINT count,ID3D11UnorderedAccessView*const* u,const UINT* initial){
    if(n!=D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL)if(auto observer=targetObserver.load())observer(c,n,v,d,2);
    original_for(originalTargetsUav,c)(c,n,v,d,start,count,u,initial);
    if(n!=D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL)pipeline_touch(c,passes::Targets);
}
void STDMETHODCALLTYPE blend(ID3D11DeviceContext* c,ID3D11BlendState* s,const FLOAT* f,UINT m){original_for(originalBlend,c)(c,s,f,m);pipeline_touch(c,passes::Blend);}
void STDMETHODCALLTYPE depth(ID3D11DeviceContext* c,ID3D11DepthStencilState* s,UINT r){original_for(originalDepth,c)(c,s,r);pipeline_touch(c,passes::Depth);}
void STDMETHODCALLTYPE raster(ID3D11DeviceContext* c,ID3D11RasterizerState* s){original_for(originalRaster,c)(c,s);pipeline_touch(c,passes::Raster);}
void STDMETHODCALLTYPE viewports(ID3D11DeviceContext* c,UINT n,const D3D11_VIEWPORT* v){original_for(originalViewports,c)(c,n,v);pipeline_touch(c,passes::Viewports);}
void STDMETHODCALLTYPE scissors(ID3D11DeviceContext* c,UINT n,const D3D11_RECT* r){original_for(originalScissors,c)(c,n,r);pipeline_touch(c,passes::Scissors);}
void STDMETHODCALLTYPE vertex_shader(ID3D11DeviceContext* c,ID3D11VertexShader* s,ID3D11ClassInstance*const* i,UINT n){original_for(originalVs,c)(c,s,i,n);pipeline_touch(c,passes::VertexShader);}
void STDMETHODCALLTYPE pixel_shader(ID3D11DeviceContext* c,ID3D11PixelShader* s,ID3D11ClassInstance*const* i,UINT n){original_for(originalPs,c)(c,s,i,n);pipeline_touch(c,passes::PixelShader);}
void STDMETHODCALLTYPE inputs(ID3D11DeviceContext* c,UINT start,UINT n,ID3D11ShaderResourceView*const* v){original_for(originalInputs,c)(c,start,n,v);pipeline_touch(c,0,start,n);}
void STDMETHODCALLTYPE topology(ID3D11DeviceContext* c,D3D11_PRIMITIVE_TOPOLOGY t){original_for(originalTopology,c)(c,t);pipeline_touch(c,passes::Topology);}
void resource_touch(ID3D11DeviceContext* ctx,unsigned stage,unsigned category,UINT start=0,UINT count=0){
    if(!armed())return;const auto cid=identity(ctx);AcquireSRWLockExclusive(&stateLock);if(auto c=current_context(cid)){auto& k=c->knowledge;
        if(category==0)passes::Knowledge::slots(stage==0?k.vsInputs:stage==1?k.psInputs:k.csInputs,start,count);
        if(category==1){auto& bits=stage==0?k.vsConstants:stage==1?k.psConstants:k.csConstants;for(UINT i=start;i<14&&i-start<count;++i)bits|=1u<<i;}
        if(category==2)for(UINT i=start;i<32&&i-start<count;++i)k.vertexBuffers|=1u<<i;
        if(category==3)k.indexBuffer=1;if(category==4)k.inputLayout=1;if(category==5)k.computeShader=1;
    }ReleaseSRWLockExclusive(&stateLock);
}
InputsFn originalVsInputs[2]{},originalCsInputs[2]{};
void STDMETHODCALLTYPE vs_inputs(ID3D11DeviceContext* c,UINT a,UINT n,ID3D11ShaderResourceView*const* v){original_for(originalVsInputs,c)(c,a,n,v);resource_touch(c,0,0,a,n);}
void STDMETHODCALLTYPE cs_inputs(ID3D11DeviceContext* c,UINT a,UINT n,ID3D11ShaderResourceView*const* v){original_for(originalCsInputs,c)(c,a,n,v);resource_touch(c,2,0,a,n);}
using CbFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,UINT,ID3D11Buffer*const*);
using Cb1Fn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*,UINT,UINT,ID3D11Buffer*const*,const UINT*,const UINT*);
CbFn originalCb[3][2]{};Cb1Fn originalCb1[3][2]{};
template<unsigned Stage>void STDMETHODCALLTYPE constants(ID3D11DeviceContext* c,UINT a,UINT n,ID3D11Buffer*const* b){original_for(originalCb[Stage],c)(c,a,n,b);resource_touch(c,Stage,1,a,n);}
template<unsigned Stage>void STDMETHODCALLTYPE constants1(ID3D11DeviceContext1* c,UINT a,UINT n,ID3D11Buffer*const* b,const UINT* first,const UINT* count){original_for(originalCb1[Stage],c)(c,a,n,b,first,count);resource_touch(c,Stage,1,a,n);}
using VbFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,UINT,ID3D11Buffer*const*,const UINT*,const UINT*);
using IbFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11Buffer*,DXGI_FORMAT,UINT);
using LayoutFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11InputLayout*);
using CsFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11ComputeShader*,ID3D11ClassInstance*const*,UINT);
using CountFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11Buffer*,UINT,ID3D11UnorderedAccessView*);
VbFn originalVb[2]{};IbFn originalIb[2]{};LayoutFn originalLayout[2]{};CsFn originalCs[2]{};CountFn originalCount[2]{};
void STDMETHODCALLTYPE vertex_buffers(ID3D11DeviceContext* c,UINT a,UINT n,ID3D11Buffer*const* b,const UINT* strides,const UINT* offset){original_for(originalVb,c)(c,a,n,b,strides,offset);resource_touch(c,0,2,a,n);}
void STDMETHODCALLTYPE index_buffer(ID3D11DeviceContext* c,ID3D11Buffer* b,DXGI_FORMAT f,UINT o){original_for(originalIb,c)(c,b,f,o);resource_touch(c,0,3);}
void STDMETHODCALLTYPE input_layout(ID3D11DeviceContext* c,ID3D11InputLayout* l){original_for(originalLayout,c)(c,l);resource_touch(c,0,4);}
void STDMETHODCALLTYPE compute_shader(ID3D11DeviceContext* c,ID3D11ComputeShader* s,ID3D11ClassInstance*const* i,UINT n){original_for(originalCs,c)(c,s,i,n);resource_touch(c,2,5);}
void STDMETHODCALLTYPE copy_count(ID3D11DeviceContext* c,ID3D11Buffer* b,UINT o,ID3D11UnorderedAccessView* v){ComPtr<ID3D11Resource> source;if(v)v->GetResource(&source);resource_operation(c,source.Get(),b,8,true,0,o);invalidate_copy(c,b);original_for(originalCount,c)(c,b,o,v);}
using CsUavFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,UINT,ID3D11UnorderedAccessView*const*,const UINT*);
CsUavFn originalCsUav[2]{};
void STDMETHODCALLTYPE cs_uavs(ID3D11DeviceContext* ctx,UINT start,UINT count,ID3D11UnorderedAccessView*const* views,const UINT* counters){
    original_for(originalCsUav,ctx)(ctx,start,count,views,counters);if(!armed())return;const auto cid=identity(ctx);
    AcquireSRWLockExclusive(&stateLock);if(auto c=current_context(cid))c->knowledge.uavs(start,count);ReleaseSRWLockExclusive(&stateLock);
}
void STDMETHODCALLTYPE clear_state(ID3D11DeviceContext* ctx){
    original_for(originalClear,ctx)(ctx);if(!armed())return;const auto cid=identity(ctx);
    AcquireSRWLockExclusive(&stateLock);if(auto c=current_context(cid))c->knowledge.clear();ReleaseSRWLockExclusive(&stateLock);
}
constexpr GUID stateKnowledgeGuid{0xb8ce9c21,0x1a48,0x4b56,{0xa9,0x82,0xc1,0x3e,0x55,0x27,0x6d,0x4a}};
struct SavedKnowledge {uint64_t magic{0x5035525354415445ull},generation{},context{};passes::Knowledge knowledge{};};
std::atomic<bool> stateSnapshotsValid{true};
void reset_state_snapshot_knowledge(){stateSnapshotsValid.store(true);}
void STDMETHODCALLTYPE swap_state(ID3D11DeviceContext1* ctx,ID3DDeviceContextState* state,ID3DDeviceContextState** previous){
    const bool observed=armed();const auto gen=generation.load(),cid=observed?identity(ctx):0;passes::Knowledge before{};
    if(observed){AcquireSRWLockShared(&stateLock);for(const auto& c:contexts)if(c.identity==cid&&c.record.stamp.generation==gen){before=c.knowledge;break;}ReleaseSRWLockShared(&stateLock);}
    ComPtr<ID3DDeviceContextState> retainedPrevious;
    auto previousOutput=observed&&!previous?retainedPrevious.GetAddressOf():previous;
    original_for(originalSwap,ctx)(ctx,state,previousOutput);if(!observed)return;
    if(previousOutput&&*previousOutput){SavedKnowledge saved{};saved.generation=gen;saved.context=cid;saved.knowledge=before;
        if(FAILED((*previousOutput)->SetPrivateData(stateKnowledgeGuid,sizeof(saved),&saved))){stateSnapshotsValid.store(false);lose(ObserverFailure);}}

    SavedKnowledge restored{};UINT bytes=sizeof(restored);bool known=false;
    if(state&&stateSnapshotsValid.load()&&SUCCEEDED(state->GetPrivateData(stateKnowledgeGuid,&bytes,&restored)))
        known=bytes==sizeof(restored)&&restored.magic==SavedKnowledge{}.magic&&restored.generation==gen&&restored.context==cid;
    cpuFields.ensure(generation.load());clear_fields(8);
    AcquireSRWLockExclusive(&stateLock);if(auto c=current_context(cid)){c->knowledge=known&&gen==generation.load()?restored.knowledge:passes::Knowledge{};for(auto& b:c->record.buffers)b.match={};}ReleaseSRWLockExclusive(&stateLock);
}
HRESULT STDMETHODCALLTYPE finished(ID3D11DeviceContext* ctx,BOOL restore,ID3D11CommandList** out){
    const auto hr=original_for(originalFinish,ctx)(ctx,restore,out);
    if(!armed()){cpuFields.clear();return hr;}
    cpuFields.ensure(generation.load());clear_fields(5);
    const auto cid=identity(ctx);auto e=event(FinishEvent);e.context=cid;e.restore=uint32_t(restore);e.result=hr;
    passes::Run flushed{};AcquireSRWLockExclusive(&stateLock);
    if(auto c=current_context(cid)){
        e.stamp=c->record.stamp;e.stamp.finishSeq=e.seq;
        if(SUCCEEDED(hr)){
            flushed=c->run;c->run={};c->knowledge.finish(restore!=FALSE);
            c->record.reset(generation.load(),next(),cid);c->record.stamp.recordStartKnown=1;
        }
    }
    ReleaseSRWLockExclusive(&stateLock);
    push_run(flushed);
    if(SUCCEEDED(hr)&&out&&*out&&e.stamp.traced){
        e.pointer=reinterpret_cast<uintptr_t>(*out);
        e.flags=uint32_t(SUCCEEDED((*out)->SetPrivateData(listGuid,sizeof(e.stamp),&e.stamp)));push(e);
    }else if(FAILED(hr)&&e.stamp.traced)push(e);
    return hr;
}
bool hook(void* target,void* replacement,void** original,bool contextHook=false){
    const auto result=MH_CreateHook(target,replacement,original);
    log("TRACE_HOOK target=%p result=%s",target,MH_StatusToString(result));
    if(result!=MH_OK)return false;if(contextHook)contextHookTargets.push_back(target);
    return MH_QueueEnableHook(target)==MH_OK;
}
void float_array(const float* v,size_t n){fputc('[',traceFile);for(size_t i=0;i<n;++i)fprintf(traceFile,"%s%.9g",i?",":"",v[i]);fputc(']',traceFile);}
void ids_array(const std::array<uint64_t,8>& values,uint32_t count){fputc('[',traceFile);for(uint32_t i=0;i<count&&i<values.size();++i)fprintf(traceFile,"%s%llu",i?",":"",values[i]);fputc(']',traceFile);}
void stamp_json(const Stamp& s){
    fprintf(traceFile,",\"total_draws\":%llu,\"sampled_draws\":%llu,\"record_start_known\":%u",s.totalDraws,s.sampledDraws,s.recordStartKnown);
    fprintf(traceFile,",\"record\":%llu,\"record_generation\":%llu,\"record_context\":%llu,\"draws\":%llu,\"matched_draws\":%llu,\"unmatched_draws\":%llu,\"writes\":%llu,\"unknown_writes\":%llu,\"overflow\":%u,\"cameras\":",s.record,s.generation,s.context,s.draws,s.matchedDraws,s.unmatchedDraws,s.writes,s.unknownWrites,s.overflow);
    ids_array(s.cameras,s.cameraCount);fputs(",\"epochs\":",traceFile);ids_array(s.epochs,s.cameraCount);
}
}

uint64_t trace_object_id(ID3D11DeviceChild* object){return identity(object);}
namespace {
DWORD WINAPI trace_writer(void*){
    HANDLE waits[]={writerStop,writerWake.load(std::memory_order_acquire)};
    for(;;){writerNotified.store(false);drain_trace();
        const auto result=WaitForMultipleObjects(2,waits,FALSE,5);
        if(result==WAIT_OBJECT_0||result==WAIT_FAILED)break;
    }
    if(deadline.load())deadline.store(1);
    for(size_t i=0;i<queue.capacity/batch.size()+2;++i)drain_trace();return 0;
}
}
bool start_trace_writer(){
    if(writerThread)return WaitForSingleObject(writerThread,0)==WAIT_TIMEOUT;
    if(!traceFile)return false;
    writerStop=CreateEventW(nullptr,TRUE,FALSE,nullptr);auto wake=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    if(!writerStop||!wake)return false;
    writerWake.store(wake,std::memory_order_release);
    writerThread=CreateThread(nullptr,0,&trace_writer,nullptr,0,nullptr);
    if(!writerThread){writerWake.store(nullptr);return false;}
    log("TRACE writer=DEDICATED wake=EVENT timeout_ms=5 producer_wait=NO");return true;
}
void stop_trace_writer(){
    if(!writerThread)return;SetEvent(writerStop);
    if(WaitForSingleObject(writerThread,2000)!=WAIT_OBJECT_0)log("TRACE writer stop pending; pinned writer and file retained");
}
void trace_target_observer(TargetObservation callback){targetObserver.store(callback);}

bool install_camera_trace(){
    std::scoped_lock hookLock(host_hook_mutex());
    LARGE_INTEGER f{};QueryPerformanceFrequency(&f);frequency=uint64_t(f.QuadPart);
    const auto ini=module_dir()/L"P5R_VR.ini";
    seconds=std::clamp(GetPrivateProfileIntW(L"Trace",L"Seconds",20,ini.c_str()),1u,120u);
    stride=std::clamp(GetPrivateProfileIntW(L"Trace",L"EpochStride",60,ini.c_str()),2u,600u);
    traceFile=_wfsopen((module_dir()/L"logs"/L"render-trace.jsonl").c_str(),L"a",_SH_DENYNO);
    if(!traceFile)return false;
    setvbuf(traceFile,traceFileBuffer.data(),_IOFBF,traceFileBuffer.size());
    const unsigned char coor[]={0x48,0x89,0x5c,0x24,0x08,0x57,0x48,0x83,0xec,0x60};
    const unsigned char build[]={0x48,0x8b,0xc4,0x55,0x53,0x56,0x57,0x41,0x56,0x48,0x8d,0x6c,0x24,0x90};
    const unsigned char consumer[]={0x48,0x8b,0xc4,0x48,0x83,0xec,0x68};
    const unsigned char matrix[]={0x4c,0x8b,0xdc,0x48,0x81,0xec,0x98,0,0,0,0xf3,0x0f,0x10,0x42,0x10};
    const unsigned char cpuCopy[]={0x4c,0x8b,0xd9,0x4c,0x8b,0xd2,0x49,0x83,0xf8,0x10};
    const unsigned char cpuFill[]={0x4c,0x8b,0xd9,0x0f,0xb6,0xd2,0x49,0xb9,0x01,0x01};
    std::array<unsigned char,16> code{};
    if(!safe_copy(code.data(),reinterpret_cast<void*>(game_base+0x17b160),sizeof(coor))||std::memcmp(code.data(),coor,sizeof(coor)))return false;
    if(!safe_copy(code.data(),reinterpret_cast<void*>(game_base+0x1b1c30),sizeof(build))||std::memcmp(code.data(),build,sizeof(build)))return false;
    if(!safe_copy(code.data(),reinterpret_cast<void*>(game_base+0x1a9150),sizeof(consumer))||std::memcmp(code.data(),consumer,sizeof(consumer)))return false;
    if(!safe_copy(code.data(),reinterpret_cast<void*>(game_base+0x1aba60),sizeof(matrix))||std::memcmp(code.data(),matrix,sizeof(matrix)))return false;
    if(!safe_copy(code.data(),reinterpret_cast<void*>(game_base+0x5442f0),sizeof(cpuCopy))||std::memcmp(code.data(),cpuCopy,sizeof(cpuCopy)))return false;
    if(!safe_copy(code.data(),reinterpret_cast<void*>(game_base+0x544750),sizeof(cpuFill))||std::memcmp(code.data(),cpuFill,sizeof(cpuFill)))return false;
    auto status=MH_Initialize();if(status!=MH_OK&&status!=MH_ERROR_ALREADY_INITIALIZED)return false;
    auto a=reinterpret_cast<void*>(game_base+0x17b160),b=reinterpret_cast<void*>(game_base+0x1b1c30),c=reinterpret_cast<void*>(game_base+0x1a9150),d=reinterpret_cast<void*>(game_base+0x1aba60);
    auto cpuCopyTarget=reinterpret_cast<void*>(game_base+0x5442f0),cpuFillTarget=reinterpret_cast<void*>(game_base+0x544750);
    const bool ok=hook(a,reinterpret_cast<void*>(&coordinator),reinterpret_cast<void**>(&originalCoordinator))&&
        hook(b,reinterpret_cast<void*>(&builder),reinterpret_cast<void**>(&originalBuilder))&&
        hook(c,reinterpret_cast<void*>(&packet_consumer),reinterpret_cast<void**>(&originalPacketConsumer))&&
        hook(d,reinterpret_cast<void*>(&P5RVrMatrixBridge),&P5RVrOriginalMatrix)&&
        hook(cpuCopyTarget,reinterpret_cast<void*>(&P5RVrCpuCopyBridge),&P5RVrOriginalCpuCopy)&&
        hook(cpuFillTarget,reinterpret_cast<void*>(&P5RVrCpuFillBridge),&P5RVrOriginalCpuFill);
    if(!ok){for(auto target:{a,b,c,d,cpuCopyTarget,cpuFillTarget})MH_RemoveHook(target);return false;}
    if(MH_ApplyQueued()!=MH_OK)return false;
    cameraInterop.coordinator=originalCoordinator;cameraInterop.builder=originalBuilder;cameraInterop.ready.fetch_or(1,std::memory_order_release);
    log("TRACE ready seconds=%u epoch_stride=%u armed=NO camera_mutations=NO",seconds,stride);return true;
}
bool install_context_trace(void** v,unsigned contextType){
    if(!v||contextType>1)return false;
    struct Site{size_t index;void* function;void** original;};
    Site sites[]={
        {41,reinterpret_cast<void*>(&dispatch),reinterpret_cast<void**>(&originalDispatch[contextType])},
        {42,reinterpret_cast<void*>(&dispatch_indirect),reinterpret_cast<void**>(&originalDispatchIndirect[contextType])},
        {50,reinterpret_cast<void*>(&clear_rtv),reinterpret_cast<void**>(&originalClearRtv[contextType])},
        {51,reinterpret_cast<void*>(&clear_uav_uint),reinterpret_cast<void**>(&originalClearUavUint[contextType])},
        {52,reinterpret_cast<void*>(&clear_uav_float),reinterpret_cast<void**>(&originalClearUavFloat[contextType])},
        {53,reinterpret_cast<void*>(&clear_dsv),reinterpret_cast<void**>(&originalClearDsv[contextType])},
        {54,reinterpret_cast<void*>(&mips),reinterpret_cast<void**>(&originalMips[contextType])},
        {57,reinterpret_cast<void*>(&resolve),reinterpret_cast<void**>(&originalResolve[contextType])},
        {8,reinterpret_cast<void*>(&inputs),reinterpret_cast<void**>(&originalInputs[contextType])},
        {9,reinterpret_cast<void*>(&pixel_shader),reinterpret_cast<void**>(&originalPs[contextType])},
        {11,reinterpret_cast<void*>(&vertex_shader),reinterpret_cast<void**>(&originalVs[contextType])},
        {24,reinterpret_cast<void*>(&topology),reinterpret_cast<void**>(&originalTopology[contextType])},
        {33,reinterpret_cast<void*>(&targets),reinterpret_cast<void**>(&originalTargets[contextType])},
        {34,reinterpret_cast<void*>(&targets_uav),reinterpret_cast<void**>(&originalTargetsUav[contextType])},
        {35,reinterpret_cast<void*>(&blend),reinterpret_cast<void**>(&originalBlend[contextType])},
        {36,reinterpret_cast<void*>(&depth),reinterpret_cast<void**>(&originalDepth[contextType])},
        {43,reinterpret_cast<void*>(&raster),reinterpret_cast<void**>(&originalRaster[contextType])},
        {44,reinterpret_cast<void*>(&viewports),reinterpret_cast<void**>(&originalViewports[contextType])},
        {45,reinterpret_cast<void*>(&scissors),reinterpret_cast<void**>(&originalScissors[contextType])},
        {7,reinterpret_cast<void*>(&constants<0>),reinterpret_cast<void**>(&originalCb[0][contextType])},
        {16,reinterpret_cast<void*>(&constants<1>),reinterpret_cast<void**>(&originalCb[1][contextType])},
        {71,reinterpret_cast<void*>(&constants<2>),reinterpret_cast<void**>(&originalCb[2][contextType])},
        {17,reinterpret_cast<void*>(&input_layout),reinterpret_cast<void**>(&originalLayout[contextType])},
        {18,reinterpret_cast<void*>(&vertex_buffers),reinterpret_cast<void**>(&originalVb[contextType])},
        {19,reinterpret_cast<void*>(&index_buffer),reinterpret_cast<void**>(&originalIb[contextType])},
        {25,reinterpret_cast<void*>(&vs_inputs),reinterpret_cast<void**>(&originalVsInputs[contextType])},
        {67,reinterpret_cast<void*>(&cs_inputs),reinterpret_cast<void**>(&originalCsInputs[contextType])},
        {69,reinterpret_cast<void*>(&compute_shader),reinterpret_cast<void**>(&originalCs[contextType])},
        {49,reinterpret_cast<void*>(&copy_count),reinterpret_cast<void**>(&originalCount[contextType])},
        {68,reinterpret_cast<void*>(&cs_uavs),reinterpret_cast<void**>(&originalCsUav[contextType])},
        {110,reinterpret_cast<void*>(&clear_state),reinterpret_cast<void**>(&originalClear[contextType])},
        {14,reinterpret_cast<void*>(&mapped),reinterpret_cast<void**>(&originalMap[contextType])},
        {15,reinterpret_cast<void*>(&unmapped),reinterpret_cast<void**>(&originalUnmap[contextType])},
        {48,reinterpret_cast<void*>(&updated),reinterpret_cast<void**>(&originalUpdate[contextType])},
        {47,reinterpret_cast<void*>(&copied),reinterpret_cast<void**>(&originalCopy[contextType])},
        {46,reinterpret_cast<void*>(&copied_region),reinterpret_cast<void**>(&originalCopyRegion[contextType])},
        {114,reinterpret_cast<void*>(&finished),reinterpret_cast<void**>(&originalFinish[contextType])},
        {12,reinterpret_cast<void*>(&indexed),reinterpret_cast<void**>(&originalIndexed[contextType])},
        {13,reinterpret_cast<void*>(&drawn),reinterpret_cast<void**>(&originalDraw[contextType])},
        {20,reinterpret_cast<void*>(&indexed_instances),reinterpret_cast<void**>(&originalIndexedInstances[contextType])},
        {21,reinterpret_cast<void*>(&instances),reinterpret_cast<void**>(&originalInstances[contextType])},
        {38,reinterpret_cast<void*>(&automatic),reinterpret_cast<void**>(&originalAuto[contextType])},
        {39,reinterpret_cast<void*>(&indexed_indirect),reinterpret_cast<void**>(&originalIndexedIndirect[contextType])},
        {40,reinterpret_cast<void*>(&indirect),reinterpret_cast<void**>(&originalIndirect[contextType])}};
    bool ok=true;
    for(const auto& s:sites){
        if(contextType && baseTargets[s.index]==v[s.index]){*s.original=baseOriginals[s.index];continue;}
        if(!hook(v[s.index],s.function,s.original,true)){ok=false;break;}
        if(!contextType){baseTargets[s.index]=v[s.index];baseOriginals[s.index]=*s.original;}
    }
    if(!ok){log("TRACE context hook setup incomplete; trace must remain disabled");return false;}
    const bool native=system_d3d11_address(v[0])&&std::all_of(std::begin(sites),std::end(sites),[&](const auto& site){return system_d3d11_address(v[site.index]);});
    if(native)nativeContexts.fetch_or(1u<<contextType);else nativeContexts.fetch_and(~(1u<<contextType));
    return true;
}

bool install_context1_trace(void** v,unsigned type){
    bool ok=true;
    struct Site{size_t index;void* fn;void** original;};
    Site extra[]={
        {119,reinterpret_cast<void*>(&constants1<0>),reinterpret_cast<void**>(&originalCb1[0][type])},
        {123,reinterpret_cast<void*>(&constants1<1>),reinterpret_cast<void**>(&originalCb1[1][type])},
        {124,reinterpret_cast<void*>(&constants1<2>),reinterpret_cast<void**>(&originalCb1[2][type])},
        {117,reinterpret_cast<void*>(&discard_resource),reinterpret_cast<void**>(&originalDiscardResource[type])},
        {118,reinterpret_cast<void*>(&discard_view),reinterpret_cast<void**>(&originalDiscardView[type])},
        {132,reinterpret_cast<void*>(&clear_view),reinterpret_cast<void**>(&originalClearView[type])},
        {133,reinterpret_cast<void*>(&discard_view1),reinterpret_cast<void**>(&originalDiscardView1[type])}};
    for(const auto& s:extra){
        if(type&&baseTargets[s.index]==v[s.index])*s.original=baseOriginals[s.index];
        else{if(!hook(v[s.index],s.fn,s.original,true))return false;if(!type){baseTargets[s.index]=v[s.index];baseOriginals[s.index]=*s.original;}}
    }
    if(type&&baseTargets[131]==v[131])originalSwap[1]=reinterpret_cast<SwapFn>(baseOriginals[131]);
    else{ok=hook(v[131],reinterpret_cast<void*>(&swap_state),reinterpret_cast<void**>(&originalSwap[type]),true);
        if(ok&&!type){baseTargets[131]=v[131];baseOriginals[131]=reinterpret_cast<void*>(originalSwap[0]);}}
    if(type&&baseTargets[116]==v[116])originalUpdate1[1]=reinterpret_cast<Update1Fn>(baseOriginals[116]);
    else{ok=ok&&hook(v[116],reinterpret_cast<void*>(&updated1),reinterpret_cast<void**>(&originalUpdate1[type]),true);
        if(ok&&!type){baseTargets[116]=v[116];baseOriginals[116]=reinterpret_cast<void*>(originalUpdate1[0]);}}
    if(type&&baseTargets[115]==v[115])originalCopyRegion1[1]=reinterpret_cast<CopyRegion1Fn>(baseOriginals[115]);
    else{ok=ok&&hook(v[115],reinterpret_cast<void*>(&copied_region1),reinterpret_cast<void**>(&originalCopyRegion1[type]),true);
        if(ok&&!type){baseTargets[115]=v[115];baseOriginals[115]=reinterpret_cast<void*>(originalCopyRegion1[0]);}}
    return ok;
}
void cancel_context_trace_hooks(){
    std::scoped_lock lock(host_hook_mutex());for(auto target:contextHookTargets)MH_QueueDisableHook(target);nativeContexts.store(0);
}
void trace_observation_failed(){if(deadline.load())lose(ObserverFailure);}
ExecutionToken trace_execute(ID3D11DeviceContext* ctx,ID3D11CommandList* list,BOOL restore){
    if(!armed()||!list)return {};
    auto e=event(ExecuteEvent);e.context=identity(ctx);e.pointer=reinterpret_cast<uintptr_t>(list);e.restore=uint32_t(restore);
    UINT bytes=sizeof(e.stamp);
    e.flags=uint32_t(SUCCEEDED(list->GetPrivateData(listGuid,&bytes,&e.stamp))&&bytes==sizeof(e.stamp)&&
        e.stamp.magic==Stamp{}.magic&&e.stamp.generation==generation.load()&&e.stamp.record!=0);
    push(e);

    passes::Run flushed{};AcquireSRWLockExclusive(&stateLock);
    if(auto c=current_context(e.context)){flushed=c->run;c->run={};c->record.count=0;if(e.flags)c->record.stamp.unknownWrites++;}
    ReleaseSRWLockExclusive(&stateLock);
    push_run(flushed);
    return {e.seq,e.gen};
}
void trace_execute_complete(ID3D11DeviceContext* ctx,BOOL restore,ExecutionToken token){
    if(token.seq){auto e=event(ExecuteCompleteEvent);e.gen=token.generation;e.context=identity(ctx);e.pointer=token.seq;e.restore=uint32_t(restore);push(e);}
    if(!armed()||restore)return;const auto cid=identity(ctx);
    AcquireSRWLockExclusive(&stateLock);if(auto c=current_context(cid))c->knowledge.clear();ReleaseSRWLockExclusive(&stateLock);
}
Presentation trace_present_begin(IDXGISwapChain* chain,uint64_t frame,UINT flags){
    Presentation token{};if(!armed()||!chain||(flags&DXGI_PRESENT_TEST))return token;
    DXGI_SWAP_CHAIN_DESC description{};if(FAILED(chain->GetDesc(&description)))return token;
    token.generation=generation.load();token.chain=identity(chain);token.frame=frame;token.flags=flags;
    token.nativeChain=uint32_t(system_dxgi_address((*reinterpret_cast<void***>(chain))[0]));
    ComPtr<IDXGISwapChain3> extended;
    if(SUCCEEDED(chain->QueryInterface(IID_PPV_ARGS(&extended)))){token.index=extended->GetCurrentBackBufferIndex();token.indexKnown=1;}
    else token.indexKnown=description.SwapEffect==DXGI_SWAP_EFFECT_DISCARD||description.SwapEffect==DXGI_SWAP_EFFECT_SEQUENTIAL;
    ComPtr<ID3D11Texture2D> buffer;
    if(SUCCEEDED(chain->GetBuffer(token.index,IID_PPV_ARGS(&buffer)))){D3D11_TEXTURE2D_DESC d{};buffer->GetDesc(&d);token.resource=identity(buffer.Get());token.width=d.Width;token.height=d.Height;token.format=d.Format;}
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    if(SUCCEEDED(chain->GetDevice(IID_PPV_ARGS(&device))))device->GetImmediateContext(&context);
    token.context=identity(context.Get());passes::Run flushed{};
    AcquireSRWLockExclusive(&stateLock);if(auto c=current_context(token.context)){flushed=c->run;c->run={};token.drawsBefore=c->record.stamp.totalDraws;token.sampledBefore=c->record.stamp.sampledDraws;}ReleaseSRWLockExclusive(&stateLock);push_run(flushed);
    auto e=event(PresentBeginEvent);token.beginSeq=e.seq;token.beginQpc=e.qpc;e.gen=token.generation;e.context=token.context;e.present=token;push(e);return token;
}
void trace_present_end(const Presentation& token,HRESULT result){
    if(!token.beginSeq)return;auto e=event(PresentEvent);e.gen=token.generation;e.context=token.context;e.present=token;e.result=result;
    AcquireSRWLockShared(&stateLock);for(const auto& c:contexts)if(c.identity==token.context&&c.record.stamp.generation==token.generation){e.present.drawsAfter=c.record.stamp.totalDraws;e.present.sampledAfter=c.record.stamp.sampledDraws;e.present.afterKnown=1;break;}ReleaseSRWLockShared(&stateLock);push(e);
}
bool arm_trace(){
    if(!frequency||!traceFile||!contextReady.load()||!capture_enabled.load()){log("TRACE arm rejected: camera/context trace unavailable");return false;}
    if(pendingArm.load()||deadline.load()!=0||ending.load()){log("TRACE arm rejected: another capture is pending, active or finishing");return false;}
    const auto ini=module_dir()/L"P5R_VR.ini";
    seconds=std::clamp(GetPrivateProfileIntW(L"Trace",L"Seconds",20,ini.c_str()),1u,120u);
    continuous.store(GetPrivateProfileIntW(L"Trace",L"Continuous",0,ini.c_str())!=0);
    durationMilliseconds=GetPrivateProfileIntW(L"Trace",L"Milliseconds",0,ini.c_str());
    durationMilliseconds=durationMilliseconds?std::clamp(durationMilliseconds,100u,120000u):seconds*1000;
    if(continuous.load())durationMilliseconds=std::min(durationMilliseconds,2000u);
    seconds=(durationMilliseconds+999)/1000;
    if(waitForForeground){pendingArm.store(true);log("TRACE armed milliseconds=%u waiting_for_active_game=YES",durationMilliseconds);}
    else begin_trace();
    return true;
}
void trace_context_ready(bool ready){contextReady.store(ready);}
void trace_capture_disabled(){P5RVrCpuCapture.store(0);}
bool trace_busy(){return pendingArm.load()||deadline.load()!=0||ending.load();}
#ifdef P5RVR_TRACE_TESTING
void test_trace_init_named(const wchar_t* filename){
    waitForForeground=false;
    LARGE_INTEGER f{};QueryPerformanceFrequency(&f);frequency=uint64_t(f.QuadPart);
    traceFile=_wfsopen((module_dir()/L"logs"/filename).c_str(),L"w",_SH_DENYNO);
    if(traceFile)setvbuf(traceFile,traceFileBuffer.data(),_IOFBF,traceFileBuffer.size());
    contextReady.store(traceFile!=nullptr);
}
void test_trace_init(){test_trace_init_named(L"trace-integration.jsonl");}
void test_trace_writer_pressure(){
    test_trace_init_named(L"writer-pressure.jsonl");
    if(!arm_trace()||!start_trace_writer())throw std::runtime_error("Trace writer pressure setup failed");
    for(unsigned i=0;i<16384;++i){auto e=event(PassEvent);e.pass.draws=1;e.pass.firstOrdinal=e.pass.lastOrdinal=i+1;
        auto& surface=e.pass.state.colors[0];surface.view=1;surface.resource=2;surface.width=surface.height=64;surface.shapeKnown=1;
        for(size_t j=0;j<14;++j){e.pass.state.vertexConstants[j]={100+j,1,1};e.pass.state.pixelConstants[j]={200+j,1,1};}
        for(size_t j=0;j<16;++j){e.pass.state.pixelInputs[j]={300+j,3,1};auto& input=e.pass.state.inputs[j];input=surface;input.view=300+j;input.resource=400+j;}
        push(e);if((i+1)%128==0)Sleep(5);
    }
    stop_trace_writer();
}

void test_trace_continuous(){continuous.store(true);windowEnd.store(0);}
void test_trace_camera(trace::Camera c){c.generation=generation.load();c.qpc=now();std::memcpy(c.sourceView,c.view,64);publish_camera(c);scopeEpoch=c.epoch;windowEnd.store(now()+frequency*5);
    auto e=event(CameraEvent);e.camera=c;e.flags=1;push(e);}
bool test_trace_stamp(ID3D11CommandList* list,trace::Stamp& stamp){UINT size=sizeof(stamp);return SUCCEEDED(list->GetPrivateData(listGuid,&size,&stamp))&&size==sizeof(stamp);}
void test_trace_end(){deadline.store(1);for(unsigned i=0;i<64;++i)drain_trace();}
void test_trace_overflow_end(){

    fclose(traceFile);traceFile=nullptr;test_trace_init_named(L"writer-overflow.jsonl");
    if(!arm_trace())throw std::runtime_error("Overflow fixture arm failed");
    for(size_t i=0;i<queue.capacity+64;++i){auto e=event(EpochBegin);push(e);}
    test_trace_end();
}
bool test_packet_publish(trace::Camera& c,void* pointer){
    if(c.effectiveView)std::memcpy(c.view,c.sourceView,64);
    c.effectiveView=0;c.packetValid=0;c.packetStable=0;
    c.generation=generation.load();c.qpc=now();c.packet=reinterpret_cast<uintptr_t>(pointer);c.packetRevision=next();
    Camera effective{};if(!capture_completed_packet(effective,c,c,true))return false;c=effective;
    AcquireSRWLockExclusive(&stateLock);packetOwners.begin(0,c.packet,c.packetRevision,c.generation);packetOwners.publish(0,c.packetRevision,c,true);ReleaseSRWLockExclusive(&stateLock);
    publish_camera(c);auto e=event(CameraEvent);e.camera=c;e.flags=1;push(e);return true;
}
void test_packet_consume(void* pointer){
    scopeEpoch=0;auto saved=originalPacketConsumer;originalPacketConsumer=[](void*){};packet_consumer(pointer);originalPacketConsumer=saved;
}
void test_matrix_setup(void* native,void* destination){P5RVrOriginalMatrix=native;matrixTestRenderer=reinterpret_cast<uintptr_t>(destination)-0xf0;matrixTestCaller=game_base+0x1a22db;}
void test_cpu_setup(void* copy,void* fill){P5RVrOriginalCpuCopy=copy;P5RVrOriginalCpuFill=fill;}
uint32_t test_pipeline_known(ID3D11DeviceContext* ctx){const auto cid=identity(ctx);uint32_t known=0;AcquireSRWLockShared(&stateLock);for(const auto& c:contexts)if(c.identity==cid)known=c.knowledge.mask;ReleaseSRWLockShared(&stateLock);return known;}
bool test_matrix_valid(void* destination){for(const auto& c:rendererCopies.copies)if(c.destination==reinterpret_cast<uintptr_t>(destination))return c.valid;return false;}
void test_packet_forget(){originalPacketConsumer=[](void*){};packet_consumer(nullptr);}
#endif
void drain_trace(){
    std::lock_guard writerGuard(writerLock);
    if(!traceFile)return;
    auto end=deadline.load();if(end&&now()>=end){
      ending.store(true);
      if(deadline.compare_exchange_strong(end,0)){
        P5RVrCpuCapture.store(0);
        for(auto& c:contexts){passes::Run flushed{};AcquireSRWLockExclusive(&stateLock);flushed=c.run;c.run={};ReleaseSRWLockExclusive(&stateLock);push_run(flushed);}
        pendingEnd=event(End);hasPendingEnd=true;
      }
    }
    size_t count=0;while(count<batch.size()&&queue.try_pop(batch[count]))++count;

    if(hasPendingEnd&&queue.try_push(pendingEnd)){hasPendingEnd=false;ending.store(false);}
    static constexpr const char* names[]={"begin","end","epoch_begin","epoch_end","camera","write","draw","finish","execute","drop","packet_read","renderer_copy","link_clear","field_copy","field_invalidate","pass","execute_complete","present_begin","present","resource_op"};
    for(size_t i=0;i<count;++i){const auto& e=batch[i];
        fprintf(traceFile,"{\"type\":\"%s\",\"seq\":%llu,\"qpc\":%llu,\"generation\":%llu,\"thread\":%u,\"scope_epoch\":%llu,\"context\":%llu,\"desktop_focused\":%u",names[e.kind],e.seq,e.qpc,e.gen,e.thread,e.epoch,e.context,e.focused);
        if(e.kind==Begin)fprintf(traceFile,",\"seconds\":%u,\"frequency\":%llu,\"stride\":%u,\"schema\":11,\"game_base\":%llu,\"queue_capacity\":%zu,\"event_bytes\":%zu,\"queue_mode\":\"MPSC_SEQUENCE_SLOTS\",\"pass_inputs\":16",e.bytes,e.version,e.count,uint64_t(game_base),queue.capacity,sizeof(Event));
        if(e.kind==Begin)fprintf(traceFile,",\"continuous\":%u,\"duration_ms\":%llu,\"native_context_interfaces\":%u",uint32_t(continuous.load()),e.resource,uint32_t(nativeContexts.load()==3));
        if(e.kind==PassEvent)write_pass_json(traceFile,e.pass);
        if(e.kind==ExecuteCompleteEvent)fprintf(traceFile,",\"begin_seq\":%llu,\"restore\":%u",e.pointer,e.restore);
        if(e.kind==PresentBeginEvent||e.kind==PresentEvent){const auto& p=e.present;fprintf(traceFile,",\"begin_seq\":%llu,\"begin_qpc\":%llu,\"chain\":%llu,\"backbuffer\":%llu,\"frame\":%llu,\"width\":%u,\"height\":%u,\"format\":%u,\"buffer_index\":%u,\"index_known\":%u,\"flags\":%u,\"result\":%d,\"draws_before\":%llu,\"sampled_before\":%llu,\"draws_after\":%llu,\"sampled_after\":%llu,\"after_known\":%u",p.beginSeq,p.beginQpc,p.chain,p.resource,p.frame,p.width,p.height,p.format,p.index,p.indexKnown,p.flags,e.result,p.drawsBefore,p.sampledBefore,p.drawsAfter,p.sampledAfter,p.afterKnown);}
        if(e.kind==PresentBeginEvent||e.kind==PresentEvent)fprintf(traceFile,",\"native_chain_interface\":%u",e.present.nativeChain);
        if(e.kind==ResourceEvent){const auto& o=e.operation;fprintf(traceFile,",\"record\":%llu,\"source\":%llu,\"destination\":%llu,\"operation\":%u,\"partial\":%u,\"simple\":%u,\"source_subresource\":%u,\"destination_subresource\":%u",e.stamp.record,o.source,o.destination,o.operation,o.partial,o.simple,o.sourceSub,o.destinationSub);
            if(o.operation==6){fprintf(traceFile,",\"compute_uav_slots\":%u,\"compute_uav_known\":%llu,\"compute_uav_bound\":%llu,\"compute_uav_resources\":[",o.uavSlots,o.uavKnown,o.uavBound);
                for(uint32_t j=0;j<o.uavSlots;++j)fprintf(traceFile,"%s%llu",j?",":"",o.uavResources[j]);fputs("],\"compute_uav_dimensions\":[",traceFile);
                for(uint32_t j=0;j<o.uavSlots;++j)fprintf(traceFile,"%s%u",j?",":"",o.uavDimensions[j]);fputc(']',traceFile);}}
        if(e.kind==ResourceEvent){const auto& o=e.operation;
            fprintf(traceFile,",\"source_dimension\":%u,\"destination_dimension\":%u",o.sourceDimension,o.destinationDimension);
            fputs(",\"source_ref\":",traceFile);write_ref_json(traceFile,o.sourceRef);fputs(",\"destination_ref\":",traceFile);write_ref_json(traceFile,o.destinationRef);
            if(o.operation==6){write_shader_json(traceFile,"cs",o.csCode);
                fprintf(traceFile,",\"cs_classes\":%u,\"cs_known\":%u,\"cs_input_known\":[%llu,%llu],\"cs_constant_known\":%u,\"dispatch_indirect\":%u,\"argument_valid\":%u,\"argument_offset\":%u",o.csClasses,o.csKnown,o.csInputKnown[0],o.csInputKnown[1],o.csConstantKnown,o.partial,o.argumentValid,o.sourceSub);
                fputs(",\"cs_inputs\":",traceFile);write_refs_json(traceFile,o.csInputs.data(),o.csInputs.size());
                fputs(",\"cs_constants\":",traceFile);write_refs_json(traceFile,o.csConstants.data(),o.csConstants.size());
                fputs(",\"compute_uav_flags\":[",traceFile);for(size_t j=0;j<o.uavSlots;++j)fprintf(traceFile,"%s%u",j?",":"",o.uavFlags[j]);fputc(']',traceFile);
            }
        }
        if(e.kind==CameraEvent){const auto& c=e.camera;
            fprintf(traceFile,",\"camera\":%llu,\"epoch\":%llu,\"source\":%llu,\"slot\":%u,\"caller\":%llu,\"snapshot_qpc\":%llu,\"native_index\":%u,\"native_flags\":%u,\"view_stable\":%u,\"view\":",c.id,c.epoch,c.source,c.slot,c.caller,c.qpc,c.nativeIndex,c.nativeFlags,e.flags);
            float_array(c.view,16);fputs(",\"projection\":",traceFile);float_array(c.projection,16);fputs(",\"inputs\":",traceFile);float_array(c.inputs,4);
            fprintf(traceFile,",\"packet\":%llu,\"packet_revision\":%llu,\"packet_valid\":%u",c.packet,c.packetRevision,c.packetValid);
            fprintf(traceFile,",\"view_basis\":\"%s\",\"packet_stable\":%u,\"source_parent\":%llu,\"source_roll_degrees\":%.9g,\"source_view\":",c.effectiveView?"native_packet":"source",c.packetStable,c.parent,double(c.roll));
            float_array(c.sourceView,16);
            if(c.parent){fputs(",\"parent_view\":",traceFile);float_array(c.parentView,16);}
        }else if(e.kind==PacketReadEvent){
            fprintf(traceFile,",\"packet\":%llu,\"packet_revision\":%llu,\"camera\":%llu,\"epoch\":%llu,\"caller\":%llu",e.packet,e.packetRevision,e.camera.id,e.camera.epoch,e.resource);
        }else if(e.kind==WriteEvent){
            fprintf(traceFile,",\"record\":%llu,\"resource\":%llu,\"pointer\":%llu,\"version\":%llu,\"bytes\":%u,\"complete_write\":%u,\"camera\":%llu,\"epoch\":%llu,\"offset\":%u,\"alternatives\":%u,\"transposed\":%u",e.stamp.record,e.resource,e.pointer,e.version,e.bytes,e.flags,e.match.camera,e.match.epoch,e.match.offset,e.match.alternatives,e.match.transposed);
            fprintf(traceFile,",\"packet\":%llu,\"packet_revision\":%llu,\"packet_read_seq\":%llu",e.packet,e.packetRevision,e.packetRead);
            fprintf(traceFile,",\"upload_api\":%u,\"upload_caller\":%llu,\"upload_source\":%llu,\"field_version\":%llu,\"field_root\":%llu,\"field_proof\":%llu,\"field_scope\":%llu,\"field_address\":%llu",e.uploadApi,e.uploadCaller,e.uploadSource,e.fieldVersion,e.fieldRoot,e.fieldProof,e.fieldScope,e.fieldAddress);
            fprintf(traceFile,",\"link_status\":%u,\"last_read_seq\":%llu,\"last_read_camera\":%llu,\"clear_caller\":%llu,\"clear_packet\":%llu,\"clear_reason\":%u,\"map_caller\":%llu,\"unmap_caller\":%llu,\"upload_stack\":[",e.linkReason,e.lastRead,e.lastCamera,e.clearCaller,e.clearPacket,e.clearReason,e.mapCaller,e.unmapCaller);
            for(uint32_t j=0;j<e.stackSize;++j)fprintf(traceFile,"%s%llu",j?",":"",e.uploadStack[j]);fputc(']',traceFile);
            if(e.match.camera){fputs(",\"view_bytes\":\"",traceFile);const auto raw=reinterpret_cast<const unsigned char*>(e.camera.view);for(size_t n=0;n<64;++n)fprintf(traceFile,"%02x",unsigned(raw[n]));fputc('"',traceFile);}
        }else if(e.kind==RendererCopyEvent){
            fprintf(traceFile,",\"destination\":%llu,\"source_pointer\":%llu,\"copy_revision\":%llu,\"caller\":%llu,\"valid\":%u,\"reason\":%d,\"camera\":%llu,\"epoch\":%llu,\"packet\":%llu,\"packet_revision\":%llu,\"packet_read_seq\":%llu,\"field_scope\":%llu,\"copied_view_bytes\":\"",e.pointer,e.resource,e.version,e.execute,e.flags,e.result,e.camera.id,e.camera.epoch,e.packet,e.packetRevision,e.packetRead,e.fieldScope);
            const auto raw=reinterpret_cast<const unsigned char*>(e.camera.view);for(size_t j=0;j<64;++j)fprintf(traceFile,"%02x",unsigned(raw[j]));fputc('"',traceFile);
        }else if(e.kind==FieldCopyEvent){
            fprintf(traceFile,",\"destination\":%llu,\"source_pointer\":%llu,\"operation_source\":%llu,\"operation_destination\":%llu,\"operation_bytes\":%u,\"caller\":%llu,\"field_version\":%llu,\"source_version\":%llu,\"field_root\":%llu,\"source_proof\":%llu,\"field_scope\":%llu,\"camera\":%llu,\"epoch\":%llu,\"copied_view_bytes\":\"",e.pointer,e.resource,e.cpuSource,e.cpuDestination,e.bytes,e.execute,e.fieldVersion,e.sourceVersion,e.fieldRoot,e.fieldProof,e.fieldScope,e.camera.id,e.camera.epoch);
            const auto raw=reinterpret_cast<const unsigned char*>(e.camera.view);for(size_t j=0;j<64;++j)fprintf(traceFile,"%02x",unsigned(raw[j]));fputc('"',traceFile);
        }else if(e.kind==FieldInvalidateEvent){
            fprintf(traceFile,",\"destination\":%llu,\"field_version\":%llu,\"field_scope\":%llu,\"reason\":%d",e.pointer,e.fieldVersion,e.fieldScope,e.result);
        }else if(e.kind==LinkClearEvent){
            fprintf(traceFile,",\"packet\":%llu,\"caller\":%llu,\"reason\":%d,\"last_read_seq\":%llu,\"last_read_camera\":%llu",e.pointer,e.resource,e.result,e.lastRead,e.lastCamera);
        }else if(e.kind==DrawEvent){
            fprintf(traceFile,",\"record\":%llu,\"bindings\":[",e.stamp.record);
            for(uint32_t j=0;j<e.count;++j){const auto& b=e.bound[j];fprintf(traceFile,"%s{\"resource\":%llu,\"version\":%llu,\"camera\":%llu,\"epoch\":%llu,\"slot\":%u,\"offset\":%u,\"first_constant\":%u,\"constant_count\":%u}",j?",":"",b.resource,b.version,b.camera,b.epoch,b.slot,b.offset,b.first,b.count);}fputc(']',traceFile);
        }else if(e.kind==FinishEvent||e.kind==ExecuteEvent){
            fprintf(traceFile,",\"list\":%llu,\"tag_valid\":%u,\"restore\":%u,\"result\":%d,\"finish_seq\":%llu",e.pointer,e.flags,e.restore,e.result,e.stamp.finishSeq);stamp_json(e.stamp);
        }
        fputs("}\n",traceFile);
    }
    std::array<uint64_t,LossCount> lost{};uint64_t total=0;
    for(size_t i=0;i<lost.size();++i){lost[i]=losses[i].exchange(0);total+=lost[i];}
    if(total)fprintf(traceFile,"{\"type\":\"drop\",\"generation\":%llu,\"count\":%llu,\"reasons\":{\"queue_full\":%llu,\"context_capacity\":%llu,\"renderer_capacity\":%llu,\"cpu_copy_depth\":%llu,\"field_capacity\":%llu,\"mapping_capacity\":%llu,\"observer_failure\":%llu}}\n",generation.load(),total,lost[0],lost[1],lost[2],lost[3],lost[4],lost[5],lost[6]);
    fflush(traceFile);
}
}

namespace p5rvr {
void runtime_startup_sites(RuntimeStartupBindings& b){
    b.finish=reinterpret_cast<void*>(&finished);b.begin=reinterpret_cast<void*>(&trace_execute);b.end=reinterpret_cast<void*>(&trace_execute_complete);b.presentBegin=reinterpret_cast<void*>(&trace_present_begin);b.presentEnd=reinterpret_cast<void*>(&trace_present_end);b.facts=reinterpret_cast<void*>(&shader_facts);b.contextId=reinterpret_cast<void*>(&trace_object_id);b.background=reinterpret_cast<void*>(&background_status);b.builder=reinterpret_cast<void*>(&builder);
    b.count=0;
#define VR_SITE(slot,fn) b.sites[b.count++]={slot,reinterpret_cast<void*>(&fn)};
    VR_SITE(14,mapped) VR_SITE(12,indexed) VR_SITE(13,drawn) VR_SITE(20,indexed_instances) VR_SITE(21,instances) VR_SITE(15,unmapped) VR_SITE(48,updated) VR_SITE(116,updated1) VR_SITE(47,copied) VR_SITE(46,copied_region) VR_SITE(115,copied_region1) VR_SITE(50,clear_rtv) VR_SITE(53,clear_dsv) VR_SITE(54,mips) VR_SITE(38,automatic) VR_SITE(39,indexed_indirect) VR_SITE(40,indirect) VR_SITE(41,dispatch) VR_SITE(42,dispatch_indirect) VR_SITE(49,copy_count) VR_SITE(51,clear_uav_uint) VR_SITE(52,clear_uav_float) VR_SITE(57,resolve) VR_SITE(117,discard_resource) VR_SITE(118,discard_view) VR_SITE(132,clear_view) VR_SITE(133,discard_view1)
#undef VR_SITE
    b.message=+[](const char* message){log("VR_STARTUP %s",message?message:"");};
}
}
