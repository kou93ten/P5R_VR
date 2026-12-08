#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include "third_party/minhook/include/MinHook.h"
#include <intrin.h>
#include "src/first_person/first_person.h"
#include "src/first_person/battle_indicator_native.h"
#include "src/renderer/shared/camera_interop.h"
#include "src/renderer/shared/avatar_tracking_api.h"
#include "src/first_person/headset_pose.h"
#include "src/first_person/profile.h"
#include "src/first_person/mouse_input.h"
#include "src/first_person/hook_startup.h"
#include "src/renderer/shared/input_interop.h"
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <vector>

using namespace fp;
extern "C" {
void* FPOriginalBefore{};void* FPOriginalAfter{};void* FPOriginalVisibilityRestore{};
void* FPOriginalWalk{};
void* FPOriginalScenePose{};
void* FPOriginalCoverHandoff{};void* FPCoverHandoffContinue{};
std::atomic<uint64_t> FPCoverRejectedHandoffs{};
void FPCoverHandoffBridge();
void FPBefore(void*,uint64_t) noexcept;void FPAfter(void*,uint64_t) noexcept;void FPVisibilityRestore(void*,void*) noexcept;
void FPAfterTracked(void*,uint64_t,bool,bool) noexcept;
void FPBeforeBridge();void FPAfterBridge();void FPVisibilityRestoreBridge();
void FPWalkBridge();
void FPScenePoseBridge();
}
namespace {
p5rvr::camera_interop::Host* vrHost{};p5rvr::camera_interop::Client vrClient;
p5rvr::input_interop::Host* inputHost{};
HMODULE self{};uintptr_t base{};std::filesystem::path folder,configurationPath;
std::atomic<bool> launched{},requested{},ready{},suspended{};
std::atomic<const char*> startupPhase{"not_started"};
std::string startupError;
std::atomic<uint64_t> startupAllocationRetries{};
std::atomic<bool> battleActive{},battleCameraSuppressed{},firstPersonBattleEnabled{true};
std::atomic<float> stickX{},stickY{};std::atomic<ULONGLONG> stickTime{};
std::atomic<ULONGLONG> probeUntil{};bool probeWasRequested{};
std::mutex logMutex,publicationMutex;
p5rvr::camera_interop::GetAvatarTracking getAvatarTracking{};
struct AvatarCommand {bool active{};uintptr_t actor{},scene{};ULONGLONG time{};Look base;Matrix rotation{identity()};uint64_t sequence{};};
std::mutex avatarMutex,headPoseMutex;AvatarCommand avatarCommand;HeadsetPoseHistory headsetHistory;
std::atomic<uint64_t> avatarPoseFrames{},avatarPoseSequence{},avatarNeckWrites{},avatarHeadWrites{};std::atomic<float> avatarRotationDegrees{};
Matrix neutral_world(uintptr_t node,uintptr_t parent,const Matrix& current){std::scoped_lock lock(headPoseMutex);return headsetHistory.neutral(node,parent,current);}
std::atomic<std::shared_ptr<const Settings>> settingsStorage{std::make_shared<const Settings>()};
Settings config(){return *settingsStorage.load(std::memory_order_acquire);}
Look look;uintptr_t playerWork{},playerRoot{},cameraContext{};
std::atomic<float> eyeForward{3};
std::atomic<float> savedEyeForward{3};std::atomic<uint64_t> iniSaveFailures{};
ULONGLONG moveTime{};uint64_t moveSequence{},consumedMove{};
bool tracking{};HANDLE instanceMutex{};
uint64_t anchorSequence{};
uintptr_t eventRoot{},eventMarker{},eventScene{};ULONGLONG eventScanTime{};
uintptr_t eventHierarchy{},eventSelectionTarget{};ULONGLONG eventDiscoveryTime{};
std::set<uintptr_t> eventMarkers;
std::atomic<uint64_t> sceneEpoch{},sceneFrames{};
std::mutex sceneMutex;uint64_t preparedEpoch=UINT64_MAX;
uintptr_t preparedScene{},preparedCamera{},preparedHierarchy{};
ULONGLONG preparedTime{};
std::atomic<bool> animatedView{};std::atomic<uint64_t> animatedFrames{};
std::atomic<const char*> sceneReason{"not prepared"};std::string lastSceneError;
std::atomic<uint64_t> cameraCalls{},packetVerified{},restoreVerified{},visibilityCalls{},movementBasisCalls{},posedFrames{};
std::atomic<uintptr_t> evaluatedRoot{},evaluatedNeck{},evaluatedHead{},evaluatedWork{};
std::atomic<float> evaluatedYaw{},evaluatedPitch{};
std::atomic<ULONGLONG> evaluatedTime{};
struct FieldPoseCommand {FieldControlIdentity owner;uintptr_t neck{},head{},neckParent{},headParent{};Look look;ULONGLONG time{};};
std::atomic<std::shared_ptr<const FieldPoseCommand>> fieldPoseCommand;
thread_local FieldControlIdentity movementOwner;
thread_local Look movementLook;
std::atomic<uint64_t> rootEvaluations{},neckEvaluations{},headEvaluations{};
struct SceneLookCommand {bool enabled{};uintptr_t actor{},scene{};ULONGLONG time{};Look desired{};};
std::mutex sceneCommandMutex;SceneLookCommand sceneCommand;
Look sceneLook;std::atomic<uintptr_t> sceneLookActor{};
std::chrono::steady_clock::time_point sceneLookClock{};uint64_t sceneInputEpoch=UINT64_MAX;
std::atomic<bool> sceneLookEnabled{},sceneInput{};
std::atomic<float> desiredSceneYaw{},desiredScenePitch{};
std::atomic<uint64_t> scenePoseApplications{},sceneLookSteps{};
std::atomic<uint64_t> sceneLookMismatchFrames{};std::atomic<float> sceneLookMaxError{};
std::atomic<uint64_t> sceneRigInvalidations{},sceneRigRebuilds{},sceneRigRetries{};
std::atomic<uintptr_t> bodyOwner{};
std::atomic<uint64_t> bodyFadeCalls{},bodyFadeOverrides{};
std::atomic<uint32_t> bodyFadeInput{},bodyFadeOutput{};
std::atomic<uint64_t> otherBodyFadeOverrides{};std::atomic<uintptr_t> lastOtherBodyRoot{},lastOtherFadeState{};
struct MeshActivity {std::atomic<uintptr_t> mesh{};std::atomic<ULONGLONG> time{};};
std::array<MeshActivity,512> meshActivity;
std::atomic<uintptr_t> observedCameraTarget{};std::atomic<ULONGLONG> observedTargetTime{};
std::atomic<uint64_t> sceneActorChoices{},multiActorSelections{};
std::atomic<bool> selectedActorAnimated{},selectedActorTargeted{};
size_t activity_slot(uintptr_t mesh){return ((mesh>>4)^(mesh>>16))&(meshActivity.size()-1);}
bool recently_animated(uintptr_t mesh,ULONGLONG now){auto& a=meshActivity[activity_slot(mesh)];auto time=a.time.load();return a.mesh.load()==mesh&&now-time<250;}
bool copy(void* out,const void* in,size_t bytes)noexcept{__try{std::memcpy(out,in,bytes);return true;}__except(EXCEPTION_EXECUTE_HANDLER){return false;}}
template<class T>T read(uintptr_t address){T out{};if(!copy(&out,reinterpret_cast<void*>(address),sizeof(out)))throw std::runtime_error("unreadable game object");return out;}
uint64_t camera_freshness_ms()noexcept{

    constexpr std::array<unsigned char,7> profile{0x48,0x8b,0x0d,0x43,0xe4,0x79,0x02};
    std::array<unsigned char,7> bytes{};uintptr_t timer{};float limit{};
    if(!base||!copy(bytes.data(),reinterpret_cast<void*>(base+0x1bb42e),bytes.size())||bytes!=profile||
       !copy(&timer,reinterpret_cast<void*>(base+0x2959878),sizeof(timer))||!timer||
       !copy(&limit,reinterpret_cast<void*>(timer+0x14),sizeof(limit)))return 100;
    return game_update_freshness_ms(limit);
}
bool writable(uintptr_t p,size_t n){MEMORY_BASIC_INFORMATION m{};if(!p||p+n<p||!VirtualQuery(reinterpret_cast<void*>(p),&m,sizeof(m))||m.State!=MEM_COMMIT||m.Protect&(PAGE_GUARD|PAGE_NOACCESS))return false;auto f=m.Protect&255;return (f==PAGE_READWRITE||f==PAGE_WRITECOPY||f==PAGE_EXECUTE_READWRITE||f==PAGE_EXECUTE_WRITECOPY)&&p+n<=reinterpret_cast<uintptr_t>(m.BaseAddress)+m.RegionSize;}
template<class T>void write(uintptr_t p,const T& value){if(!writable(p,sizeof(value))||!copy(reinterpret_cast<void*>(p),&value,sizeof(value)))throw std::runtime_error("unwritable game object");}
bool focused(){DWORD pid{};GetWindowThreadProcessId(GetForegroundWindow(),&pid);return pid==GetCurrentProcessId();}
bool view_active(){
    if(focused())return true;

    p5rvr::camera_interop::AvatarTracking tracking;
    return getAvatarTracking&&getAvatarTracking(&tracking)==ERROR_SUCCESS&&tracking.valid;
}
void log(const char* format,...){std::scoped_lock lock(logMutex);FILE* f{};_wfopen_s(&f,(folder/L"P5R_FP.log").c_str(),L"a");if(!f)return;fprintf(f,"[%llu] ",GetTickCount64());va_list a;va_start(a,format);vfprintf(f,format,a);va_end(a);fputc('\n',f);fclose(f);}
uintptr_t primary(){auto node=read<uintptr_t>(base+0x252e3b0);return node?read<uintptr_t>(node+0x10):0;}
struct Published {bool active{};uintptr_t source{};ULONGLONG time{};uint64_t sequence{};Vec3 eye{},camera{};Matrix view{};float yaw{},pitch{};};
Published published;
void invalidate(){std::scoped_lock lock(publicationMutex);published.active=false;}
Published snapshot(){std::scoped_lock lock(publicationMutex);auto p=published;p.active=p.active&&requested&&!suspended&&!battleCameraSuppressed&&view_active()&&GetTickCount64()-p.time<camera_freshness_ms();return p;}
bool battle_indicator_camera(uintptr_t source,battle_hud::Camera& output)noexcept{
    try{const auto p=snapshot();if(!p.active||!battleActive||p.source!=source)return false;
        output.view=p.view;output.sequence=p.sequence;
        output.projection=first_person_projection(read<Matrix>(source+0x60),read<std::array<float,4>>(source+0x1a0),config()).matrix;return true;
    }catch(...){return false;}
}
bool release_look(){return (GetAsyncKeyState(int(config().releaseLookKey))&0x8000)!=0;}
void disable_scene_look(bool reset=false){
    sceneLookEnabled=false;sceneInput=false;if(reset)sceneLookActor=0;
    std::scoped_lock lock(sceneCommandMutex);sceneCommand.enabled=false;
}

struct Node {uintptr_t ptr{},parent{};Matrix world{};std::string name;bool headBranch{};};
std::vector<Node> skeleton;
size_t neckIndex{},headIndex{},leftIndex{},rightIndex{};
struct MeshOwner {uintptr_t ptr{},parent{},hierarchy{};};
std::vector<MeshOwner> animationMeshes;
std::atomic<uint64_t> animationWaits{},animationRetries{},animationTimeouts{};
bool below(uintptr_t node,uintptr_t ancestor){
    for(unsigned i=0;node&&i<32;++i){if(node==ancestor)return true;if(read<uint32_t>(node)!=3)return false;node=read<uintptr_t>(node+8);}return false;
}
void bind_meshes(){
    animationMeshes.clear();std::set<uintptr_t> seen;
    auto node=skeleton[headIndex].ptr;
    for(unsigned depth=0;node&&depth<32;++depth){
        auto object=read<uintptr_t>(node+0x110);
        for(unsigned count=0;object&&count<32;++count){
            if(read<uintptr_t>(object+8)!=node)throw std::runtime_error("mesh attachment ownership changed");
            if(read<uint32_t>(object)==2&&seen.insert(object).second){
                auto hierarchy=read<uintptr_t>(object+0x28);
                if(!hierarchy||read<uint32_t>(hierarchy)!=3)throw std::runtime_error("mesh hierarchy unavailable");
                animationMeshes.push_back({object,node,hierarchy});
            }
            object=read<uintptr_t>(object+0x18);
        }
        node=read<uintptr_t>(node+8);
    }
    if(animationMeshes.empty())throw std::runtime_error("Joker animation owner unavailable");
}
uint32_t animation_flags(){
    uint32_t flags{};
    for(const auto& m:animationMeshes){
        if(read<uint32_t>(m.ptr)!=2||read<uintptr_t>(m.ptr+8)!=m.parent||read<uintptr_t>(m.ptr+0x28)!=m.hierarchy)throw std::runtime_error("animation owner changed");
        flags|=read<uint32_t>(m.ptr+0x14c);
    }
    return flags;
}
bool capture_anchors(){
    if(!anchor_indices_valid(skeleton.size(),neckIndex,headIndex,leftIndex,rightIndex)||animationMeshes.empty())return false;
    const std::array indices{size_t(0),neckIndex,headIndex,leftIndex,rightIndex};
    auto deadline=GetTickCount64()+16;bool waited=false;
    do{
        auto before=animation_flags();
        if(!(before&5u)){
            AnchorMatrices first{},second{};
            for(size_t i=0;i<indices.size();++i){
                const auto& n=skeleton[indices[i]];
                if(read<uint32_t>(n.ptr)!=3||read<uintptr_t>(n.ptr+8)!=n.parent||!below(n.ptr,playerRoot))throw std::runtime_error("anchor ownership changed");
                first[i]=read<Matrix>(n.ptr+0x20);
            }
            MemoryBarrier();
            for(size_t i=0;i<indices.size();++i)second[i]=read<Matrix>(skeleton[indices[i]].ptr+0x20);
            auto after=animation_flags();
            if(completed_anchor_read(before,after,first,second)){
                for(size_t i=0;i<indices.size();++i)skeleton[indices[i]].world=neutral_world(skeleton[indices[i]].ptr,skeleton[indices[i]].parent,first[i]);
                return true;
            }
            ++animationRetries;
        }
        if(!waited){++animationWaits;waited=true;}
        SwitchToThread();
    }while(GetTickCount64()<deadline);
    if(animationTimeouts.fetch_add(1)<3)log("Animation completion pending; retaining last completed camera pose");
    return false;
}
bool descendant(size_t index,size_t ancestor){for(size_t n=0;n<skeleton.size();++n){if(index==ancestor)return true;auto parent=skeleton[index].parent;auto it=std::find_if(skeleton.begin(),skeleton.end(),[&](const auto& v){return v.ptr==parent;});if(it==skeleton.end())return false;index=size_t(it-skeleton.begin());}return false;}
std::string node_name(uintptr_t ptr){auto n=read<uint32_t>(ptr+0x100);if(!n||n>127)return {};std::string s(n,'\0');if(!copy(s.data(),reinterpret_cast<void*>(read<uintptr_t>(ptr+0xf8)),n))return {};return s;}
struct RigNode {uintptr_t ptr{},parent{};unsigned branch{};};
struct SceneRig {uintptr_t root{},pivot{},neck{},head{},marker{};std::vector<RigNode> nodes;std::vector<RigTopology> topology;};
struct RigCache {uintptr_t parent{},hierarchy{},child{};std::shared_ptr<const SceneRig> rig;ULONGLONG retryAfter{};};
std::mutex rigMutex;std::map<uintptr_t,RigCache> sceneRigs;
std::shared_ptr<const SceneRig> build_scene_rig(uintptr_t root){
    std::vector<Node> nodes;std::vector<uintptr_t> stack{root};std::set<uintptr_t> seen;bool joker=false;
    while(!stack.empty()&&seen.size()<2048){
        auto p=stack.back();stack.pop_back();if(!p||!seen.insert(p).second)continue;
        if(read<uint32_t>(p)!=3||!writable(p+0x20,64))return {};
        auto name=node_name(p);joker=joker||joker_model_name(name);
        nodes.push_back({p,read<uintptr_t>(p+8),read<Matrix>(p+0x20),std::move(name)});
        if(p!=root)stack.push_back(read<uintptr_t>(p+0xe0));stack.push_back(read<uintptr_t>(p+0xd8));
    }
    if(!joker||!stack.empty())return {};
    std::vector<RigBone> bones;bones.reserve(nodes.size());
    for(const auto& n:nodes)bones.push_back({n.ptr,n.parent,n.name,usable_transform(n.world)});
    const auto anchors=scene_rig_bones(bones);if(!anchors)return {};
    const auto neck=anchors->neck,head=anchors->head,pivot=anchors->pivot;
    auto rig=std::make_shared<SceneRig>();rig->root=root;rig->pivot=pivot;rig->neck=neck;rig->head=head;
    for(const auto& n:nodes){
        rig->nodes.push_back({n.ptr,n.parent,(below(n.ptr,neck)?1u:0u)|(below(n.ptr,head)?2u:0u)});
        rig->topology.push_back({n.ptr,n.parent,read<uintptr_t>(n.ptr+0xd8),n.ptr==root?0:read<uintptr_t>(n.ptr+0xe0)});
        if(!rig->marker&&joker_model_name(n.name))rig->marker=n.ptr;
    }
    return rig;
}
bool scene_rig_current(const SceneRig& rig){
    if(!rig.marker||!joker_model_name(node_name(rig.marker))||node_name(rig.neck)!="Bip01 Neck"||node_name(rig.head)!="Bip01 Head"||!below(rig.head,rig.neck)||!below(rig.neck,rig.pivot))return false;
    thread_local std::vector<RigTopology> observed;observed.clear();observed.reserve(rig.topology.size());
    for(const auto& n:rig.topology){
        if(read<uint32_t>(n.node)!=3)return false;
        observed.push_back({n.node,read<uintptr_t>(n.node+8),read<uintptr_t>(n.node+0xd8),n.node==rig.root?0:read<uintptr_t>(n.node+0xe0)});
    }
    return same_rig_topology(rig.topology,observed);
}
void invalidate_scene_rig(uintptr_t mesh){
    std::scoped_lock lock(rigMutex);sceneRigs.erase(mesh);++sceneRigInvalidations;
}
void apply_scene_look(uintptr_t mesh)noexcept{
    if(requested&&!suspended){auto& activity=meshActivity[activity_slot(mesh)];activity.mesh=mesh;activity.time=GetTickCount64();}
    if(!sceneLookEnabled||!requested||suspended||battleCameraSuppressed)return;
    try{
        SceneLookCommand command;{std::scoped_lock lock(sceneCommandMutex);command=sceneCommand;}
        if(!command.enabled||GetTickCount64()-command.time>=camera_freshness_ms()||!view_active()||read<uintptr_t>(base+0x252e3b0)!=command.scene||read<uint32_t>(mesh)!=2)return;
        auto parent=read<uintptr_t>(mesh+8),hierarchy=read<uintptr_t>(mesh+0x28);
        if(!parent||!hierarchy||!below(parent,command.actor))return;

        for(unsigned attempt=0;attempt<2;++attempt){
        auto child=read<uintptr_t>(hierarchy+0xd8);std::shared_ptr<const SceneRig> rig;
        {std::scoped_lock lock(rigMutex);auto it=sceneRigs.find(mesh);if(it!=sceneRigs.end()&&it->second.parent==parent&&it->second.hierarchy==hierarchy&&it->second.child==child){
            rig=it->second.rig;if(!rig&&GetTickCount64()<it->second.retryAfter)return;
        }}
        if(!rig){
            ++sceneRigRetries;rig=build_scene_rig(hierarchy);
            {std::scoped_lock lock(rigMutex);if(sceneRigs.size()>64)sceneRigs.clear();sceneRigs[mesh]={parent,hierarchy,child,rig,GetTickCount64()+100};}
            if(!rig)return;
            ++sceneRigRebuilds;
        }
        if(!scene_rig_current(*rig)){invalidate_scene_rig(mesh);continue;}
        auto untracked=[&](uintptr_t node){return neutral_world(node,read<uintptr_t>(node+8),read<Matrix>(node+0x20));};
        auto delta=scene_pose_deltas(untracked(rig->pivot),untracked(rig->neck),untracked(rig->head),command.desired,config());

        thread_local std::vector<Matrix> transformed;transformed.resize(rig->nodes.size());
        for(size_t i=0;i<rig->nodes.size();++i){const auto& n=rig->nodes[i];
            auto world=neutral_world(n.ptr,n.parent,read<Matrix>(n.ptr+0x20));const auto& turn=(n.branch&2)?delta.head:(n.branch&1)?delta.neck:delta.body;
            transformed[i]=affine(world)?multiply(turn,world):world;
        }
        if(!scene_rig_current(*rig)){invalidate_scene_rig(mesh);continue;}
        for(size_t i=0;i<rig->nodes.size();++i)if(!copy(reinterpret_cast<void*>(rig->nodes[i].ptr+0x20),transformed[i].data(),64)){invalidate_scene_rig(mesh);return;}
        ++scenePoseApplications;return;
        }
    }catch(...){invalidate_scene_rig(mesh);}
}
void apply_avatar_headset(uintptr_t mesh)noexcept{
    if(!getAvatarTracking||!requested||suspended||battleCameraSuppressed)return;
    try{
        AvatarCommand command;{std::scoped_lock lock(avatarMutex);command=avatarCommand;}
        if(!command.active||GetTickCount64()-command.time>=100||!view_active()||read<uintptr_t>(base+0x252e3b0)!=command.scene||read<uint32_t>(mesh)!=2)return;
        const auto parent=read<uintptr_t>(mesh+8),hierarchy=read<uintptr_t>(mesh+0x28);
        if(!parent||!hierarchy||!below(parent,command.actor))return;
        std::shared_ptr<const SceneRig> rig;
        {std::scoped_lock lock(rigMutex);auto it=sceneRigs.find(mesh);if(it!=sceneRigs.end()&&it->second.parent==parent&&it->second.hierarchy==hierarchy)rig=it->second.rig;}
        if(!rig||!scene_rig_current(*rig)){
            rig=build_scene_rig(hierarchy);if(!rig)return;
            {std::scoped_lock lock(rigMutex);sceneRigs[mesh]={parent,hierarchy,read<uintptr_t>(hierarchy+0xd8),rig,0};}
        }
        std::scoped_lock poseLock(headPoseMutex);
        auto neutral=[&](uintptr_t node){return headsetHistory.neutral(node,read<uintptr_t>(node+8),read<Matrix>(node+0x20));};
        const auto delta=headset_pose_deltas(neutral(rig->neck),neutral(rig->head),command.base,command.rotation,config().neckShare);
        struct Transform {uintptr_t node,parent;Matrix before,after;};
        thread_local std::vector<Transform> writes;writes.clear();
        for(const auto& n:rig->nodes)if(n.branch&1){
            const auto before=neutral(n.ptr);if(!affine(before))continue;
            writes.push_back({n.ptr,n.parent,before,multiply(n.branch&2?delta.head:delta.neck,before)});
        }
        if(!scene_rig_current(*rig))return;

        for(const auto& w:writes)headsetHistory.record(w.node,w.parent,w.before,w.after);
        for(const auto& w:writes){if(!copy(reinterpret_cast<void*>(w.node+0x20),w.after.data(),64)){invalidate_scene_rig(mesh);return;}if(w.node==rig->neck)++avatarNeckWrites;if(w.node==rig->head)++avatarHeadWrites;}
        avatarPoseSequence=command.sequence;++avatarPoseFrames;
    }catch(...){invalidate_scene_rig(mesh);}
}
void publish_avatar_command(){
    AvatarCommand command;auto p=snapshot();
    if(p.active&&getAvatarTracking){
        p5rvr::camera_interop::AvatarTracking tracked;
        if(getAvatarTracking(&tracked)==0&&tracked.valid){
            (void)rotation_fraction(tracked.rotation,1);
            command={true,bodyOwner.load(),read<uintptr_t>(base+0x252e3b0),GetTickCount64(),{p.yaw,p.pitch},tracked.rotation,tracked.sequence};
            const float cosine=std::clamp((tracked.rotation[0]+tracked.rotation[5]+tracked.rotation[10]-1)*.5f,-1.f,1.f);avatarRotationDegrees=std::acos(cosine)*180/pi;
        }
    }
    std::scoped_lock lock(avatarMutex);
    if(avatarCommand.actor!=command.actor||avatarCommand.scene!=command.scene){std::scoped_lock poseLock(headPoseMutex);headsetHistory.clear();}
    avatarCommand=command;
}
bool bind(uintptr_t root,bool announce=true){
    skeleton.clear();animationMeshes.clear();std::vector<uintptr_t> stack{root};std::set<uintptr_t> seen;
    while(!stack.empty()&&seen.size()<2048){
        auto p=stack.back();stack.pop_back();if(!p||!seen.insert(p).second)continue;
        if(read<uint32_t>(p)!=3)return false;
        skeleton.push_back({p,read<uintptr_t>(p+8),read<Matrix>(p+0x20),node_name(p)});
        if(p!=root)stack.push_back(read<uintptr_t>(p+0xe0));stack.push_back(read<uintptr_t>(p+0xd8));
    }
    if(!stack.empty())return false;
    auto find=[&](const char* name,std::optional<size_t> under)->size_t{size_t found=SIZE_MAX;for(size_t i=0;i<skeleton.size();++i)if(skeleton[i].name==name&&usable_transform(skeleton[i].world)&&(!under||descendant(i,*under))){if(found!=SIZE_MAX)throw std::runtime_error("ambiguous player skeleton");found=i;}if(found==SIZE_MAX)throw std::runtime_error(std::string("missing bone: ")+name);return found;};
    neckIndex=find("Bip01 Neck",{});headIndex=find("Bip01 Head",neckIndex);leftIndex=find("b l eye00",headIndex);rightIndex=find("b r eye00",headIndex);
    for(size_t i=0;i<skeleton.size();++i)skeleton[i].headBranch=descendant(i,headIndex);
    auto eyes=position(skeleton[leftIndex].world)-position(skeleton[rightIndex].world);float d=std::sqrt(dot(eyes,eyes));if(d<2||d>12)return false;
    bind_meshes();
    if(announce)log("BOUND root=%p nodes=%zu neck=%p head=%p left_eye=%p right_eye=%p",reinterpret_cast<void*>(root),skeleton.size(),reinterpret_cast<void*>(skeleton[neckIndex].ptr),reinterpret_cast<void*>(skeleton[headIndex].ptr),reinterpret_cast<void*>(skeleton[leftIndex].ptr),reinterpret_cast<void*>(skeleton[rightIndex].ptr));return true;
}
float yaw_of(const Matrix& m){return std::atan2(m[8],m[10]);}
uintptr_t root_of(uintptr_t work){auto model=read<uintptr_t>(work+0x2670);return model?read<uintptr_t>(model+0x2e8):0;}
bool eligible(uintptr_t work,uintptr_t context,uintptr_t root){
    if(!root||!context||read<uint16_t>(work+0x2c50)!=0||read<uintptr_t>(context+0x58)!=root)return false;
    if(read<uintptr_t>(context+0x50)!=primary())return false;
    auto flags=read<uint32_t>(context+0xc);return !(flags&4)&&read<uint32_t>(context+8)==1;
}
bool actor_visible(uintptr_t root);
FieldControlIdentity current_field_owner(uintptr_t work){
    const auto root=root_of(work),task=read<uintptr_t>(work+0x100),context=task?read<uintptr_t>(task+0x48):0;
    if(!root||!context||!eligible(work,context,root)||!actor_visible(root))return {};
    return {work,root,context,primary()};
}
bool field_command_current(const FieldPoseCommand& command){
    if(!requested||suspended||battleCameraSuppressed||fieldPoseCommand.load().get()!=&command||GetTickCount64()-command.time>=camera_freshness_ms()||evaluatedTime.load()!=command.time)return false;
    try{return view_active()&&same_field_control(command.owner,current_field_owner(command.owner.work));}catch(...){return false;}
}
using Move=void(*)(void*,float);Move originalMove{};
using Coordinator=void(*)();Coordinator originalCoordinator{};
using Inverse=void*(*)(Matrix*,const Matrix*);Inverse originalInverse{};
using Pad=bool(WINAPI*)(unsigned,unsigned short*,unsigned*);Pad originalPad{};
using Builder=void(*)(void*,uint32_t,uint32_t);Builder originalBuilder{};
using Visibility=uintptr_t(*)(void*,void*);Visibility originalVisibility{};
using Evaluate=void(*)(void*);Evaluate originalEvaluate{};
using DistanceFade=uint32_t(*)(void*,uint32_t);DistanceFade originalDistanceFade{};
thread_local bool movementScope{};
uint32_t distance_fade(void* state,uint32_t color){
    ++bodyFadeCalls;bool apply=false;
    const auto address=reinterpret_cast<uintptr_t>(state);uintptr_t root{};
    try{
        auto current=snapshot();
        if(config().keepBodyVisible&&current.active&&writable(address,24)){
            auto model=read<uintptr_t>(address);root=model?read<uintptr_t>(model+0x2e8):0;
            apply=root&&actor_visible(root)&&std::isfinite(read<float>(address+0x10));
        }
    }catch(...){}
    if(!apply)return originalDistanceFade(state,color);

    auto result=without_proximity_fade(*reinterpret_cast<float*>(address+0x10),[&]{return originalDistanceFade(state,color);});
    bodyFadeInput=color;bodyFadeOutput=result;++bodyFadeOverrides;
    try{if(!below(root,bodyOwner.load())){lastOtherBodyRoot=root;lastOtherFadeState=address;++otherBodyFadeOverrides;}}catch(...){}
    return result;
}

void evaluate(void* node){
    const auto address=reinterpret_cast<uintptr_t>(node);
    const auto command=fieldPoseCommand.load();
    const auto root=command?command->owner.root:0,neck=command?command->neck:0,head=command?command->head:0;
    bool apply=command&&(address==root||address==neck||address==head)&&field_command_current(*command);
    if(apply&&address==root){
        try{const float yaw=command->look.yaw;const std::array<float,4> q{0,std::sin(yaw*.5f),0,std::cos(yaw*.5f)};write(address+0xb0,q);write(command->owner.work+0x2a20,q);++rootEvaluations;}catch(...){apply=false;}
    }
    originalEvaluate(node);
    if(apply&&(address==neck||address==head)&&fieldPoseCommand.load()==command&&field_command_current(*command)){
        try{if(read<uint32_t>(address)!=3||read<uintptr_t>(address+8)!=(address==neck?command->neckParent:command->headParent)||!below(address,root))return;
            auto world=read<Matrix>(address+0x20);if(!usable_transform(world))return;float fraction=address==neck?config().neckShare:1-config().neckShare;
            auto delta=around(position(world),right(command->look.yaw),command->look.pitch*fraction);write(address+0x20,multiply(delta,world));
            if(address==neck)++neckEvaluations;else ++headEvaluations;
        }catch(...){invalidate();}
    }
}

void* inverse(Matrix* out,const Matrix* in){
    auto result=originalInverse(out,in);

    if(movementScope&&reinterpret_cast<uintptr_t>(_ReturnAddress())==base+0x1121a8c){try{if(same_field_control(movementOwner,current_field_owner(movementOwner.work)))*out=camera_world(position(*out),movementLook.yaw,0);}catch(...){}}
    return result;
}
void observe_pad(unsigned slot,unsigned short* state)noexcept{
    if(slot==0&&state){stickX=(float(state[1])-128)/127.f;stickY=(128-float(state[2]))/128.f;stickTime=GetTickCount64();if(snapshot().active&&!release_look()&&(!animatedView||sceneInput)){state[1]=128;state[2]=128;}}
}
bool WINAPI pad(unsigned slot,unsigned short* state,unsigned* error){
    bool ok=originalPad(slot,state,error);if(ok)observe_pad(slot,state);
    return ok;
}
void move(void* task,float delta){
    bool control=false;uintptr_t work{},root{},context{};
    uint64_t commandSequence{};std::shared_ptr<const FieldPoseCommand> command;
    {

    std::scoped_lock lock(sceneMutex);evaluatedTime=0;
    try{
        work=read<uintptr_t>(reinterpret_cast<uintptr_t>(task)+0x48);root=root_of(work);
        auto cameraTask=read<uintptr_t>(work+0x100);context=cameraTask?read<uintptr_t>(cameraTask+0x48):0;

        if(context&&read<uintptr_t>(context+0x50)==primary()){
            auto target=read<uintptr_t>(context+0x58);
            if(target&&actor_visible(target)){observedCameraTarget=target;observedTargetTime=GetTickCount64();}
        }
        control=requested&&!suspended&&!battleCameraSuppressed&&view_active()&&usable_frame_delta(delta)&&eligible(work,context,root);
        if(control){
            disable_scene_look(true);
            if(!tracking||root!=playerRoot){playerRoot=root;if(!bind(root))throw std::runtime_error("unsupported skeleton");look={yaw_of(read<Matrix>(root+0x20)),0};}
            Stick s{};if(GetTickCount64()-stickTime.load()<camera_freshness_ms())s={stickX.load(),stickY.load()};
            if(auto until=probeUntil.load();until>GetTickCount64())s=GetTickCount64()+1500<until?Stick{.4f,.3f}:Stick{};
            if(!release_look())look.step(s,delta,config());playerWork=work;cameraContext=context;moveTime=GetTickCount64();++moveSequence;
            auto mouse=mouse_input::take();if(!release_look())look.mouse(mouse.x,mouse.y,config());
            evaluatedYaw=look.yaw;evaluatedPitch=look.pitch;evaluatedWork=work;
            if(!anchor_indices_valid(skeleton.size(),neckIndex,headIndex,leftIndex,rightIndex))throw std::runtime_error("movement anchors changed");
            evaluatedNeck=skeleton[neckIndex].ptr;evaluatedHead=skeleton[headIndex].ptr;evaluatedRoot=root;evaluatedTime=moveTime;
            command=std::make_shared<const FieldPoseCommand>(FieldPoseCommand{{work,root,context,primary()},skeleton[neckIndex].ptr,skeleton[headIndex].ptr,skeleton[neckIndex].parent,skeleton[headIndex].parent,look,moveTime});
            fieldPoseCommand.store(command);commandSequence=moveSequence;
        }
    }catch(const std::exception& e){if(tracking)log("SUSPEND %s",e.what());control=false;}
    tracking=control;if(!control)evaluatedTime=0;
    }

    struct NativeScope {bool scope=movementScope;FieldControlIdentity owner=movementOwner;Look look=movementLook;~NativeScope(){movementScope=scope;movementOwner=owner;movementLook=look;}};
    {NativeScope scope;movementScope=control;movementOwner=command?command->owner:FieldControlIdentity{};movementLook=command?command->look:Look{};originalMove(task,delta);}
    std::scoped_lock lock(sceneMutex);
    if(control){try{if(moveSequence==commandSequence&&fieldPoseCommand.load()==command&&field_command_current(*command)){const auto yaw=command->look.yaw;const std::array<float,4> q{0,std::sin(yaw*.5f),0,std::cos(yaw*.5f)};write(work+0x2a20,q);}else if(moveSequence==commandSequence){tracking=false;evaluatedTime=0;}}catch(...){if(moveSequence==commandSequence){tracking=false;evaluatedTime=0;}invalidate();}}
    else {evaluatedTime=0;if(!sceneLookEnabled)mouse_input::discard();}
}
bool actor_visible(uintptr_t root){
    if(!root||!usable_transform(read<Matrix>(root+0x20)))return false;
    const auto scene=read<uintptr_t>(base+0x252e3b0);
    const auto hierarchy=scene?read<uintptr_t>(scene+0x50):0;
    if(!hierarchy)return false;

    std::set<uintptr_t> seen;
    for(unsigned depth=0;root&&depth<32;++depth){
        if(!seen.insert(root).second||read<uint32_t>(root)!=3)return false;
        float visible=read<float>(root+0x108);if(!std::isfinite(visible)||visible<=0)return false;
        if(root==hierarchy)return true;
        root=read<uintptr_t>(root+8);
    }
    return false;
}
bool update_scene_look(bool advanceInput=false){
    if(!config().freeLookInScenes){disable_scene_look();mouse_input::discard();return true;}
    auto actor=animationMeshes.back().parent;auto now=GetTickCount64();const auto clock=std::chrono::steady_clock::now();
    if(sceneLookActor.load()!=actor){
        disable_scene_look();
        if(!capture_anchors())return false;
        auto head=skeleton[headIndex].world;auto direction=normalized(Vec3{head[4],head[5],head[6]});
        sceneLook={std::atan2(direction.x,direction.z),std::asin(std::clamp(direction.y,-1.f,1.f))};
        sceneLookActor=actor;sceneLookClock=clock;sceneInputEpoch=UINT64_MAX;mouse_input::discard();
    }
    const bool input=!release_look();sceneInput=input;sceneLookEnabled=true;
    const auto epoch=sceneEpoch.load();
    if(advanceInput&&sceneInputEpoch!=epoch){
        float delta=std::chrono::duration<float>(clock-sceneLookClock).count();sceneLookClock=clock;sceneInputEpoch=epoch;
        if(input){
            Stick s{};if(now-stickTime.load()<camera_freshness_ms())s={stickX.load(),stickY.load()};
            if(auto until=probeUntil.load();until>now)s=now+1500<until?Stick{.4f,.3f}:Stick{};
            sceneLook.step(s,delta,config());auto mouse=mouse_input::take();sceneLook.mouse(mouse.x,mouse.y,config());++sceneLookSteps;
        }else mouse_input::discard();
    }
    desiredSceneYaw=sceneLook.yaw;desiredScenePitch=sceneLook.pitch;
    {std::scoped_lock lock(sceneCommandMutex);sceneCommand={true,actor,read<uintptr_t>(base+0x252e3b0),now,sceneLook};}
    return true;
}
void publish_root(uintptr_t rootAddress,uintptr_t work,bool controlled){
    if(view_mode(requested&&!suspended&&view_active(),actor_visible(rootAddress),controlled)==ViewMode::Regular){disable_scene_look();invalidate();return;}
    auto source=primary();
    if(!source||read<uint32_t>(source)!=5||std::abs(read<Matrix>(source+0x60)[11]+1)>.001f){disable_scene_look();invalidate();return;}
    const bool actorChanged=playerRoot!=rootAddress;
    if(actorChanged||skeleton.empty()){
        playerRoot=rootAddress;
        try{if(!bind(playerRoot,actorChanged))throw std::runtime_error("Joker eye anchors unavailable");}
        catch(...){skeleton.clear();throw;}
    }
    if(std::max({neckIndex,headIndex,leftIndex,rightIndex})>=skeleton.size())throw std::runtime_error("incomplete Joker skeleton binding");
    playerWork=work;
    if(controlled)disable_scene_look(true);
    else if(!update_scene_look())return;

    if(controlled){
        if(!capture_anchors())return;
        auto command=fieldPoseCommand.load();if(!command||command->owner.root!=playerRoot||!field_command_current(*command))return;
        reinterpret_cast<Evaluate>(base+0x191ba0)(reinterpret_cast<void*>(playerRoot));
    }
    if(!capture_anchors())return;
    auto left=position(skeleton[leftIndex].world),rightEye=position(skeleton[rightIndex].world);
    auto eye=(left+rightEye)*.5f;
    if(!usable_eye_anchors(skeleton[neckIndex].world,skeleton[headIndex].world,skeleton[leftIndex].world,skeleton[rightIndex].world))throw std::runtime_error("Joker head/eye anatomy outside bounds");
    auto viewLook=look;
    if(!controlled){
        const auto& head=skeleton[headIndex].world;
        auto direction=normalized(Vec3{head[4],head[5],head[6]});
        viewLook={std::atan2(direction.x,direction.z),std::asin(std::clamp(direction.y,-.9999f,.9999f))};
        if(sceneLookEnabled){
            float error=std::max(std::abs(std::remainder(viewLook.yaw-sceneLook.yaw,2*pi)),std::abs(viewLook.pitch-sceneLook.pitch))*180/pi;
            if(error>.05f)++sceneLookMismatchFrames;
            auto maximum=sceneLookMaxError.load();while(error>maximum&&!sceneLookMaxError.compare_exchange_weak(maximum,error)){}
        }
    }
    auto camera=eye+forward(viewLook.yaw,viewLook.pitch)*eyeForward.load();
    Published next{true,source,GetTickCount64(),++anchorSequence,eye,camera,rigid_inverse(camera_world(camera,viewLook.yaw,viewLook.pitch)),viewLook.yaw,viewLook.pitch};
    bodyOwner=animationMeshes.back().parent;
    if(controlled){

        const auto scene=read<uintptr_t>(base+0x252e3b0);
        const auto hierarchy=scene?read<uintptr_t>(scene+0x50):0;
        auto marker=std::find_if(skeleton.begin(),skeleton.end(),[](const Node& n){return joker_model_name(n.name);});
        if(scene&&hierarchy&&marker!=skeleton.end()){
            if(scene!=eventScene||hierarchy!=eventHierarchy){eventMarkers.clear();eventDiscoveryTime=0;}
            eventScene=scene;eventHierarchy=hierarchy;eventRoot=rootAddress;eventMarker=marker->ptr;
            eventMarkers.insert(eventMarker);eventScanTime=next.time;
            eventSelectionTarget=next.time-observedTargetTime.load()<camera_freshness_ms()?observedCameraTarget.load():0;
        }
    }
    {std::scoped_lock lock(publicationMutex);published=next;}sceneReason="available";lastSceneError.clear();animatedView=!controlled;++posedFrames;if(!controlled)++animatedFrames;
}
uintptr_t find_scene_actor(){
    const auto scene=read<uintptr_t>(base+0x252e3b0);
    const auto hierarchy=scene?read<uintptr_t>(scene+0x50):0;
    if(scene!=eventScene||hierarchy!=eventHierarchy){eventScene=scene;eventHierarchy=hierarchy;eventRoot=0;eventScanTime=0;eventDiscoveryTime=0;eventSelectionTarget=0;eventMarkers.clear();}
    const auto now=GetTickCount64();
    const auto target=now-observedTargetTime.load()<camera_freshness_ms()?observedCameraTarget.load():0;
    bool cachedPresent=false;
    if(eventRoot&&actor_visible(eventRoot)&&joker_model_name(node_name(eventMarker))){
        auto p=eventMarker;
        for(unsigned depth=0;p&&depth<32;++depth){if(p==eventRoot){cachedPresent=true;break;}p=read<uintptr_t>(p+8);}
    }
    if(reuse_scene_actor(cachedPresent,now,eventScanTime,target,eventSelectionTarget))return eventRoot;
    const auto fallback=cachedPresent?eventRoot:0;
    const auto fallbackMarker=eventMarker;
    const bool targetChanged=target!=eventSelectionTarget;
    eventRoot=0;
    if(!cachedPresent&&!targetChanged&&eventScanTime&&now-eventScanTime<250)return 0;
    eventScanTime=now;eventSelectionTarget=target;if(!hierarchy)return 0;

    if(eventMarkers.empty()||!cachedPresent||targetChanged||now-eventDiscoveryTime>=1000){
        std::vector<uintptr_t> stack{hierarchy};std::set<uintptr_t> seen,markers;
        while(!stack.empty()&&seen.size()<30000){
            auto p=stack.back();stack.pop_back();if(!p||!seen.insert(p).second)continue;
            if(read<uint32_t>(p)!=3)throw std::runtime_error("scene hierarchy changed");
            if(joker_model_name(node_name(p)))markers.insert(p);
            if(p!=hierarchy)stack.push_back(read<uintptr_t>(p+0xe0));stack.push_back(read<uintptr_t>(p+0xd8));
        }
        if(!stack.empty()){eventRoot=fallback;return eventRoot;}
        eventMarkers=std::move(markers);eventDiscoveryTime=now;
    }

    std::vector<ActorCandidate> actors;std::vector<uintptr_t> actorMarkers;std::vector<ActorEvidence> evidence;
    Vec3 cameraEye{};bool haveCameraEye=false;
    try{cameraEye=position(rigid_inverse(read<Matrix>(primary()+0x20)));haveCameraEye=finite(cameraEye);}catch(...){}
    for(auto marker:eventMarkers){
        try{

        if(read<uint32_t>(marker)!=3||!joker_model_name(node_name(marker))||!below(marker,hierarchy))continue;
        auto candidate=read<uintptr_t>(marker+8);
        for(unsigned depth=0;candidate&&candidate!=hierarchy&&depth<8;++depth){
            if(actor_visible(candidate)){
                bool bound=false;try{bound=bind(candidate,false);}catch(...){skeleton.clear();}
                if(bound){
                    size_t rootDepth{};auto node=candidate;
                    while(node&&node!=animationMeshes.front().hierarchy&&rootDepth<32){node=read<uintptr_t>(node+8);++rootDepth;}
                    auto owner=animationMeshes.back().parent;bool animated=false;
                    for(const auto& mesh:animationMeshes)animated=animated||recently_animated(mesh.ptr,now);
                    auto eye=(position(skeleton[leftIndex].world)+position(skeleton[rightIndex].world))*.5f;auto distance=eye-cameraEye;
                    bool targeted=false;if(target){try{targeted=below(candidate,target)||below(target,owner);}catch(...){}}
                    actors.push_back({owner,candidate,animationMeshes.size()-1,rootDepth});actorMarkers.push_back(marker);
                    evidence.push_back({animated,targeted,owner==bodyOwner.load(),haveCameraEye?dot(distance,distance):std::numeric_limits<float>::infinity()});break;
                }
            }
            candidate=read<uintptr_t>(candidate+8);
        }
        }catch(...){skeleton.clear();}
    }

    skeleton.clear();
    auto chosen=select_scene_actor(actors,evidence);if(!chosen){eventRoot=fallback;eventMarker=fallbackMarker;return eventRoot;}
    std::set<uintptr_t> owners;for(const auto& actor:actors)owners.insert(actor.actor);
    sceneActorChoices=owners.size();if(owners.size()>1)++multiActorSelections;
    selectedActorAnimated=evidence[*chosen].animated;selectedActorTargeted=evidence[*chosen].cameraTarget;
    eventRoot=actors[*chosen].root;eventMarker=actorMarkers[*chosen];
    if(eventRoot!=fallback)log("SCENE Joker acquired root=%p scene=%p",reinterpret_cast<void*>(eventRoot),reinterpret_cast<void*>(scene));return eventRoot;
}
void prepare_scene_pose(){
    std::scoped_lock lock(sceneMutex);
    try{
        if(!requested||suspended||battleCameraSuppressed||!view_active()){sceneReason=!requested?"toggled off":suspended?"loader suspended":battleCameraSuppressed?"native battle camera selected":"game unfocused without active headset";tracking=false;evaluatedTime=0;disable_scene_look();invalidate();return;}
        auto scene=read<uintptr_t>(base+0x252e3b0);
        auto source=scene?read<uintptr_t>(scene+0x10):0;
        auto hierarchy=scene?read<uintptr_t>(scene+0x50):0;
        if(!source||!hierarchy){sceneReason="scene camera/hierarchy unavailable";tracking=false;evaluatedTime=0;disable_scene_look();invalidate();return;}
        const auto epoch=sceneEpoch.load(),now=GetTickCount64();

        if(preparedEpoch==epoch&&preparedScene==scene&&preparedCamera==source&&preparedHierarchy==hierarchy&&now-preparedTime<camera_freshness_ms()&&snapshot().active&&actor_visible(playerRoot))return;
        preparedEpoch=epoch;preparedScene=scene;preparedCamera=source;preparedHierarchy=hierarchy;preparedTime=now;
        bool controls=tracking&&moveSequence!=consumedMove&&now-moveTime<camera_freshness_ms();
        if(controls)controls=actor_visible(playerRoot)&&eligible(playerWork,cameraContext,playerRoot);
        if(controls){consumedMove=moveSequence;publish_root(playerRoot,playerWork,true);}
        else{
            tracking=false;evaluatedTime=0;
            auto root=find_scene_actor();if(root)publish_root(root,0,false);else {sceneReason="visible Joker anchors unavailable";disable_scene_look();invalidate();}
        }
        ++sceneFrames;
    }catch(const std::exception& e){
        sceneReason="scene pose rejected";
        if(lastSceneError!=e.what()){log("SCENE pose suspended: %s",e.what());lastSceneError=e.what();}
        tracking=false;evaluatedTime=0;eventRoot=0;skeleton.clear();disable_scene_look();invalidate();
    }
}
void coordinator(){
    ++sceneEpoch;

    try{
        auto task=reinterpret_cast<uintptr_t(*)()>(base+0x7c83d0)();
        if(task&&read<uintptr_t>(task+0x30)!=base+0x7c8390)throw std::runtime_error("battle task callback changed");
        battleActive=task!=0;
        battleCameraSuppressed=native_battle_camera(battleActive,firstPersonBattleEnabled);
    }catch(...){battleCameraSuppressed=!firstPersonBattleEnabled.load();}
    {std::scoped_lock lock(sceneMutex);
    if(battleCameraSuppressed){tracking=false;evaluatedTime=0;disable_scene_look();invalidate();}

    if(!tracking||GetTickCount64()-moveTime>=camera_freshness_ms())evaluatedTime=0;
    }
    originalCoordinator();
    try{publish_avatar_command();}catch(...){std::scoped_lock lock(avatarMutex);avatarCommand.active=false;}

    std::scoped_lock lock(sceneMutex);
    try{
        if(sceneLookEnabled&&requested&&!suspended&&!battleCameraSuppressed&&view_active()&&!tracking&&
           !animationMeshes.empty()&&read<uintptr_t>(base+0x252e3b0)==eventScene&&
           actor_visible(playerRoot))update_scene_look(true);
    }catch(const std::exception& e){
        sceneReason="scene input handoff unavailable";disable_scene_look();
        if(lastSceneError!=e.what()){log("SCENE input handoff: %s",e.what());lastSceneError=e.what();}
    }
}

struct CameraPatch {
    uintptr_t source{};Matrix view{},projectionBefore{};std::array<float,4> inputs{};uintptr_t parent{};float roll{};uint32_t flags{};
    Matrix appliedView{},appliedProjection{};
    CameraPatch(uintptr_t s,const Published& p):source(s){
        if(!writable(s,0x1d0)||read<uint32_t>(s)!=5)throw std::runtime_error("camera ownership invalid");
        view=read<Matrix>(s+0x20);projectionBefore=read<Matrix>(s+0x60);inputs=read<std::array<float,4>>(s+0x1a0);parent=read<uintptr_t>(s+8);roll=read<float>(s+0x1b0);flags=read<uint32_t>(s+0x1b4);
        const auto lens=fp::first_person_projection(projectionBefore,inputs,config());
        appliedView=p.view;appliedProjection=lens.matrix;
        const auto replacement=lens.inputs;
        try{write(s+8,uintptr_t{});write(s+0x1b0,0.f);write(s+0x20,appliedView);write(s+0x60,appliedProjection);write(s+0x1a0,replacement);write(s+0x1b4,flags&~1u);}
        catch(...){restore();throw;}
    }
    void restore()noexcept{

        uint32_t kind{};
        if(!writable(source,0x1d0)||!copy(&kind,reinterpret_cast<void*>(source),4)||kind!=5)return;
        if(!copy(reinterpret_cast<void*>(source+8),&parent,8)||!copy(reinterpret_cast<void*>(source+0x20),view.data(),64)||!copy(reinterpret_cast<void*>(source+0x60),projectionBefore.data(),64)||!copy(reinterpret_cast<void*>(source+0x1a0),inputs.data(),16)||!copy(reinterpret_cast<void*>(source+0x1b0),&roll,4)||!copy(reinterpret_cast<void*>(source+0x1b4),&flags,4))return;
        Matrix restored{};uintptr_t restoredParent{};
        if(copy(&restored,reinterpret_cast<void*>(source+0x20),64)&&copy(&restoredParent,reinterpret_cast<void*>(source+8),8)&&restored==view&&restoredParent==parent)++restoreVerified;
    }
    ~CameraPatch()noexcept{restore();}
};
struct BuildCall{BuildCall* previous{};uintptr_t source{};uint32_t index{};std::optional<CameraPatch> patch;};
thread_local BuildCall* currentBuild{};
void builder(void* source,uint32_t index,uint32_t flags){BuildCall call{currentBuild,reinterpret_cast<uintptr_t>(source),index,{}};currentBuild=&call;originalBuilder(source,index,flags);call.patch.reset();currentBuild=call.previous;}
struct VisibilityCall{VisibilityCall* previous{};uintptr_t source{},output{};std::optional<CameraPatch> patch;};
thread_local VisibilityCall* currentVisibility{};
uintptr_t visibility(void* node,void* output){
    try{if(reinterpret_cast<uintptr_t>(node)==read<uintptr_t>(base+0x252e3b0))prepare_scene_pose();}catch(...){invalidate();}
    auto p=snapshot();if(!p.active)return originalVisibility(node,output);
    VisibilityCall call{currentVisibility,0,reinterpret_cast<uintptr_t>(output),{}};
    try{auto primaryNode=read<uintptr_t>(base+0x252e3b0);if(primaryNode!=reinterpret_cast<uintptr_t>(node)||read<uintptr_t>(primaryNode+0x10)!=p.source)return originalVisibility(node,output);call.source=p.source;call.patch.emplace(p.source,p);}catch(...){return originalVisibility(node,output);}
    currentVisibility=&call;auto result=originalVisibility(node,output);call.patch.reset();currentVisibility=call.previous;++visibilityCalls;return result;
}

std::string sha256(const wchar_t* path){
    BCRYPT_ALG_HANDLE alg{};BCRYPT_HASH_HANDLE hash{};std::array<unsigned char,65536> b{};std::array<unsigned char,32> digest{};
    if(BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)return {};
    if(BCryptCreateHash(alg,&hash,nullptr,0,nullptr,0,0)<0){BCryptCloseAlgorithmProvider(alg,0);return {};}
    FILE* f{};_wfopen_s(&f,path,L"rb");bool ok=f!=nullptr;
    if(f){for(;;){auto n=fread(b.data(),1,b.size(),f);if(n&&BCryptHashData(hash,b.data(),ULONG(n),0)<0){ok=false;break;}if(n<b.size()){ok=ok&&!ferror(f);break;}}fclose(f);}
    ok=ok&&BCryptFinishHash(hash,digest.data(),ULONG(digest.size()),0)>=0;BCryptDestroyHash(hash);BCryptCloseAlgorithmProvider(alg,0);if(!ok)return {};
    std::string s;constexpr char hex[]="0123456789abcdef";for(auto v:digest){s+=hex[v>>4];s+=hex[v&15];}return s;
}
void status(){
    auto p=snapshot();std::ofstream f(folder/L"P5R_FP.status.tmp",std::ios::trunc);
    auto vec=[&](Vec3 v){f<<'['<<v.x<<','<<v.y<<','<<v.z<<']';};
    const auto hudStats=battle_hud::stats();
    f<<"{\"enemy_indicator_ready\":"<<(hudStats.ready?"true":"false")<<",\"enemy_indicator_projections\":"<<hudStats.projected<<",\"enemy_indicator_draws\":"<<hudStats.dispatched<<",";
    f<<"\"avatar_neck_writes\":"<<avatarNeckWrites<<",\"avatar_head_writes\":"<<avatarHeadWrites<<",\"avatar_pose_frames\":"<<avatarPoseFrames<<",\"avatar_tracking_sequence\":"<<avatarPoseSequence<<",\"avatar_rotation_degrees\":"<<avatarRotationDegrees<<",\"scene_actor_choices\":"<<sceneActorChoices<<",\"multi_actor_selections\":"<<multiActorSelections<<",\"selected_actor_animated\":"<<(selectedActorAnimated?"true":"false")<<",\"selected_actor_targeted\":"<<(selectedActorTargeted?"true":"false")<<",\"battle_active\":"<<(battleActive?"true":"false")<<",\"native_battle_camera\":"<<(battleCameraSuppressed?"true":"false")<<",\"first_person_in_battles\":"<<(firstPersonBattleEnabled?"true":"false")<<",\"other_body_fade_overrides\":"<<otherBodyFadeOverrides<<",\"last_other_body_root\":"<<lastOtherBodyRoot<<",\"last_other_fade_state\":"<<lastOtherFadeState<<",\"body_fade_calls\":"<<bodyFadeCalls<<",\"body_fade_overrides\":"<<bodyFadeOverrides<<",\"body_fade_input\":"<<bodyFadeInput<<",\"body_fade_output\":"<<bodyFadeOutput<<",\"saved_eye_forward\":"<<savedEyeForward<<",\"ini_save_pending\":"<<(eyeForward.load()!=savedEyeForward.load()?"true":"false")<<",\"ini_save_failures\":"<<iniSaveFailures<<",\"scene_rig_invalidations\":"<<sceneRigInvalidations<<",\"scene_rig_rebuilds\":"<<sceneRigRebuilds<<",\"scene_rig_retries\":"<<sceneRigRetries<<",\"scene_look_mismatch_frames\":"<<sceneLookMismatchFrames<<",\"scene_look_max_error\":"<<sceneLookMaxError<<",\"scene_reason\":\""<<sceneReason.load()<<"\",\"scene_pose_applications\":"<<scenePoseApplications<<",\"scene_look_steps\":"<<sceneLookSteps<<",\"desired_scene_yaw\":"<<desiredSceneYaw<<",\"desired_scene_pitch\":"<<desiredScenePitch<<",\"animation_waits\":"<<animationWaits<<",\"animation_retries\":"<<animationRetries<<",\"animation_timeouts\":"<<animationTimeouts<<",\"scene_epochs\":"<<sceneEpoch<<",\"scene_frames\":"<<sceneFrames<<",\"eye_forward\":"<<eyeForward<<',';
    f<<"\"startup_phase\":\""<<startupPhase.load()<<"\",\"startup_allocation_retries\":"<<startupAllocationRetries<<",\"startup_error\":\"";
    for(unsigned char c:startupError){if(c=='"'||c=='\\')f<<'\\';if(c>=32)f<<c;else f<<' ';}
    f<<"\",\"version\":\"0.1.27-vr7\",\"cover_rejected_handoffs\":"<<FPCoverRejectedHandoffs<<",\"pid\":"<<GetCurrentProcessId()<<",\"ready\":"<<(ready?"true":"false")<<",\"requested\":"<<(requested?"true":"false")<<",\"active\":"<<(p.active?"true":"false")<<",\"sequence\":"<<p.sequence<<",\"yaw\":"<<p.yaw<<",\"pitch\":"<<p.pitch<<",\"eye\":";vec(p.eye);f<<",\"camera\":";vec(p.camera);
    f<<",\"camera_calls\":"<<cameraCalls<<",\"packet_verified\":"<<packetVerified<<",\"restores\":"<<restoreVerified<<",\"visibility_calls\":"<<visibilityCalls<<",\"movement_basis_calls\":"<<movementBasisCalls<<",\"posed_frames\":"<<posedFrames<<",\"root_evaluations\":"<<rootEvaluations<<",\"neck_evaluations\":"<<neckEvaluations<<",\"head_evaluations\":"<<headEvaluations<<",\"mouse_ready\":"<<(mouse_input::ready()?"true":"false")<<",\"mouse_events\":"<<mouse_input::events()<<",\"animated_frames\":"<<animatedFrames<<",\"camera_mode\":\""<<(p.active?(animatedView?(sceneLookEnabled?"free_look":"animated"):"controlled"):"regular")<<"\"}\n";f.close();
    MoveFileExW((folder/L"P5R_FP.status.tmp").c_str(),(folder/L"P5R_FP.status.json").c_str(),MOVEFILE_REPLACE_EXISTING);
}
bool initialize(){
    wchar_t file[32768]{};GetModuleFileNameW(self,file,32768);folder=std::filesystem::path(file).parent_path();
    vrHost=nullptr;inputHost=p5rvr::input_interop::find();getAvatarTracking=nullptr;startupError.clear();startupPhase="initializing";status();
    std::wstring mutexName=L"Local\\P5R_FP_0_1_24_"+std::to_wstring(GetCurrentProcessId());instanceMutex=CreateMutexW(nullptr,FALSE,mutexName.c_str());if(!instanceMutex||GetLastError()==ERROR_ALREADY_EXISTS)throw std::runtime_error("Duplicate first-person instance refused");
    GetModuleFileNameW(nullptr,file,32768);if(_wcsicmp(std::filesystem::path(file).filename().c_str(),L"P5R.exe")||sha256(file)!=profile::sha256)throw std::runtime_error("Unsupported executable; no hooks installed");
    base=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    auto deadline=GetTickCount64()+30000;while(GetTickCount64()<deadline){if(read<std::array<unsigned char,7>>(base+0x17b1b0)==std::array<unsigned char,7>{0x48,0x8d,0x1d,0xf9,0x31,0x3b,0x02})break;Sleep(50);}
    if(read<std::array<unsigned char,7>>(base+0x17b1b0)!=std::array<unsigned char,7>{0x48,0x8d,0x1d,0xf9,0x31,0x3b,0x02})throw std::runtime_error("Loaded game image did not become ready");
    if(GetModuleHandleW(L"p5r-freecam.dll"))throw std::runtime_error("Conflicting freecam loaded; first person inactive");
    GetModuleFileNameW(nullptr,file,32768);
    auto vrIni=std::filesystem::path(file).parent_path()/L"P5R-VR"/L"mod"/L"P5R_VR.ini";
    wchar_t vrEnabled[16]{};GetPrivateProfileStringW(L"VR",L"Enabled",L"false",vrEnabled,16,vrIni.c_str());
    const bool awaitVr=std::filesystem::exists(vrIni)&&(!_wcsicmp(vrEnabled,L"true")||!wcscmp(vrEnabled,L"1"));
    if(awaitVr&&!GetModuleHandleW(L"P5R_VR.dll")){auto until=GetTickCount64()+90000;while(!GetModuleHandleW(L"P5R_VR.dll")&&GetTickCount64()<until)Sleep(50);}
    bool loadedVrEnabled=awaitVr;
    if(auto vrModule=GetModuleHandleW(L"P5R_VR.dll")){GetModuleFileNameW(vrModule,file,32768);auto activeIni=std::filesystem::path(file).parent_path()/L"P5R_VR.ini";GetPrivateProfileStringW(L"VR",L"Enabled",L"false",vrEnabled,16,activeIni.c_str());loadedVrEnabled=!_wcsicmp(vrEnabled,L"true")||!wcscmp(vrEnabled,L"1");}
    if(loadedVrEnabled){
        const auto until=GetTickCount64()+90000;
        do{vrHost=p5rvr::camera_interop::find();if(vrHost&&vrHost->ready.load(std::memory_order_acquire)==7)break;Sleep(50);}while(GetTickCount64()<until);
        if(!vrHost||vrHost->ready.load()!=7)throw std::runtime_error("VR cooperative camera host unavailable; update both compatibility components");
        if(!vrHost->coordinator||!vrHost->builder||!vrHost->visibility||vrHost->client.load())throw std::runtime_error("VR camera host callbacks unavailable or client already occupied");
        getAvatarTracking=reinterpret_cast<p5rvr::camera_interop::GetAvatarTracking>(GetProcAddress(GetModuleHandleW(L"P5R_CameraDriver9.dll"),"P5RCameraGetAvatarTracking"));
        if(!getAvatarTracking)throw std::runtime_error("VR avatar tracking provider unavailable; update paired VR camera driver");
    }

    configurationPath=folder.parent_path()/L"P5R_VR.ini";
    if(auto core=GetModuleHandleW(L"P5R_VR.dll")){wchar_t hostFile[32768]{};if(!GetModuleFileNameW(core,hostFile,32768))throw std::runtime_error("Cannot locate VR configuration");configurationPath=std::filesystem::path(hostFile).parent_path()/L"P5R_VR.ini";}
    std::ifstream ini(configurationPath,std::ios::binary);if(!ini)throw std::runtime_error("P5R_VR.ini missing beside VR host");std::ostringstream text;text<<ini.rdbuf();settingsStorage.store(std::make_shared<const Settings>(parse_vr_ini(text.str())),std::memory_order_release);
    inputHost=p5rvr::input_interop::find();
    struct Hook{uintptr_t rva;void* detour;void** original;};
    FPCoverHandoffContinue=reinterpret_cast<void*>(base+0x116954f);
    const Hook hooks[]={
        {0x1169548,reinterpret_cast<void*>(&FPCoverHandoffBridge),&FPOriginalCoverHandoff},
        {0x1130720,reinterpret_cast<void*>(&move),reinterpret_cast<void**>(&originalMove)},
        {0x17b160,reinterpret_cast<void*>(&coordinator),reinterpret_cast<void**>(&originalCoordinator)},
        {0x110a800,reinterpret_cast<void*>(&inverse),reinterpret_cast<void**>(&originalInverse)},
        {0x1ed120,reinterpret_cast<void*>(&pad),reinterpret_cast<void**>(&originalPad)},
        {0x1b1c30,reinterpret_cast<void*>(&builder),reinterpret_cast<void**>(&originalBuilder)},
        {0x1b1cc3,reinterpret_cast<void*>(&FPBeforeBridge),&FPOriginalBefore},
        {0x1b250d,reinterpret_cast<void*>(&FPAfterBridge),&FPOriginalAfter},
        {0x15567b0,reinterpret_cast<void*>(&visibility),reinterpret_cast<void**>(&originalVisibility)},
        {0x191c40,reinterpret_cast<void*>(&evaluate),reinterpret_cast<void**>(&originalEvaluate)},
        {0x204d19,reinterpret_cast<void*>(&FPScenePoseBridge),&FPOriginalScenePose},
        {0x11ba450,reinterpret_cast<void*>(&distance_fade),reinterpret_cast<void**>(&originalDistanceFade)},
        {0x112213f,reinterpret_cast<void*>(&FPWalkBridge),&FPOriginalWalk},
        {0x155706d,reinterpret_cast<void*>(&FPVisibilityRestoreBridge),&FPOriginalVisibilityRestore}};
    const auto shared=[&](uintptr_t rva){return (vrHost&&p5rvr::camera_interop::shared_site(rva))||(inputHost&&rva==0x1ed120);};
    const auto validate=[&]{for(const auto& signature:profile::sites){if(shared(signature.rva))continue;if(read<std::array<unsigned char,16>>(base+signature.rva)!=signature.bytes){log("Loaded code mismatch at RVA=%llx; no hooks installed",signature.rva);throw std::runtime_error("Loaded first-person hook code mismatch");}}};
    std::vector<StartupHook> nativeHooks;for(const auto& h:hooks)if(!shared(h.rva))nativeHooks.push_back({reinterpret_cast<void*>(base+h.rva),h.detour,h.original});
    HookStartup transaction;
    const auto allocationDeadline=GetTickCount64()+30000;
    if(!transaction.prepare(nativeHooks,validate,[&]{
        if(GetTickCount64()>=allocationDeadline)return false;
        if(startupAllocationRetries++==0)log("Hook allocation pending; retrying for up to 30 seconds with no hooks enabled");
        startupPhase="waiting_for_hook_memory";status();Sleep(200);return true;
    })){log("Hook creation failed RVA=%llx reason=%s",reinterpret_cast<uintptr_t>(transaction.failedTarget)-base,MH_StatusToString(transaction.failure));throw std::runtime_error(std::string("Hook creation: ")+MH_StatusToString(transaction.failure));}
    startupPhase="activating";
    eyeForward=config().eyeForward;savedEyeForward=config().eyeForward;firstPersonBattleEnabled=config().firstPersonInBattles;
    HMODULE pinned{};if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&initialize),&pinned))throw std::runtime_error("Module pin failed");
    if(!transaction.activate())throw std::runtime_error(std::string("Hook activation: ")+MH_StatusToString(transaction.failure));
    if(inputHost){p5rvr::input_interop::Observe expected{};if(!inputHost->observer.compare_exchange_strong(expected,&observe_pad,std::memory_order_release))throw std::runtime_error("Shared controller observer already occupied");log("INPUT_INTEROP ready native_hook_owner=VR_HOST controllers=GAMEPAD_AND_OPENXR");}
    if(vrHost){
        originalCoordinator=vrHost->coordinator;originalBuilder=vrHost->builder;originalVisibility=vrHost->visibility;
        vrClient.coordinator=&coordinator;vrClient.builder=&builder;vrClient.before=&FPBefore;vrClient.after=&FPAfterTracked;vrClient.visibility=&visibility;vrClient.restoreVisibility=&FPVisibilityRestore;
        const p5rvr::camera_interop::Client* expected{};
        if(!vrHost->client.compare_exchange_strong(expected,&vrClient,std::memory_order_release))throw std::runtime_error("VR camera client already occupied");
        log("VR_INTEROP ready base=FIRST_PERSON tracking=HMD_STEREO native_hook_owners=VR");
    }
    log("BATTLE_INDICATOR installation=%s",battle_hud::install(base,&battle_indicator_camera)?"OK":"FAILED");
    transaction.commit();requested=config().enabledAtStartup;ready=true;startupPhase="ready";log("READY version=0.1.27-vr7 hooks=cooperative ToggleKey=%u startup=%u",config().toggleKey,unsigned(config().enabledAtStartup));return true;
}
void poll_toggle(bool down,bool& held){
    if(down&&!held&&focused()&&!suspended){requested=!requested.load();log("TOGGLE requested=%u",unsigned(requested.load()));}
    held=down;
}
DWORD WINAPI worker(void*){
    try{initialize();}catch(const std::exception& e){
        if(inputHost){p5rvr::input_interop::Observe expected=&observe_pad;inputHost->observer.compare_exchange_strong(expected,nullptr,std::memory_order_acq_rel);}
        startupError=e.what();startupPhase="failed";ready=false;requested=false;log("INITIALIZATION failed: %s",e.what());
        const auto cleanup=MH_Uninitialize();
        const bool clean=cleanup==MH_OK||cleanup==MH_ERROR_NOT_INITIALIZED;
        if(!clean){startupPhase="failed_restart_required";log("INITIALIZATION rollback failed: %s; module remains pinned",MH_StatusToString(cleanup));}
        if(clean&&instanceMutex){CloseHandle(instanceMutex);instanceMutex=nullptr;}
        try{status();}catch(...){}
        if(clean)launched=false;return 1;
    }
    bool held=(GetAsyncKeyState(int(config().toggleKey))&0x8000)!=0;ULONGLONG lastStatus{},nextIniSave{};std::string iniSaveError;
    RepeatKey forwardRepeat,backwardRepeat;
    bool resetHeld=(GetAsyncKeyState(int(config().cameraResetKey))&0x8000)!=0;
    using SettingsRevision=uint64_t(WINAPI*)();
    const auto host=GetModuleHandleW(L"P5R_VR.dll");
    const auto revision=host?reinterpret_cast<SettingsRevision>(GetProcAddress(host,"P5RVrSettingsRevision")):nullptr;
    uint64_t seenRevision{};
    while(true){
        if(revision){const auto current=revision();if(current&&current!=seenRevision){
            try{
                std::ifstream input(configurationPath,std::ios::binary);if(!input)throw std::runtime_error("Cannot reload P5R_VR.ini");
                std::ostringstream bytes;bytes<<input.rdbuf();if(input.bad())throw std::runtime_error("Cannot read P5R_VR.ini");
                auto next=std::make_shared<const Settings>(parse_vr_ini(bytes.str()));
                settingsStorage.store(next,std::memory_order_release);
                eyeForward=next->eyeForward;savedEyeForward=next->eyeForward;firstPersonBattleEnabled=next->firstPersonInBattles;
                held=(GetAsyncKeyState(int(next->toggleKey))&0x8000)!=0;resetHeld=(GetAsyncKeyState(int(next->cameraResetKey))&0x8000)!=0;
                forwardRepeat=RepeatKey{};backwardRepeat=RepeatKey{};
                if(!next->mouseLook)mouse_input::update(false,false);
                seenRevision=current;log("SETTINGS_APPLIED revision=%llu source=NATIVE_GRAPHICS_OK startup_default=CURRENT_TOGGLE_PRESERVED",current);
            }catch(const std::exception& e){seenRevision=current;log("SETTINGS_RELOAD rejected=%s previous=RETAINED",e.what());}
        }}
        if(config().mouseLook){auto mouseState=snapshot();mouse_input::update(mouseState.active&&!release_look()&&(!animatedView||sceneInput),config().captureMouse);}
        bool down=(GetAsyncKeyState(int(config().toggleKey))&0x8000)!=0;
        poll_toggle(down,held);
        const bool enabled=snapshot().active;
        const bool forwardDown=(GetAsyncKeyState(int(config().cameraForwardKey))&0x8000)!=0;
        const bool backwardDown=(GetAsyncKeyState(int(config().cameraBackwardKey))&0x8000)!=0;
        const bool adjustEnabled=enabled&&!(forwardDown&&backwardDown);
        const auto now=GetTickCount64();
        const bool forwardStep=forwardRepeat.poll(forwardDown,adjustEnabled,now);
        const bool backwardStep=backwardRepeat.poll(backwardDown,adjustEnabled,now);
        const bool resetDown=(GetAsyncKeyState(int(config().cameraResetKey))&0x8000)!=0;
        const auto old=eyeForward.load();auto next=old;
        if(enabled&&resetDown&&!resetHeld)next=config().eyeForward;
        else if(forwardStep!=backwardStep)next=adjust_eye_forward(old,forwardStep?1:-1,config());
        resetHeld=resetDown;
        if(next!=old){eyeForward=next;log("CAMERA distance=%g (INI EyeForward=%g)",double(next),double(config().eyeForward));}
        if(eyeForward.load()!=savedEyeForward.load()&&now>=nextIniSave){
            const auto value=eyeForward.load();
            try{save_eye_forward(configurationPath,value,true);savedEyeForward=value;nextIniSave=0;iniSaveError.clear();log("SAVED FirstPerson.Camera.EyeForward=%g",double(value));}
            catch(const std::exception& e){++iniSaveFailures;nextIniSave=now+1000;if(iniSaveError!=e.what()){log("INI SAVE pending: %s",e.what());iniSaveError=e.what();}}
        }
        auto until=probeUntil.load();if(until&&GetTickCount64()>=until){probeUntil=0;requested=probeWasRequested;log("Bounded look probe finished; toggle restored");}
        if(GetTickCount64()-lastStatus>=250){status();lastStatus=GetTickCount64();}Sleep(8);
    }
}
DWORD start(){if(launched.exchange(true))return ready?ERROR_SUCCESS:ERROR_IO_PENDING;HANDLE h=CreateThread(nullptr,0,worker,nullptr,0,nullptr);if(h){CloseHandle(h);return ERROR_SUCCESS;}const auto error=GetLastError();launched=false;startupPhase="thread_creation_failed";return error;}
}
extern "C" void FPBefore(void* source,uint64_t index)noexcept{
    auto* c=currentBuild;if(!c||c->source!=reinterpret_cast<uintptr_t>(source)||c->index!=index||index>1)return;
    try{if(primary()!=c->source)return;prepare_scene_pose();auto p=snapshot();if(!p.active||p.source!=c->source)return;c->patch.emplace(c->source,p);++cameraCalls;}catch(...){invalidate();}
}
extern "C" void FPAfter(void* source,uint64_t index)noexcept{
    auto* c=currentBuild;if(!c||!c->patch||c->source!=reinterpret_cast<uintptr_t>(source)||c->index!=index)return;

    try{auto slot=read<uint32_t>(base+0x2530ea4);if(slot>=2)throw std::runtime_error("packet slot");auto packet=read<uintptr_t>(base+0x252ef18+(size_t(slot)*2+index)*8);if(read<Matrix>(packet+0x40)!=c->patch->appliedView||read<Matrix>(packet+0xc0)!=c->patch->appliedProjection)throw std::runtime_error("camera packet mismatch");++packetVerified;}catch(...){invalidate();log("Camera packet verification pending; retaining toggle preference");}c->patch.reset();
}
extern "C" void FPAfterTracked(void* source,uint64_t index,bool tracked,bool valid)noexcept{
    if(!tracked){FPAfter(source,index);return;}
    auto* c=currentBuild;if(!c||!c->patch||c->source!=reinterpret_cast<uintptr_t>(source)||c->index!=index)return;
    try{

        if(!valid||read<Matrix>(c->source+0x20)!=c->patch->appliedView||read<Matrix>(c->source+0x60)!=c->patch->appliedProjection)throw std::runtime_error("tracked packet/base restoration mismatch");
        ++packetVerified;
    }catch(...){invalidate();log("VR camera handoff pending; retaining toggle preference");}
    c->patch.reset();
}
extern "C" void FPVisibilityRestore(void* output,void* source)noexcept{auto* c=currentVisibility;if(c&&c->source==reinterpret_cast<uintptr_t>(source)&&c->output==reinterpret_cast<uintptr_t>(output))c->patch.reset();}
extern "C" void FPScenePose(void* mesh)noexcept{apply_scene_look(reinterpret_cast<uintptr_t>(mesh));apply_avatar_headset(reinterpret_cast<uintptr_t>(mesh));}
extern "C" void FPWalkBasis(void* work,uint64_t)noexcept{
    if(!movementScope||!requested||battleCameraSuppressed)return;
    try{

        const auto address=reinterpret_cast<uintptr_t>(work);
        if(address!=movementOwner.work||!same_field_control(movementOwner,current_field_owner(address)))return;
        write(address+0x34d0,right(movementLook.yaw));write(address+0x34e0,forward(movementLook.yaw));++movementBasisCalls;
    }catch(...){invalidate();}
}
extern "C" __declspec(dllexport) void ReloadedStart(){start();}
extern "C" __declspec(dllexport) DWORD WINAPI P5RFPStart(void*){return start();}
extern "C" __declspec(dllexport) DWORD WINAPI P5RFPStartupState(void*){return ready?ERROR_SUCCESS:!strcmp(startupPhase.load(),"failed")||!strcmp(startupPhase.load(),"failed_restart_required")?ERROR_DLL_INIT_FAILED:launched?ERROR_IO_PENDING:ERROR_NOT_READY;}
extern "C" __declspec(dllexport) DWORD WINAPI P5RFPOff(void*){requested=false;probeUntil=0;return 0;}
extern "C" __declspec(dllexport) DWORD WINAPI P5RFPProbe(void*){if(!ready||!focused()||probeUntil)return ERROR_NOT_READY;probeWasRequested=requested;requested=true;probeUntil=GetTickCount64()+3000;return 0;}
extern "C" __declspec(dllexport) bool ReloadedCanUnload(){return false;}
extern "C" __declspec(dllexport) bool ReloadedCanSuspend(){return true;}
extern "C" __declspec(dllexport) void ReloadedSuspend(){suspended=true;invalidate();}
extern "C" __declspec(dllexport) void ReloadedResume(){suspended=false;}
BOOL WINAPI DllMain(HINSTANCE module,DWORD reason,LPVOID){if(reason==DLL_PROCESS_ATTACH)self=module;return TRUE;}

extern "C" __declspec(dllexport) DWORD WINAPI P5RFPGetBattleHudDraw(fp::battle_hud::DrawAnchor* out){
    fp::battle_hud::DrawAnchor header;if(!out||!copy(&header,out,sizeof(header))||header.size!=sizeof(header)||header.abi!=1)return ERROR_INVALID_PARAMETER;
    fp::battle_hud::DrawAnchor value;if(!fp::battle_hud::draw_anchor(value))return ERROR_NOT_READY;
    return copy(out,&value,sizeof(value))?ERROR_SUCCESS:ERROR_INVALID_PARAMETER;
}
