#pragma once
#include <vector>
#include <unordered_set>
#include <unordered_map>
#include <algorithm>
namespace p5rvr {
struct ReplayAccess {
    std::vector<const void*> reads,writes;
    bool eye{},known{};
};

inline std::vector<bool> contributing_replay(const std::vector<ReplayAccess>& operations,const std::vector<const void*>& outputs){
    std::unordered_set<const void*> needed(outputs.begin(),outputs.end());std::vector<bool> result(operations.size(),false);
    for(size_t i=operations.size();i-->0;){const auto& op=operations[i];if(std::any_of(op.writes.begin(),op.writes.end(),[&](const void* resource){return needed.contains(resource);})){result[i]=true;needed.insert(op.reads.begin(),op.reads.end());}}
    return result;
}

inline std::vector<bool> partition_replay(const std::vector<ReplayAccess>& operations,const std::vector<const void*>& eyeInputs){
    std::vector<bool> result(operations.size(),true);
    if(std::any_of(operations.begin(),operations.end(),[](const auto& op){return !op.known;}))return result;
    std::fill(result.begin(),result.end(),false);
    std::unordered_set<const void*> sensitive(eyeInputs.begin(),eyeInputs.end());
    std::unordered_map<const void*,size_t> firstRead;firstRead.reserve(operations.size());
    bool changed=true;
    while(changed){
        changed=false;
        for(size_t i=0;i<operations.size();++i){const auto& op=operations[i];
            const auto touches=[&](const auto& values){return std::any_of(values.begin(),values.end(),[&](const void* value){return sensitive.contains(value);});};
            if(op.eye||touches(op.reads)||touches(op.writes)){
                if(!result[i]){result[i]=true;changed=true;for(auto resource:op.reads){auto [found,inserted]=firstRead.try_emplace(resource,i);if(!inserted)found->second=std::min(found->second,i);}}
                for(auto resource:op.writes)changed|=sensitive.insert(resource).second;
            }
        }
        for(size_t i=0;i<operations.size();++i)for(auto resource:operations[i].writes)
            if(auto read=firstRead.find(resource);read!=firstRead.end()&&read->second<i)changed|=sensitive.insert(resource).second;
    }
    return result;
}

struct NativeReusePlan {std::vector<bool> shared;std::vector<const void*> copies;};
inline NativeReusePlan native_reuse_plan(const std::vector<ReplayAccess>& operations,const std::vector<bool>& eye,const std::vector<const void*>& candidates){
    NativeReusePlan result;result.shared.resize(operations.size());
    if(eye.size()!=operations.size()||std::any_of(operations.begin(),operations.end(),[](const auto& op){return !op.known;})){
        for(size_t i=0;i<operations.size();++i)result.shared[i]=i>=eye.size()||!eye[i];return result;
    }
    std::unordered_set<const void*> eligible(candidates.begin(),candidates.end()),written;
    for(size_t i=0;i<operations.size();++i)for(auto output:operations[i].writes){written.insert(output);if(eye[i])eligible.erase(output);}
    for(auto it=eligible.begin();it!=eligible.end();)if(!written.contains(*it))it=eligible.erase(it);else ++it;
    for(;;){
        std::unordered_set<const void*> needed,borrowed;
        std::fill(result.shared.begin(),result.shared.end(),false);

        auto need=[&](const void* input){if(eligible.contains(input))borrowed.insert(input);else needed.insert(input);};
        for(size_t i=0;i<operations.size();++i)if(eye[i])for(auto input:operations[i].reads)need(input);
        for(size_t i=operations.size();i-->0;)if(!eye[i]){
            const auto& op=operations[i];
            if(std::any_of(op.writes.begin(),op.writes.end(),[&](auto output){return needed.contains(output);})){result.shared[i]=true;for(auto output:op.writes)needed.erase(output);for(auto input:op.reads)need(input);}
        }
        bool changed=false;for(size_t i=0;i<operations.size();++i)if(result.shared[i])for(auto output:operations[i].writes)changed|=eligible.erase(output)!=0;
        if(!changed){result.copies.assign(borrowed.begin(),borrowed.end());return result;}
    }
}

}
