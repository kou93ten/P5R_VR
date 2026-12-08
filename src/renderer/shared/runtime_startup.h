#pragma once
#include <windows.h>
#include <d3d11.h>
#include <cstdint>

namespace p5rvr {

struct RuntimeSite {uint32_t slot{};void* address{};};
struct RuntimeStartupBindings {
    uint32_t size{sizeof(RuntimeStartupBindings)},abi{1};
    ID3D11Device* device{};ID3D11DeviceContext* context{};DWORD owner{};
    void *finish{},*begin{},*end{},*presentEnd{},*presentBegin{},*facts{},*contextId{},*background{},*builder{};
    uint32_t count{};RuntimeSite sites[32]{};
    void(*message)(const char*){};
};
bool runtime_startup_context(RuntimeStartupBindings&);
void runtime_startup_sites(RuntimeStartupBindings&);
using StartRuntime=DWORD(WINAPI*)(const RuntimeStartupBindings*);

enum class AutoStartState {Disabled,Waiting,Running,Failed};
class RuntimeAutoStart {
    AutoStartState state_;
public:
    explicit RuntimeAutoStart(bool enabled):state_(enabled?AutoStartState::Waiting:AutoStartState::Disabled){}
    AutoStartState state()const{return state_;}
    template<class Start>DWORD pump(bool ready,Start start){
        if(state_!=AutoStartState::Waiting||!ready)return ERROR_NOT_READY;
        const DWORD result=start();
        if(result==ERROR_SUCCESS)state_=AutoStartState::Running;
        else if(result!=ERROR_NOT_READY)state_=AutoStartState::Failed;
        return result;
    }
};
}
