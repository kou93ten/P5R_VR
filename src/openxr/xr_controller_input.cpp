#define XR_NO_PROTOTYPES
#include "src/openxr/xr_controller_input.h"
#include <vector>
#include <string>
#include <cstring>
#include <stdexcept>
namespace p5rvr {
namespace {
void check_input(XrResult r,const char* what){if(XR_FAILED(r))throw std::runtime_error(std::string(what)+" XrResult="+std::to_string(r));}
#define INPUT_API(M) M(StringToPath) M(PathToString) M(CreateActionSet) M(DestroyActionSet) M(CreateAction) M(SuggestInteractionProfileBindings) M(AttachSessionActionSets) M(SyncActions) M(GetActionStateBoolean) M(GetActionStateFloat) M(GetActionStateVector2f) M(GetCurrentInteractionProfile) M(ApplyHapticFeedback) M(StopHapticFeedback)
}
struct XrControllerInput::State {
    XrInstance instance{};XrSession session{};XrActionSet set{};std::array<XrPath,2> hands{};
    enum Actions {Stick,Trigger,Grip,Lower,Upper,Click,Haptic,Pad,PadClick,Count};std::array<XrAction,Count> actions{};
#define MEMBER(n) PFN_xr##n n{};
    INPUT_API(MEMBER)
#undef MEMBER
    controllers::Publish publish{};controllers::GetRumble rumble{};controllers::Report reporter{};uint64_t reportAt{};uint32_t reportedFocus{UINT32_MAX};int32_t reportedResult{INT32_MAX};controllers::Settings settings;controllers::Mapper mapper;
    Status info;bool dirty{true},wasFocused{};uint64_t hapticAt{};std::array<float,2> haptics{};
    void report(bool force=false)noexcept{const auto now=GetTickCount64();if(reporter&&(force||info.focused!=reportedFocus||info.result!=reportedResult||now-reportAt>=1000)){reporter(&info);reportAt=now;reportedFocus=info.focused;reportedResult=info.result;}}
    XrPath path(const char* text){XrPath p{};check_input(StringToPath(instance,text,&p),text);return p;}
    bool boolean(Actions a,unsigned hand,bool& active){XrActionStateGetInfo get{XR_TYPE_ACTION_STATE_GET_INFO};get.action=actions[a];get.subactionPath=hands[hand];XrActionStateBoolean out{XR_TYPE_ACTION_STATE_BOOLEAN};auto r=GetActionStateBoolean(session,&get,&out);check_input(r,"Controller boolean");active|=out.isActive!=0;return out.isActive&&out.currentState;}
    float scalar(Actions a,unsigned hand,bool& active){XrActionStateGetInfo get{XR_TYPE_ACTION_STATE_GET_INFO};get.action=actions[a];get.subactionPath=hands[hand];XrActionStateFloat out{XR_TYPE_ACTION_STATE_FLOAT};check_input(GetActionStateFloat(session,&get,&out),"Controller scalar");active|=out.isActive!=0;return out.isActive&&std::isfinite(out.currentState)?std::clamp(out.currentState,0.f,1.f):0;}
    XrVector2f vector(Actions a,unsigned hand,bool& active){XrActionStateGetInfo get{XR_TYPE_ACTION_STATE_GET_INFO};get.action=actions[a];get.subactionPath=hands[hand];XrActionStateVector2f out{XR_TYPE_ACTION_STATE_VECTOR2F};check_input(GetActionStateVector2f(session,&get,&out),"Controller vector");active|=out.isActive!=0;return out.isActive?out.currentState:XrVector2f{};}
    void profiles(){if(!dirty)return;dirty=false;bool changed=false;for(unsigned h=0;h<2;++h){const std::string old=info.profiles[h];XrInteractionProfileState p{XR_TYPE_INTERACTION_PROFILE_STATE};if(XR_SUCCEEDED(GetCurrentInteractionProfile(session,hands[h],&p))&&p.interactionProfile){uint32_t n{};if(XR_FAILED(PathToString(instance,p.interactionProfile,128,&n,info.profiles[h])))info.profiles[h][0]=0;}else info.profiles[h][0]=0;changed|=old!=info.profiles[h];}if(changed)mapper.reset();}
    void suggest(const char* profile,bool index=false,bool windows=false,bool digitalGrip=false){
        std::vector<XrActionSuggestedBinding> bindings;
        auto bind=[&](Actions a,unsigned h,const char* component){std::string p=h?"/user/hand/right/input/":"/user/hand/left/input/";p+=component;bindings.push_back({actions[a],path(p.c_str())});};
        for(unsigned h=0;h<2;++h){bind(Stick,h,"thumbstick");bind(Click,h,"thumbstick/click");bind(Trigger,h,"trigger/value");bind(Grip,h,index?"squeeze/force":digitalGrip?"squeeze/click":"squeeze/value");
            if(windows){bind(Pad,h,"trackpad");bind(PadClick,h,"trackpad/click");}
            else {bind(Lower,h,(h||index)?"a/click":"x/click");bind(Upper,h,(h||index)?"b/click":"y/click");}
            bindings.push_back({actions[Haptic],path(h?"/user/hand/right/output/haptic":"/user/hand/left/output/haptic")});
        }
        XrInteractionProfileSuggestedBinding suggestion{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};suggestion.interactionProfile=path(profile);suggestion.countSuggestedBindings=uint32_t(bindings.size());suggestion.suggestedBindings=bindings.data();
        const auto result=SuggestInteractionProfileBindings(instance,&suggestion);

        if(XR_FAILED(result)&&result!=XR_ERROR_PATH_UNSUPPORTED&&result!=XR_ERROR_PATH_INVALID&&result!=XR_ERROR_FEATURE_UNSUPPORTED)check_input(result,"Controller suggested bindings");
    }
};
XrControllerInput::XrControllerInput():state_(std::make_unique<State>()){}
XrControllerInput::~XrControllerInput(){release();auto& s=*state_;if(s.set&&s.DestroyActionSet)s.DestroyActionSet(s.set);}
void XrControllerInput::initialize(XrInstance instance,XrSession session,PFN_xrGetInstanceProcAddr get,const controllers::Settings& settings,controllers::Publish publish,controllers::GetRumble rumble,controllers::Report reporter){
    auto& s=*state_;s.instance=instance;s.session=session;s.settings=settings;s.mapper=controllers::Mapper(settings);s.publish=publish;s.rumble=rumble;s.reporter=reporter;
#define LOAD(n) check_input(get(instance,"xr" #n,reinterpret_cast<PFN_xrVoidFunction*>(&s.n)),"xr" #n);if(!s.n)throw std::runtime_error("Missing controller API xr" #n);
    INPUT_API(LOAD)
#undef LOAD
    for(unsigned h=0;h<2;++h)s.hands[h]=s.path(h?"/user/hand/right":"/user/hand/left");
    XrActionSetCreateInfo set{XR_TYPE_ACTION_SET_CREATE_INFO};strcpy_s(set.actionSetName,"p5r_gamepad");strcpy_s(set.localizedActionSetName,"P5R Xbox Controller");check_input(s.CreateActionSet(instance,&set,&s.set),"Create controller action set");
    constexpr const char* names[]{"stick","trigger","grip","lower_button","upper_button","stick_click","rumble","trackpad","trackpad_click"};
    for(unsigned a=0;a<State::Count;++a){XrActionCreateInfo action{XR_TYPE_ACTION_CREATE_INFO};strcpy_s(action.actionName,names[a]);strcpy_s(action.localizedActionName,names[a]);action.countSubactionPaths=2;action.subactionPaths=s.hands.data();action.actionType=(a==State::Stick||a==State::Pad)?XR_ACTION_TYPE_VECTOR2F_INPUT:(a==State::Trigger||a==State::Grip)?XR_ACTION_TYPE_FLOAT_INPUT:a==State::Haptic?XR_ACTION_TYPE_VIBRATION_OUTPUT:XR_ACTION_TYPE_BOOLEAN_INPUT;check_input(s.CreateAction(s.set,&action,&s.actions[a]),"Create controller action");}
    s.suggest("/interaction_profiles/oculus/touch_controller");
    s.suggest("/interaction_profiles/valve/index_controller",true);
    s.suggest("/interaction_profiles/microsoft/motion_controller",false,true,true);

    s.suggest("/interaction_profiles/htc/vive_cosmos_controller",false,false,true);
    s.suggest("/interaction_profiles/htc/vive_focus3_controller");
    s.suggest("/interaction_profiles/bytedance/pico_neo3_controller");
    s.suggest("/interaction_profiles/bytedance/pico4_controller");
    s.suggest("/interaction_profiles/meta/touch_controller_plus");
    s.suggest("/interaction_profiles/facebook/touch_controller_pro");
    s.suggest("/interaction_profiles/hp/mixed_reality_controller");
    s.suggest("/interaction_profiles/samsung/odyssey_controller",false,true,true);
    XrSessionActionSetsAttachInfo attach{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};attach.countActionSets=1;attach.actionSets=&s.set;check_input(s.AttachSessionActionSets(session,&attach),"Attach controller actions");s.info.ready=true;s.report(true);
}
void XrControllerInput::release()noexcept{auto& s=*state_;if(s.wasFocused&&s.StopHapticFeedback)for(unsigned h=0;h<2;++h){XrHapticActionInfo action{XR_TYPE_HAPTIC_ACTION_INFO};action.action=s.actions[State::Haptic];action.subactionPath=s.hands[h];s.StopHapticFeedback(s.session,&action);}s.wasFocused=false;s.info.focused=0;s.haptics={};s.mapper.reset();if(s.publish){controllers::Sample empty;s.publish(&empty);}s.report();}
void XrControllerInput::profile_changed()noexcept{state_->dirty=true;}
void XrControllerInput::configure(const controllers::Settings& settings){release();state_->settings=settings;state_->mapper=controllers::Mapper(settings);}
XrControllerInput::Status XrControllerInput::status()const{return state_->info;}
void XrControllerInput::poll(bool focused)noexcept{
    auto& s=*state_;if(!s.info.ready||!focused||!s.settings.enabled){release();return;}
    try{
        XrActiveActionSet active{s.set,XR_NULL_PATH};XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};sync.countActiveActionSets=1;sync.activeActionSets=&active;
        const auto r=s.SyncActions(s.session,&sync);s.info.result=r;if(r==XR_SESSION_NOT_FOCUSED||XR_FAILED(r)){release();return;}
        s.wasFocused=true;s.info.focused=1;s.profiles();controllers::Raw raw;
        for(unsigned h=0;h<2;++h){auto& hand=raw.hand[h];bool available=false;const auto stick=s.vector(State::Stick,h,available);hand.x=stick.x;hand.y=stick.y;hand.trigger=s.scalar(State::Trigger,h,available);hand.grip=s.scalar(State::Grip,h,available);hand.lower=s.boolean(State::Lower,h,available);hand.upper=s.boolean(State::Upper,h,available);hand.click=s.boolean(State::Click,h,available);
            if(strstr(s.info.profiles[h],"microsoft/motion_controller")||strstr(s.info.profiles[h],"samsung/odyssey_controller")){const auto pad=s.vector(State::Pad,h,available);if(s.boolean(State::PadClick,h,available)){hand.lower=pad.y<=0;hand.upper=pad.y>0;}}
            hand.active=available;
        }
        const auto now=GetTickCount64();const auto sample=s.mapper.update(raw,now);if(s.publish)s.publish(&sample);++s.info.samples;s.report();
        if(s.settings.rumble&&s.rumble&&now-s.hapticAt>=50){controllers::Rumble vibration;if(s.rumble(&vibration)==0){const float amplitudes[]{vibration.left,vibration.right};for(unsigned h=0;h<2;++h){const auto amplitude=std::isfinite(amplitudes[h])?std::clamp(amplitudes[h],0.f,1.f):0;XrHapticActionInfo action{XR_TYPE_HAPTIC_ACTION_INFO};action.action=s.actions[State::Haptic];action.subactionPath=s.hands[h];if(amplitude>0&&raw.hand[h].active){XrHapticVibration pulse{XR_TYPE_HAPTIC_VIBRATION};pulse.amplitude=amplitude;pulse.frequency=XR_FREQUENCY_UNSPECIFIED;pulse.duration=100000000;s.ApplyHapticFeedback(s.session,&action,reinterpret_cast<XrHapticBaseHeader*>(&pulse));}else if(s.haptics[h]>0)s.StopHapticFeedback(s.session,&action);s.haptics[h]=amplitude;}}s.hapticAt=now;}
    }catch(...){s.info.result=XR_ERROR_RUNTIME_FAILURE;release();}
}
}
