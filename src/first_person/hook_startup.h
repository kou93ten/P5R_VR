#pragma once
#include <windows.h>
#include "third_party/minhook/include/MinHook.h"
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace fp {
struct StartupHook {void* target;void* detour;void** original;};
struct HookApi {
    decltype(&MH_Initialize) initialize{MH_Initialize};
    decltype(&MH_Uninitialize) uninitialize{MH_Uninitialize};
    decltype(&MH_CreateHook) create{MH_CreateHook};
    decltype(&MH_RemoveHook) remove{MH_RemoveHook};
    decltype(&MH_QueueEnableHook) queue{MH_QueueEnableHook};
    decltype(&MH_ApplyQueued) apply{MH_ApplyQueued};
};

class HookStartup {
    HookApi api;
    bool owned{},committed{};
    std::vector<StartupHook> created;
public:
    MH_STATUS failure{MH_OK},cleanup{MH_OK};
    void* failedTarget{};
    explicit HookStartup(HookApi functions={}):api(functions){
        auto code=api.initialize();
        if(code!=MH_OK)throw std::runtime_error(std::string("MinHook initialization: ")+MH_StatusToString(code));
        owned=true;
    }
    HookStartup(const HookStartup&)=delete;
    ~HookStartup(){rollback();}
    bool rollback() noexcept {
        if(!owned||committed)return true;
        cleanup=api.uninitialize();
        if(cleanup!=MH_OK)return false;
        for(auto& h:created)*h.original=nullptr;
        created.clear();owned=false;return true;
    }
    template<class Validate,class Retry>
    bool prepare(std::span<const StartupHook> hooks,Validate validate,Retry retry){
        created.reserve(hooks.size());
        for(;;){
            validate();failure=MH_OK;failedTarget=nullptr;
            for(const auto& h:hooks){
                failure=api.create(h.target,h.detour,h.original);
                if(failure!=MH_OK){failedTarget=h.target;break;}
                created.push_back(h);
            }
            if(failure==MH_OK)return true;
            for(const auto& h:created){
                cleanup=api.remove(h.target);
                if(cleanup!=MH_OK)return false;
                *h.original=nullptr;
            }
            created.clear();
            if(failure!=MH_ERROR_MEMORY_ALLOC||!retry())return false;
        }
    }
    bool activate(){
        for(const auto& h:created){failure=api.queue(h.target);if(failure!=MH_OK){failedTarget=h.target;return false;}}
        failure=api.apply();return failure==MH_OK;
    }
    void commit() noexcept {committed=true;}
};
}
