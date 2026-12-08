#pragma once
#include "src/renderer/shared/replay_partition.h"
namespace p5rvr {

inline std::vector<bool> contributing_late_replay(const std::vector<ReplayAccess>& operations,
    const std::vector<bool>& fullWrites,const std::vector<const void*>& outputs){
    std::unordered_set<const void*> needed(outputs.begin(),outputs.end());
    std::vector<bool> visible(operations.size(),false);
    for(size_t i=operations.size();i-->0;){const auto& op=operations[i];
        if(!op.known||std::any_of(op.writes.begin(),op.writes.end(),[&](const void* p){return needed.contains(p);})){
            visible[i]=true;
            if(i<fullWrites.size()&&fullWrites[i])for(auto p:op.writes)needed.erase(p);
            needed.insert(op.reads.begin(),op.reads.end());
        }
    }
    return visible;
}

class LateReplayResources {
    std::unordered_set<const void*> unavailable_;
    bool unknownPrefix_{};
public:
    void sensitive(const void* resource){if(resource)unavailable_.insert(resource);}
    void replace(const void* resource){unavailable_.erase(resource);}
    bool available(const ReplayAccess& access)const{
        return !unknownPrefix_&&access.known&&std::none_of(access.reads.begin(),access.reads.end(),[&](const void* p){return unavailable_.contains(p);});
    }
    void prefix(const ReplayAccess& access){
        if(!access.known)unknownPrefix_=true;
        const bool dependent=access.eye||!available(access);
        for(auto p:access.writes)if(dependent)sensitive(p);else replace(p);
    }
    void late(const ReplayAccess& access,bool verified){
        for(auto p:access.writes)if(verified)replace(p);else sensitive(p);
    }
};
}
