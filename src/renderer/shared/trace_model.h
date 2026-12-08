#pragma once
#include <array>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <cmath>

namespace p5rvr::trace {
struct Camera {
    uint64_t id{},epoch{},generation{},qpc{},caller{},source{},packet{},packetRevision{};
    uint32_t packetValid{};
    uint32_t thread{},slot{0xffffffffu},nativeIndex{},nativeFlags{};
    float view[16]{},projection[16]{},inputs[4]{};
    uint64_t parent{};
    float sourceView[16]{},parentView[16]{},roll{};
    uint32_t effectiveView{},packetStable{};
};
struct Match {
    uint64_t camera{},epoch{},source{};
    uint32_t offset{},alternatives{},transposed{},slot{0xffffffffu};
};
struct PacketOwner {
    uint64_t pointer{},revision{},generation{};Camera camera{};bool writing{},valid{};
};
struct PacketOwners {
    std::array<PacketOwner,4> owners{};
    void begin(size_t slot,uint64_t pointer,uint64_t revision,uint64_t generation){
        if(slot<owners.size())owners[slot]={pointer,revision,generation,{},true,false};
    }
    void publish(size_t slot,uint64_t revision,const Camera& camera,bool valid){
        if(slot<owners.size()&&owners[slot].revision==revision){
            owners[slot].camera=camera;owners[slot].valid=valid;owners[slot].writing=false;
        }
    }
    PacketOwner lookup(uint64_t pointer,uint64_t generation)const{
        PacketOwner found{};size_t matches{};
        for(const auto& o:owners)if(o.pointer==pointer&&o.generation==generation&&o.valid&&!o.writing){found=o;++matches;}
        return matches==1?found:PacketOwner{};
    }
    bool unchanged(const PacketOwner& owner)const{
        auto current=lookup(owner.pointer,owner.generation);
        return owner.valid&&current.valid&&current.revision==owner.revision&&current.camera.id==owner.camera.id;
    }
};
enum class LinkStatus : uint32_t { Valid,NoRead,InvalidOwner,RevisionChanged,PacketBytesChanged,UploadMismatch,ChangedDuringUpload };
struct RendererCopy {
    uint64_t destination{},revision{},generation{},camera{},epoch{},packet{},packetRevision{},reader{};
    bool valid{};
};

struct RendererCopies {
    std::array<RendererCopy,16> copies{};
    bool begin(uint64_t destination,uint64_t revision,uint64_t generation){
        for(auto& c:copies)if(c.destination==destination||!c.destination){c={destination,revision,generation};return true;}
        return false;
    }
    bool publish(const RendererCopy& copy){
        for(auto& c:copies)if(c.destination==copy.destination&&c.revision==copy.revision&&c.generation==copy.generation){c=copy;return true;}
        return false;
    }
};
inline bool valid_camera(const Camera& c) {
    for(float f:c.view) if(!std::isfinite(f)) return false;
    for(float f:c.projection) if(!std::isfinite(f)) return false;
    for(float f:c.inputs) if(!std::isfinite(f)) return false;
    return c.inputs[0]>0 && c.inputs[1]>c.inputs[0] && c.inputs[2]>0 && c.inputs[2]<179 &&
        c.inputs[3]>0 && std::abs(c.view[15]-1)<0.001f;
}
inline bool stable_source(const Camera& before,const Camera& after) {
    return valid_camera(before)&&valid_camera(after)&&std::isfinite(before.roll)&&std::isfinite(after.roll)&&
        before.parent==after.parent&&!std::memcmp(before.view,after.view,64)&&
        !std::memcmp(before.inputs,after.inputs,sizeof(before.inputs))&&
        !std::memcmp(&before.roll,&after.roll,sizeof(before.roll))&&
        (!after.parent||!std::memcmp(before.parentView,after.parentView,64));
}

inline bool completed_packet(Camera& output,const Camera& before,const Camera& after,
                             const void* first,const void* second,size_t bytes,bool sameDestination) {
    if(!sameDestination||!first||!second||bytes<256||!before.packet||!before.packetRevision||
       before.packet!=after.packet||before.packetRevision!=after.packetRevision||
       before.id!=after.id||before.epoch!=after.epoch||before.generation!=after.generation||
       !stable_source(before,after)||std::memcmp(first,second,256))return false;
    const auto data=static_cast<const unsigned char*>(first);
    if(std::memcmp(data+192,after.projection,64))return false;
    auto candidate=after;
    std::memcpy(candidate.sourceView,after.view,64);
    std::memcpy(candidate.view,data+64,64);
    if(!valid_camera(candidate))return false;
    for(float value:candidate.parentView)if(candidate.parent&&!std::isfinite(value))return false;
    candidate.effectiveView=1;candidate.packetStable=1;candidate.packetValid=1;
    output=candidate;return true;
}

inline Match match_view(const void* bytes,size_t size,const Camera* cameras,size_t count,
                        uint64_t generation,uint64_t scopeEpoch,uint64_t now,uint64_t maxAge) {
    Match out{};
    if(!bytes || size<64) return out;
    const auto data=static_cast<const unsigned char*>(bytes);
    for(size_t n=0;n<count;++n) {
        const auto& c=cameras[n];
        if(!c.id || c.generation!=generation || now<c.qpc || now-c.qpc>maxAge ||
           (scopeEpoch && c.epoch!=scopeEpoch) || !valid_camera(c)) continue;
        float transposed[16];
        for(size_t r=0;r<4;++r) for(size_t col=0;col<4;++col) transposed[r*4+col]=c.view[col*4+r];
        bool found=false;
        for(size_t off=0;off+64<=size;off+=4) {
            uint32_t first{}; std::memcpy(&first,data+off,4);
            uint32_t direct{},trans{}; std::memcpy(&direct,c.view,4); std::memcpy(&trans,transposed,4);
            const bool d=first==direct && !std::memcmp(data+off,c.view,64);
            const bool t=first==trans && !std::memcmp(data+off,transposed,64);
            if(!d && !t) continue;
            if(!out.camera) out={c.id,c.epoch,c.source,uint32_t(off),0,uint32_t(!d),c.slot};
            found=true; break;
        }
        if(found) ++out.alternatives;
    }
    if(out.alternatives!=1) {out.camera=0;out.epoch=0;out.source=0;}
    return out;
}

struct Stamp {
    uint64_t magic{0x5035525652545232ull},generation{},record{},finishSeq{},context{};
    uint64_t draws{},matchedDraws{},unmatchedDraws{},writes{},unknownWrites{};
    uint64_t totalDraws{},sampledDraws{};
    uint32_t recordStartKnown{};
    std::array<uint64_t,8> cameras{},epochs{};
    uint32_t cameraCount{},overflow{},traced{};
};
inline void add_camera(Stamp& s,uint64_t id,uint64_t epoch) {
    if(!id) return;
    for(uint32_t i=0;i<s.cameraCount;++i) if(s.cameras[i]==id) return;
    if(s.cameraCount==s.cameras.size()) {s.overflow=1;return;}
    s.cameras[s.cameraCount]=id;s.epochs[s.cameraCount++]=epoch;
}

struct BufferVersion {uint64_t resource{},version{};Match match{};};
struct Record {
    Stamp stamp{};
    std::array<BufferVersion,128> buffers{};
    size_t count{};
    std::array<uint64_t,128> witnesses{};size_t witnessCount{};
    bool new_witness(uint64_t fingerprint){
        for(size_t i=0;i<witnessCount;++i)if(witnesses[i]==fingerprint)return false;
        if(witnessCount<witnesses.size())witnesses[witnessCount++]=fingerprint;
        return true;
    }
    void write(uint64_t resource,uint64_t version,Match match) {
        ++stamp.writes;
        if(!match.camera) ++stamp.unknownWrites;
        for(size_t i=0;i<count;++i) if(buffers[i].resource==resource) {buffers[i]={resource,version,match};return;}
        if(count==buffers.size()) {stamp.overflow=1;return;}
        buffers[count++]={resource,version,match};
    }
    BufferVersion lookup(uint64_t resource)const {
        for(size_t i=0;i<count;++i) if(buffers[i].resource==resource) return buffers[i];
        return {};
    }
    void draw(const BufferVersion* versions,size_t n) {
        ++stamp.draws; bool matched=false;
        for(size_t i=0;i<n;++i) if(versions[i].match.camera) {
            add_camera(stamp,versions[i].match.camera,versions[i].match.epoch);matched=true;
        }
        if(matched) ++stamp.matchedDraws; else ++stamp.unmatchedDraws;
    }
    void reset(uint64_t generation,uint64_t id,uint64_t context) {
        *this={};stamp.generation=generation;stamp.record=id;stamp.context=context;
    }
};
}
