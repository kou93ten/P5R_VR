#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <tuple>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

namespace fp {
constexpr float pi=3.14159265358979323846f;
constexpr float radians(float degrees){return degrees*pi/180.f;}
struct Vec3 {float x{},y{},z{};};
inline Vec3 operator+(Vec3 a,Vec3 b){return {a.x+b.x,a.y+b.y,a.z+b.z};}
inline Vec3 operator-(Vec3 a,Vec3 b){return {a.x-b.x,a.y-b.y,a.z-b.z};}
inline Vec3 operator*(Vec3 a,float b){return {a.x*b,a.y*b,a.z*b};}
inline float dot(Vec3 a,Vec3 b){return a.x*b.x+a.y*b.y+a.z*b.z;}
inline Vec3 cross(Vec3 a,Vec3 b){return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
inline bool finite(Vec3 a){return std::isfinite(a.x)&&std::isfinite(a.y)&&std::isfinite(a.z);}
inline Vec3 normalized(Vec3 a){float n=std::sqrt(dot(a,a));if(!std::isfinite(n)||n<1e-6f)throw std::runtime_error("degenerate direction");return a*(1.f/n);}

using Matrix=std::array<float,16>;
inline Matrix identity(){Matrix m{};m[0]=m[5]=m[10]=m[15]=1;return m;}
inline Vec3 position(const Matrix& a){return {a[12],a[13],a[14]};}
inline Matrix multiply(const Matrix& a,const Matrix& b){Matrix m{};for(int c=0;c<4;++c)for(int r=0;r<4;++r)for(int k=0;k<4;++k)m[c*4+r]+=a[k*4+r]*b[c*4+k];return m;}
inline Matrix translation(Vec3 p){auto m=identity();m[12]=p.x;m[13]=p.y;m[14]=p.z;return m;}
inline bool affine(const Matrix& m){for(float v:m)if(!std::isfinite(v))return false;return std::abs(m[3])<1e-4f&&std::abs(m[7])<1e-4f&&std::abs(m[11])<1e-4f&&std::abs(m[15]-1)<1e-4f;}
inline bool usable_transform(const Matrix& m){if(!affine(m))return false;for(int c=0;c<3;++c){float n{};for(int r=0;r<3;++r)n+=m[c*4+r]*m[c*4+r];if(n<.25f||n>4.f)return false;}return true;}
using AnchorMatrices=std::array<Matrix,5>;
inline bool anchor_indices_valid(size_t count,size_t neck,size_t head,size_t left,size_t right){
    return count&&neck<count&&head<count&&left<count&&right<count;
}
struct FieldControlIdentity {uintptr_t work{},root{},context{},source{};bool operator==(const FieldControlIdentity&)const=default;};
inline bool same_field_control(const FieldControlIdentity& before,const FieldControlIdentity& after){
    return before.work&&before.root&&before.context&&before.source&&before==after;
}
inline bool usable_eye_anchors(const Matrix& neck,const Matrix& head,const Matrix& left,const Matrix& right){
    if(!usable_transform(neck)||!usable_transform(head)||!usable_transform(left)||!usable_transform(right))return false;
    const auto eye=(position(left)+position(right))*.5f;
    auto distance2=[](Vec3 a,Vec3 b){auto d=a-b;return dot(d,d);};
    const auto separation2=distance2(position(left),position(right));

    return separation2>=4&&separation2<=144&&distance2(eye,position(head))<=2500&&
        distance2(position(head),position(neck))<=6400&&distance2(eye,position(neck))<=10000;
}
inline bool completed_anchor_read(uint32_t beforeFlags,uint32_t afterFlags,const AnchorMatrices& first,const AnchorMatrices& second){
    if((beforeFlags|afterFlags)&5u||first!=second)return false;
    return std::all_of(first.begin(),first.end(),[](const auto& m){return usable_transform(m);});
}
struct ActorCandidate {uintptr_t actor{},root{};size_t attachmentDepth{},rootDepth{};};
struct RigTopology {uintptr_t node{},parent{},child{},sibling{};bool operator==(const RigTopology&)const=default;};
inline bool same_rig_topology(std::span<const RigTopology> expected,std::span<const RigTopology> current){
    return !expected.empty()&&expected.size()==current.size()&&std::equal(expected.begin(),expected.end(),current.begin());
}
inline std::optional<size_t> canonical_actor(std::span<const ActorCandidate> candidates){
    if(candidates.empty())return {};
    size_t best=0;
    for(size_t i=1;i<candidates.size();++i){
        if(candidates[i].actor!=candidates[best].actor)return {};
        const auto& a=candidates[i];const auto& b=candidates[best];
        if(a.attachmentDepth<b.attachmentDepth||(a.attachmentDepth==b.attachmentDepth&&(a.rootDepth<b.rootDepth||(a.rootDepth==b.rootDepth&&a.root<b.root))))best=i;
    }
    return best;
}
struct ActorEvidence {bool animated{},cameraTarget{},previous{};float cameraDistance2=std::numeric_limits<float>::infinity();};

inline bool reuse_scene_actor(bool present,uint64_t now,uint64_t reviewed,uintptr_t target,uintptr_t reviewedTarget){
    return present&&now>=reviewed&&now-reviewed<250&&target==reviewedTarget;
}
inline std::optional<size_t> select_scene_actor(std::span<const ActorCandidate> candidates,std::span<const ActorEvidence> evidence){
    if(candidates.empty()||candidates.size()!=evidence.size())return {};
    auto distance=[&](size_t i){auto d=evidence[i].cameraDistance2;return std::isfinite(d)&&d>=0?d:std::numeric_limits<float>::infinity();};
    using Score=std::tuple<bool,bool,bool,float>;
    std::optional<size_t> best;Score bestScore{};
    for(size_t i=0;i<candidates.size();++i){
        bool seen=false;for(size_t j=0;j<i;++j)seen=seen||candidates[j].actor==candidates[i].actor;
        if(seen)continue;
        size_t canonical=i;ActorEvidence group{};
        for(size_t j=i;j<candidates.size();++j)if(candidates[j].actor==candidates[i].actor){
            const auto& a=candidates[j];const auto& b=candidates[canonical];
            if(std::tuple{a.attachmentDepth,a.rootDepth,a.root}<std::tuple{b.attachmentDepth,b.rootDepth,b.root})canonical=j;
            group.animated=group.animated||evidence[j].animated;group.cameraTarget=group.cameraTarget||evidence[j].cameraTarget;group.previous=group.previous||evidence[j].previous;
        }
        Score score{group.animated,group.cameraTarget,group.previous,-distance(canonical)};
        if(!best||score>bestScore||(score==bestScore&&candidates[canonical].actor<candidates[*best].actor)){best=canonical;bestScore=score;}
    }
    return best;
}

inline Matrix axis_rotation(Vec3 axis,float angle){axis=normalized(axis);float s=std::sin(angle),c=std::cos(angle),t=1-c;float x=axis.x,y=axis.y,z=axis.z;return {t*x*x+c,t*x*y+s*z,t*x*z-s*y,0,t*x*y-s*z,t*y*y+c,t*y*z+s*x,0,t*x*z+s*y,t*y*z-s*x,t*z*z+c,0,0,0,0,1};}
inline Matrix around(Vec3 pivot,Vec3 axis,float angle){return multiply(multiply(translation(pivot),axis_rotation(axis,angle)),translation(pivot*-1));}
inline Vec3 forward(float yaw,float pitch=0){return {std::sin(yaw)*std::cos(pitch),std::sin(pitch),std::cos(yaw)*std::cos(pitch)};}
inline Vec3 right(float yaw){return {-std::cos(yaw),0,std::sin(yaw)};}
inline Matrix camera_world(Vec3 eye,float yaw,float pitch){auto f=forward(yaw,pitch),r=right(yaw),u=cross(r,f);return {r.x,r.y,r.z,0,u.x,u.y,u.z,0,-f.x,-f.y,-f.z,0,eye.x,eye.y,eye.z,1};}
inline Matrix rigid_inverse(const Matrix& m){if(!usable_transform(m))throw std::runtime_error("invalid rigid matrix");auto v=identity();for(int c=0;c<3;++c)for(int r=0;r<3;++r)v[c*4+r]=m[r*4+c];for(int r=0;r<3;++r)v[12+r]=-(v[r]*m[12]+v[4+r]*m[13]+v[8+r]*m[14]);return v;}
inline float vertical_fov(float horizontalDegrees,float aspect){if(!std::isfinite(horizontalDegrees)||horizontalDegrees<40||horizontalDegrees>120||!std::isfinite(aspect)||aspect<.25f||aspect>8)throw std::runtime_error("invalid horizontal field of view");return 2*std::atan(std::tan(radians(horizontalDegrees)*.5f)/aspect)*180/pi;}
inline Matrix projection(float fovDegrees,float aspect,float nearZ,float farZ){if(!std::isfinite(fovDegrees)||fovDegrees<5||fovDegrees>170||!std::isfinite(aspect)||aspect<.25f||aspect>8||!std::isfinite(nearZ)||!std::isfinite(farZ)||nearZ<=0||farZ<=nearZ)throw std::runtime_error("invalid camera projection");Matrix m{};m[5]=1/std::tan(radians(fovDegrees)*.5f);m[0]=m[5]/aspect;m[10]=(farZ+nearZ)/(nearZ-farZ);m[11]=-1;m[14]=2*nearZ*farZ/(nearZ-farZ);return m;}
struct Settings {
    unsigned toggleKey=0x75;
    unsigned cameraBackwardKey=0x76,cameraForwardKey=0x77,cameraResetKey=0x78;
    unsigned releaseLookKey=0xa4;
    bool enabledAtStartup=true,invertY=false;
    bool mouseLook=true,invertMouseY=false,captureMouse=false;
    bool freeLookInScenes=true,keepBodyVisible=true,firstPersonInBattles=true;
    float mouseSensitivity=.06f;
    float yawSpeed=150,pitchSpeed=100,deadzone=.18f,pitchUp=70,pitchDown=70;
    float horizontalFov=90,eyeForward=3,nearClip=1,neckShare=.35f;
    float cameraAdjustStep=.5f;
    bool preserveNativeDepth=true;
};
Settings parse_ini(std::string_view text);
struct CameraProjection {Matrix matrix;std::array<float,4> inputs;};
inline CameraProjection first_person_projection(const Matrix& native,const std::array<float,4>& inputs,const Settings& settings){
    if(!std::all_of(native.begin(),native.end(),[](float v){return std::isfinite(v);})||
       std::abs(native[11]+1)>.001f||std::abs(native[15])>.001f||
       !std::isfinite(inputs[0])||!std::isfinite(inputs[1])||inputs[0]<=0||inputs[1]<=inputs[0])
        throw std::runtime_error("unsupported camera projection");
    auto replacement=inputs;replacement[2]=vertical_fov(settings.horizontalFov,inputs[3]);
    replacement[0]=settings.preserveNativeDepth?inputs[0]:settings.nearClip;
    auto matrix=projection(replacement[2],replacement[3],replacement[0],replacement[1]);
    if(settings.preserveNativeDepth){

        auto lens=matrix;matrix=native;matrix[0]=lens[0];matrix[5]=lens[5];
    }
    return {matrix,replacement};
}
inline bool native_battle_camera(bool battleActive,bool firstPersonInBattles){return battleActive&&!firstPersonInBattles;}
std::string update_eye_forward_ini(std::string_view text,float value);
Settings parse_vr_ini(std::string_view text);
std::string update_vr_eye_forward_ini(std::string_view text,float value);
void save_eye_forward(const std::filesystem::path& path,float value,bool vrSettings=false);
inline float adjust_eye_forward(float current,int steps,const Settings& c){
    if(!std::isfinite(current))throw std::runtime_error("invalid camera distance");
    const auto next=current+float(steps)*c.cameraAdjustStep;
    return std::isfinite(next)?next:current;
}
template<class Native>auto without_proximity_fade(float& outerDistance,Native native){
    struct Restore {float& field;float original;~Restore(){field=original;}} restore{outerDistance,outerDistance};

    outerDistance=-1.f;
    return native();
}
struct RepeatKey {
    bool held{};uint64_t next{};
    bool poll(bool down,bool enabled,uint64_t now){
        if(!enabled){held=down;next=0;return false;}
        if(!down){held=false;next=0;return false;}
        if(!held){held=true;next=now+350;return true;}
        if(next&&now>=next){next=now+75;return true;}
        return false;
    }
};
struct Stick {float x{},y{};};

inline bool usable_frame_delta(float seconds){return std::isfinite(seconds)&&seconds>0&&seconds<=.25f;}
inline uint64_t game_update_freshness_ms(float nativeLimit){
    if(!std::isfinite(nativeLimit)||nativeLimit<1||nativeLimit>1000)return 100;
    return uint64_t(std::clamp(std::ceil(2000.0/nativeLimit+25.0),100.0,500.0));
}
inline Stick deadzone(Stick s,float d){float n=std::hypot(s.x,s.y);if(!std::isfinite(n)||n<=d)return {};const float k=(std::min(n,1.f)-d)/(1-d)/n;return {s.x*k,s.y*k};}
struct Look {
    float yaw{},pitch{};
    void step(Stick stick,float seconds,const Settings& c){
        if(!usable_frame_delta(seconds))return;
        auto s=deadzone(stick,c.deadzone);yaw=std::remainder(yaw-radians(c.yawSpeed)*s.x*seconds,2*pi);
        pitch=std::clamp(pitch+radians(c.pitchSpeed)*s.y*seconds*(c.invertY?-1.f:1.f),-radians(c.pitchDown),radians(c.pitchUp));
    }
    void mouse(float dx,float dy,const Settings& c){
        if(!c.mouseLook||!std::isfinite(dx)||!std::isfinite(dy))return;
        yaw=std::remainder(yaw-radians(c.mouseSensitivity)*dx,2*pi);
        pitch=std::clamp(pitch-radians(c.mouseSensitivity)*dy*(c.invertMouseY?-1.f:1.f),-radians(c.pitchDown),radians(c.pitchUp));
    }
};
struct RigBone {uintptr_t node{},parent{};std::string_view name;bool usable{true};};
struct SceneRigBones {uintptr_t neck{},head{},pivot{};};

inline std::optional<SceneRigBones> scene_rig_bones(std::span<const RigBone> nodes){
    auto find=[&](uintptr_t address)->const RigBone*{for(const auto& n:nodes)if(n.node==address)return &n;return nullptr;};
    auto below=[&](uintptr_t child,uintptr_t ancestor){
        for(size_t depth=0;child&&depth<nodes.size();++depth){if(child==ancestor)return true;auto n=find(child);if(!n)return false;child=n->parent;}return false;
    };
    std::optional<SceneRigBones> result;
    for(const auto& neck:nodes)if(neck.usable&&neck.name=="Bip01 Neck"){
        for(const auto& head:nodes)if(head.usable&&head.name=="Bip01 Head"&&below(head.node,neck.node)){
            if(result)return {};
            result=SceneRigBones{neck.node,head.node,neck.node};
        }
    }
    if(!result)return {};
    auto ancestor=find(result->neck);uintptr_t bip{};
    for(size_t depth=0;ancestor&&depth<nodes.size();++depth){
        if(ancestor->usable&&ancestor->name=="Bip01 Pelvis"){result->pivot=ancestor->node;return result;}
        if(!bip&&ancestor->usable&&ancestor->name=="Bip01")bip=ancestor->node;
        ancestor=find(ancestor->parent);
    }
    if(bip)result->pivot=bip;
    return result;
}
struct ScenePoseDeltas {Matrix body,neck,head;};
inline ScenePoseDeltas scene_pose_deltas(const Matrix& root,const Matrix& neck,const Matrix& head,const Look& desired,const Settings& c){
    if(!usable_transform(root)||!usable_transform(neck)||!usable_transform(head))throw std::runtime_error("invalid scene look rig");
    auto f=normalized(Vec3{head[4],head[5],head[6]});
    float nativeYaw=std::atan2(f.x,f.z),nativePitch=std::asin(std::clamp(f.y,-1.f,1.f));
    auto body=around(position(root),{0,1,0},std::remainder(desired.yaw-nativeYaw,2*pi));
    auto yawNeck=multiply(body,neck),yawHead=multiply(body,head);
    float pitch=std::clamp(desired.pitch,-radians(c.pitchDown),radians(c.pitchUp))-nativePitch;
    auto neckTurn=around(position(yawNeck),right(desired.yaw),pitch*c.neckShare);
    auto headTurn=around(position(multiply(neckTurn,yawHead)),right(desired.yaw),pitch*(1-c.neckShare));
    return {body,multiply(neckTurn,body),multiply(multiply(headTurn,neckTurn),body)};
}
enum class ViewMode {Regular,Controlled,Animated};

inline bool joker_model_name(std::string_view name){
    size_t at=0;
    while((at=name.find("c0001",at))!=std::string_view::npos){
        auto boundary=[](char c){return c=='_'||c=='.';};
        if((at==0||boundary(name[at-1]))&&(at+5==name.size()||boundary(name[at+5])))return true;
        ++at;
    }
    return false;
}
inline ViewMode view_mode(bool requested,bool visibleAnchors,bool controlsAvailable){return !requested||!visibleAnchors?ViewMode::Regular:controlsAvailable?ViewMode::Controlled:ViewMode::Animated;}
struct Pose {Matrix neckDelta,headDelta;Vec3 eye,camera;Matrix view;};
inline Pose pose(const Matrix& neck,const Matrix& head,Vec3 leftEye,Vec3 rightEye,const Look& look,const Settings& c){
    if(!usable_transform(neck)||!usable_transform(head)||!finite(leftEye)||!finite(rightEye))throw std::runtime_error("invalid skeleton pose");
    auto nr=around(position(neck),right(look.yaw),look.pitch*c.neckShare);
    auto movedHead=multiply(nr,head);auto hr=around(position(movedHead),right(look.yaw),look.pitch*(1-c.neckShare));
    auto total=multiply(hr,nr);auto eyeTransform=multiply(total,translation((leftEye+rightEye)*.5f));auto eye=position(eyeTransform);
    auto camera=eye+forward(look.yaw,look.pitch)*c.eyeForward;
    return {nr,total,eye,camera,rigid_inverse(camera_world(camera,look.yaw,look.pitch))};
}
}
