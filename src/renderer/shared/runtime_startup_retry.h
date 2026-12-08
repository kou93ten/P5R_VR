#pragma once
namespace p5rvr {

inline bool startup_binding_retryable(unsigned result){return result==4||result==6||result==7||result==13||result==22;}
template<class Start,class Refresh,class Delay>
unsigned start_after_late_overlay(Start start,Refresh refresh,Delay delay){
    for(unsigned attempt=0;;++attempt){
        const auto result=start();if(!result||attempt>=7||!startup_binding_retryable(result))return result;
        delay();if(!refresh())return result;
    }
}
}
