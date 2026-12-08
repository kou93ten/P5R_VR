#include "src/input/controller_input.h"
namespace p5rvr::controllers {
Sample Mapper::update(const Raw& raw,uint64_t now){
    Sample out;out.activity=activity_;uint32_t bits{};std::array<std::array<float,2>,2> sticks{};
    for(unsigned hand=0;hand<2;++hand){const auto& h=raw.hand[hand];const uint32_t mask=hand?((1u<<2)|(1u<<3)|(1u<<5)|(1u<<7)|(1u<<9)):((1u<<0)|(1u<<1)|(1u<<4)|(1u<<6)|(1u<<8));
        if(!h.active){present_[hand]=axesArmed_[hand]=false;armed_&=~mask;continue;}
        out.connected=1;const unsigned lo=hand?2:0,click=hand?5:4,grip=hand?7:6,trigger=hand?9:8;
        if(h.lower)bits|=1u<<lo;if(h.upper)bits|=1u<<(lo+1);if(h.click)bits|=1u<<click;
        if(latch(h.grip,previous_&(1u<<grip),settings_.gripPress,settings_.gripRelease))bits|=1u<<grip;
        if(latch(h.trigger,previous_&(1u<<trigger),.15f,.1f))bits|=1u<<trigger;
        const float x=finite_axis(h.x),y=finite_axis(h.y),length=std::hypot(x,y);
        if(!present_[hand]){armed_&=~mask;present_[hand]=true;axesArmed_[hand]=length<=settings_.stickDeadzone;}
        armed_|=mask&~bits;
        if(length<=settings_.stickDeadzone)axesArmed_[hand]=true;
        if(axesArmed_[hand]&&length>settings_.stickDeadzone){const float scale=std::min(1.f,(length-settings_.stickDeadzone)/(1-settings_.stickDeadzone))/length;sticks[hand]={x*scale,y*scale};}
    }
    if(!out.connected){reset();out.activity=activity_;return out;}
    bits&=armed_;blocked_&=bits;
    const auto rising=bits&~previous_;
    const bool axisActivity=std::hypot(sticks[0][0],sticks[0][1])>=settings_.activityThreshold||std::hypot(sticks[1][0],sticks[1][1])>=settings_.activityThreshold;
    if(rising||(axisActivity&&!previousAxisActivity_))++activity_;previousAxisActivity_=axisActivity;
    const uint32_t modBit=1u<<uint32_t(settings_.modifier);const bool modifier=(bits&modBit)!=0;
    uint32_t changedBindings{};for(size_t c=0;c<controlCount;++c)if(settings_.normal[c]!=settings_.modified[c])changedBindings|=1u<<c;
    if(modifier&&!modifierDown_){pressedAt_=now;modifierUsed_=false;blocked_|=previous_&changedBindings&~modBit;}
    auto output=[&](Output action,float value=1){if(action==LT)out.pad.bLeftTrigger=BYTE(std::lround(std::clamp(value,0.f,1.f)*255));else if(action==RT)out.pad.bRightTrigger=BYTE(std::lround(std::clamp(value,0.f,1.f)*255));else out.pad.wButtons|=WORD(action);};
    const auto mc=settings_.modifier;const unsigned modifierHand=(mc==Control::LeftLower||mc==Control::LeftUpper||mc==Control::LeftClick||mc==Control::LeftGrip||mc==Control::LeftTrigger)?0:1;
    const bool tap=!modifier&&modifierDown_&&!modifierUsed_&&now>=pressedAt_&&now-pressedAt_<=settings_.tapMaxMs&&raw.hand[modifierHand].active;
    if(!modifier&&modifierDown_){blocked_|=bits&changedBindings;leftBlocked_=std::hypot(sticks[0][0],sticks[0][1])>settings_.dpadRelease;dpad_=0;}
    if(modifier){
        if(bits&~modBit)modifierUsed_=true;
        const auto x=sticks[0][0],y=sticks[0][1];
        auto direction=[&](WORD bit,float v){if(latch(v,(dpad_&bit)!=0,settings_.dpadPress,settings_.dpadRelease))dpad_|=bit;else dpad_&=~bit;};
        direction(Up,y);direction(Down,-y);direction(Left,-x);direction(Right,x);
        out.pad.wButtons|=dpad_;if(dpad_)modifierUsed_=true;
    }
    for(size_t c=0;c<controlCount;++c){const auto bit=1u<<c;if(c==size_t(settings_.modifier)||!(bits&bit)||(blocked_&bit))continue;
        auto action=modifier?settings_.modified[c]:settings_.normal[c];
        if(modifier&&action!=None)modifierUsed_=true;
        float value=1;if(!modifier&&(c==size_t(Control::LeftTrigger)||c==size_t(Control::RightTrigger)))value=raw.hand[c==size_t(Control::LeftTrigger)?0:1].trigger;
        output(action,value);
    }
    if(tap){output(settings_.tap);if(settings_.tap!=None)++activity_;}
    if(std::hypot(sticks[0][0],sticks[0][1])<=settings_.dpadRelease)leftBlocked_=false;
    if(modifier||leftBlocked_)sticks[0]={};if(settings_.swapSticks)std::swap(sticks[0],sticks[1]);
    out.pad.sThumbLX=axis(sticks[0][0]);out.pad.sThumbLY=axis(sticks[0][1]);out.pad.sThumbRX=axis(sticks[1][0]);out.pad.sThumbRY=axis(sticks[1][1]);
    modifierDown_=modifier;previous_=bits;out.activity=activity_;return out;
}
Arbiter::Result Arbiter::poll(bool connected,const XINPUT_GAMEPAD& physical,uint64_t now){
    const bool available=settings_.enabled&&vrConnected_&&now>=vrAt_&&now-vrAt_<=settings_.timeoutMs;
    if(!available){pendingButtons_=0;pendingLT_=pendingRT_=0;}
    const bool axes=connected&&active_axes(physical,settings_.activityThreshold);
    const bool physicalEvent=connected&&((physical.wButtons&~previousPhysical_.wButtons)||(physical.bLeftTrigger>30&&previousPhysical_.bLeftTrigger<=30)||(physical.bRightTrigger>30&&previousPhysical_.bRightTrigger<=30)||(axes&&!physicalAxes_));
    const bool vrEvent=available&&vrActivity_!=seenActivity_;seenActivity_=vrActivity_;
    if(vrEvent)lastVrActivityAt_=now;
    Source wanted=selected_;
    if(!settings_.enabled||settings_.source==Source::Gamepad)wanted=Source::Gamepad;
    else if(settings_.source==Source::VR)wanted=available?Source::VR:Source::Gamepad;
    else if(selected_==Source::VR&&!available)wanted=Source::Gamepad;
    else if(vrEvent)wanted=Source::VR;

    else if(physicalEvent&&(selected_!=Source::VR||now-lastVrActivityAt_>=settings_.switchGuardMs))wanted=Source::Gamepad;
    else if(!connected&&available)wanted=Source::VR;
    blockedPhysical_&=physical.wButtons;blockedVR_&=latestVR_.wButtons;
    blockedPhysicalTriggers_&=BYTE((physical.bLeftTrigger>30?1:0)|(physical.bRightTrigger>30?2:0));
    blockedVRTriggers_&=BYTE((latestVR_.bLeftTrigger>30?1:0)|(latestVR_.bRightTrigger>30?2:0));
    if(wanted!=selected_){
        selected_=wanted;++switches_;handoff_=true;
        if(wanted==Source::Gamepad){blockedPhysical_=previousPhysical_.wButtons&physical.wButtons;blockedPhysicalTriggers_=BYTE((physical.bLeftTrigger>30&&previousPhysical_.bLeftTrigger>30?1:0)|(physical.bRightTrigger>30&&previousPhysical_.bRightTrigger>30?2:0));pendingPhysical_=physical;pendingPhysical_.wButtons&=~blockedPhysical_;}
        else {blockedVR_=latestVR_.wButtons&~pendingButtons_;blockedVRTriggers_=BYTE((latestVR_.bLeftTrigger>30&&!pendingLT_?1:0)|(latestVR_.bRightTrigger>30&&!pendingRT_?2:0));}
    }
    previousPhysical_=connected?physical:XINPUT_GAMEPAD{};physicalAxes_=axes;
    Result out;out.source=selected_;out.connected=connected||available;
    if(handoff_){handoff_=false;out.passthrough=false;return out;}
    if(selected_==Source::Gamepad){out.pad=physical;out.connected=connected;out.pad.wButtons=(out.pad.wButtons|pendingPhysical_.wButtons)&~blockedPhysical_;out.pad.bLeftTrigger=blockedPhysicalTriggers_&1?0:std::max(out.pad.bLeftTrigger,pendingPhysical_.bLeftTrigger);out.pad.bRightTrigger=blockedPhysicalTriggers_&2?0:std::max(out.pad.bRightTrigger,pendingPhysical_.bRightTrigger);out.passthrough=blockedPhysical_==0&&same(out.pad,physical);pendingPhysical_={};pendingButtons_=0;pendingLT_=pendingRT_=0;return out;}
    out.passthrough=false;out.connected=available;
    if(available){out.pad=latestVR_;out.pad.wButtons=(out.pad.wButtons|pendingButtons_)&~blockedVR_;out.pad.bLeftTrigger=blockedVRTriggers_&1?0:std::max(out.pad.bLeftTrigger,pendingLT_);out.pad.bRightTrigger=blockedVRTriggers_&2?0:std::max(out.pad.bRightTrigger,pendingRT_);pendingButtons_=0;pendingLT_=pendingRT_=0;}
    return out;
}
}
