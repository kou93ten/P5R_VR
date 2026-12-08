#pragma once
#include <cstdint>
#include <iterator>
#include <optional>
#include <set>
namespace p5rvr {

class ReferenceSpaceChanges {
    std::set<int64_t> pending_;
    std::optional<int64_t> applied_;
    uint64_t generation_{};
public:
    void queue(int64_t time){if(!applied_||time>*applied_)pending_.insert(time);}
    bool apply(int64_t predictedTime){
        auto end=pending_.upper_bound(predictedTime);if(end==pending_.begin())return false;
        applied_=*std::prev(end);generation_+=uint64_t(std::distance(pending_.begin(),end));pending_.erase(pending_.begin(),end);return true;
    }
    bool crosses(int64_t current,int64_t future)const{auto next=pending_.upper_bound(current);return next!=pending_.end()&&*next<=future;}
    uint64_t generation()const{return generation_;}
};
}
