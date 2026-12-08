#include "src/input/game_input.h"
#include "src/renderer/shared/input_interop.h"
#include "src/renderer/shared/diagnostics.h"
#include "third_party/minhook/include/MinHook.h"
#include <mutex>
#include <memory>
#include <cstring>
#include <fstream>
namespace p5rvr {
namespace {
input_interop::Host inputHost;controllers::Settings inputSettings;
std::mutex inputMutex;std::unique_ptr<controllers::Arbiter> arbiter;
using Pad=bool(WINAPI*)(unsigned,unsigned short*,unsigned*);Pad originalPad{};
using SetRumble=DWORD(WINAPI*)(DWORD,XINPUT_VIBRATION*);SetRumble originalRumble{};
std::atomic<uint64_t> polls{},vrPolls{};float rumbleLeft{},rumbleRight{};
controllers::Status controllerStatus;
bool WINAPI pad(unsigned slot,unsigned short* state,unsigned* error){
    const bool connected=originalPad(slot,state,error);
    if(slot!=0||!state)return connected;
    controllers::NativePad physical{};if(connected&&!safe_copy(physical.data(),state,sizeof(physical)))return connected;
    controllers::Arbiter::Result result;
    {std::lock_guard lock(inputMutex);result=arbiter->poll(connected,controllers::canonical(physical),GetTickCount64());if(result.source!=controllers::Source::VR)rumbleLeft=rumbleRight=0;}
    ++polls;
    if(!result.passthrough){auto replacement=controllers::native(result.pad);if(!safe_copy(state,replacement.data(),sizeof(replacement)))return connected;if(error){unsigned ok{};safe_copy(error,&ok,sizeof(ok));}if(result.source==controllers::Source::VR)++vrPolls;}
    if(result.connected)if(auto observer=inputHost.observer.load(std::memory_order_acquire))observer(slot,state);
    return result.connected;
}
DWORD WINAPI set_rumble(DWORD slot,XINPUT_VIBRATION* input){
    XINPUT_VIBRATION value{};if(slot!=0||!input||!safe_copy(&value,input,sizeof(value)))return originalRumble(slot,input);
    {std::lock_guard lock(inputMutex);if(arbiter&&arbiter->selected()==controllers::Source::VR){if(inputSettings.rumble){rumbleLeft=value.wLeftMotorSpeed/65535.f;rumbleRight=value.wRightMotorSpeed/65535.f;}return ERROR_SUCCESS;}}
    return originalRumble(slot,input);
}
}
bool install_game_input(const controllers::Settings& settings){
    if(inputHost.ready.load())return true;
    const unsigned char expected[]{0x40,0x53,0x57,0x41,0x54,0x41,0x55,0x41,0x57,0x48,0x81,0xec,0x60,0x01,0,0};
    const auto target=reinterpret_cast<void*>(game_base+0x1ed120);unsigned char actual[16]{};
    if(!safe_copy(actual,target,sizeof(actual))||memcmp(actual,expected,sizeof(expected))){log("VR_INPUT native decoder changed; no input hook installed");return false;}
    const auto init=MH_Initialize();if(init!=MH_OK&&init!=MH_ERROR_ALREADY_INITIALIZED)return false;
    {std::lock_guard lock(inputMutex);inputSettings=settings;arbiter=std::make_unique<controllers::Arbiter>(settings);}
    auto code=MH_CreateHook(target,reinterpret_cast<void*>(&pad),reinterpret_cast<void**>(&originalPad));
    if(code!=MH_OK){log("VR_INPUT decoder hook failed reason=%s",MH_StatusToString(code));return false;}
    if(MH_EnableHook(target)!=MH_OK){MH_RemoveHook(target);return false;}

    {auto module=GetModuleHandleW(L"xinput1_4.dll");auto vibration=module?GetProcAddress(module,"XInputSetState"):nullptr;
        if(vibration&&MH_CreateHook(reinterpret_cast<void*>(vibration),reinterpret_cast<void*>(&set_rumble),reinterpret_cast<void**>(&originalRumble))==MH_OK)if(MH_EnableHook(reinterpret_cast<void*>(vibration))!=MH_OK)MH_RemoveHook(reinterpret_cast<void*>(vibration));}
    inputHost.ready.store(1,std::memory_order_release);log("VR_INPUT ready enabled=%u source=%u modifier=%u native_owner=HOST physical=XINPUT_AND_DIRECTINPUT",settings.enabled,uint32_t(settings.source),uint32_t(settings.modifier));return true;
}
void apply_game_input_settings(const controllers::Settings& settings,std::unique_ptr<controllers::Arbiter> replacement){
    if(!replacement)return;std::lock_guard lock(inputMutex);if(inputSettings==settings)return;inputSettings=settings;arbiter=std::move(replacement);rumbleLeft=rumbleRight=0;
}
void log_game_input_status(){if(!inputHost.ready.load())return;std::lock_guard lock(inputMutex);log("VR_INPUT_STATUS source=%u switches=%llu polls=%llu vr_polls=%llu xr_ready=%u xr_focused=%u samples=%llu result=%d left=%s right=%s",uint32_t(arbiter->selected()),arbiter->switches(),polls.load(),vrPolls.load(),controllerStatus.ready,controllerStatus.focused,controllerStatus.samples,controllerStatus.result,controllerStatus.profiles[0],controllerStatus.profiles[1]);
    std::ofstream out(module_dir()/L"logs"/L"vr-input-status.json");out<<"{\"pid\":"<<GetCurrentProcessId()<<",\"enabled\":"<<inputSettings.enabled<<",\"source\":\""<<(arbiter->selected()==controllers::Source::VR?"VR":"Gamepad")<<"\",\"switches\":"<<arbiter->switches()<<",\"polls\":"<<polls.load()<<",\"vr_polls\":"<<vrPolls.load()<<",\"xr_ready\":"<<controllerStatus.ready<<",\"xr_focused\":"<<controllerStatus.focused<<",\"samples\":"<<controllerStatus.samples<<",\"xr_result\":"<<controllerStatus.result<<",\"left_profile\":\""<<controllerStatus.profiles[0]<<"\",\"right_profile\":\""<<controllerStatus.profiles[1]<<"\"}\n";
}
}
extern "C" __declspec(dllexport) p5rvr::input_interop::Host* WINAPI P5RVRGetInputInterop(){return &p5rvr::inputHost;}
extern "C" __declspec(dllexport) DWORD WINAPI P5RVRGetControllerSettings(p5rvr::controllers::Settings* out){using namespace p5rvr;controllers::Settings header;if(!out||!safe_copy(&header,out,sizeof(header))||header.size!=sizeof(header)||header.abi!=1)return ERROR_INVALID_PARAMETER;std::lock_guard lock(inputMutex);if(!p5rvr::inputHost.ready.load())return ERROR_NOT_READY;return safe_copy(out,&inputSettings,sizeof(inputSettings))?ERROR_SUCCESS:ERROR_INVALID_PARAMETER;}
extern "C" __declspec(dllexport) DWORD WINAPI P5RVRSubmitControllerState(const p5rvr::controllers::Sample* input){using namespace p5rvr;controllers::Sample sample;if(!input||!safe_copy(&sample,input,sizeof(sample))||sample.size!=sizeof(sample)||sample.abi!=1||sample.connected>1||sample.reserved)return ERROR_INVALID_PARAMETER;std::lock_guard lock(inputMutex);if(!arbiter)return ERROR_NOT_READY;arbiter->publish(sample,GetTickCount64());if(!sample.connected)rumbleLeft=rumbleRight=0;return ERROR_SUCCESS;}
extern "C" __declspec(dllexport) DWORD WINAPI P5RVRGetControllerRumble(p5rvr::controllers::Rumble* out){using namespace p5rvr;controllers::Rumble value;if(!out||!safe_copy(&value,out,sizeof(value))||value.size!=sizeof(value)||value.abi!=1)return ERROR_INVALID_PARAMETER;std::lock_guard lock(inputMutex);value.left=rumbleLeft;value.right=rumbleRight;return safe_copy(out,&value,sizeof(value))?ERROR_SUCCESS:ERROR_INVALID_PARAMETER;}
extern "C" __declspec(dllexport) DWORD WINAPI P5RVRReportControllerStatus(const p5rvr::controllers::Status* input){using namespace p5rvr;controllers::Status status;if(!input||!safe_copy(&status,input,sizeof(status))||status.size!=sizeof(status)||status.abi!=1||status.ready>1||status.focused>1||status.reserved)return ERROR_INVALID_PARAMETER;for(auto& profile:status.profiles){profile[127]=0;for(char* p=profile;*p;++p)if(!((*p>='a'&&*p<='z')||(*p>='0'&&*p<='9')||*p=='/'||*p=='_'||*p=='-'||*p=='.'))return ERROR_INVALID_PARAMETER;}std::lock_guard lock(inputMutex);controllerStatus=status;return ERROR_SUCCESS;}
