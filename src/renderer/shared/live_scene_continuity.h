#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>

namespace p5rvr {

template<class Lock,class Action>void outside_scene_lock(Lock& lock,Action action){
    lock.unlock();
    try{action();}catch(...){lock.lock();throw;}
    lock.lock();
}

enum class SceneFailureKind {TransientSnapshot,SourceUnavailable};
class LiveSceneContinuity {
    std::atomic<uint64_t> retryAt_{};
    std::atomic<unsigned> transientFailures_{};
    std::atomic<bool> panel_{true};
    std::atomic<bool> stereoAvailable_{},holdStereo_{};
public:
    void reject(uint64_t now,SceneFailureKind kind=SceneFailureKind::TransientSnapshot){
        const bool usePanel=kind==SceneFailureKind::SourceUnavailable;

        if(usePanel)stereoAvailable_.store(false);
        const bool hold=!usePanel&&stereoAvailable_.load();holdStereo_.store(hold);
        if(!hold)panel_.store(true);

        const auto failures=usePanel?0u:transientFailures_.fetch_add(1);
        const uint64_t delay=usePanel?1000u:(failures>=4?250u:(16u<<failures));retryAt_.store(now+delay);
    }
    bool blocked()const{return retryAt_.load()!=0;}
    uint64_t retry_delay(uint64_t now)const{const auto retry=retryAt_.load();return retry>now?retry-now:0;}
    bool resume(uint64_t now,bool drained){
        const auto retry=retryAt_.load();
        if(!retry||!drained||now<retry)return false;
        retryAt_.store(0);return true;
    }
    void scene_ready(){if(!blocked()){transientFailures_.store(0);stereoAvailable_.store(true);holdStereo_.store(false);panel_.store(false);}}
    bool needs_panel(uint64_t now,uint64_t lastScene)const{
        if(holdStereo_.load())return false;

        (void)now;return blocked()||panel_.load()||!lastScene;
    }
    void reset(){retryAt_.store(0);transientFailures_.store(0);panel_.store(true);stereoAvailable_.store(false);holdStereo_.store(false);}
};
}
