#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "src/first_person/mouse_input.h"
#include <atomic>
#include <vector>
#include <algorithm>

namespace fp::mouse_input {
namespace {
std::atomic<int64_t> dx{},dy{};
std::atomic<uint64_t> packets{};
std::atomic<bool> capturing{},installed{};
HWND inputWindow{},gameWindow{};WNDPROC previous{};ULONGLONG lastAttempt{};
bool clipped{};RECT savedClip{},ourClip{};

HANDLE absoluteDevice{};LONG absoluteX{},absoluteY{};bool haveAbsolute{};
bool foreground(){return gameWindow&&GetForegroundWindow()==gameWindow;}
LRESULT CALLBACK observer(HWND window,UINT message,WPARAM w,LPARAM l){
    if(message==WM_KILLFOCUS){capturing=false;dx=0;dy=0;haveAbsolute=false;}
    if(message==WM_INPUT){
        RAWINPUT raw{};UINT bytes=sizeof(raw);
        if(GetRawInputData(reinterpret_cast<HRAWINPUT>(l),RID_INPUT,&raw,&bytes,sizeof(RAWINPUTHEADER))!=UINT(-1)&&raw.header.dwType==RIM_TYPEMOUSE){
            LONG x=raw.data.mouse.lLastX,y=raw.data.mouse.lLastY;
            if(raw.data.mouse.usFlags&MOUSE_MOVE_ABSOLUTE){
                LONG nextX=x,nextY=y;
                if(haveAbsolute&&absoluteDevice==raw.header.hDevice){
                    bool virtualScreen=(raw.data.mouse.usFlags&MOUSE_VIRTUAL_DESKTOP)!=0;
                    x=LONG(double(nextX-absoluteX)*GetSystemMetrics(virtualScreen?SM_CXVIRTUALSCREEN:SM_CXSCREEN)/65535.);
                    y=LONG(double(nextY-absoluteY)*GetSystemMetrics(virtualScreen?SM_CYVIRTUALSCREEN:SM_CYSCREEN)/65535.);
                }else{x=y=0;}
                absoluteDevice=raw.header.hDevice;absoluteX=nextX;absoluteY=nextY;haveAbsolute=true;
            }else haveAbsolute=false;
            if(capturing&&foreground()){dx.fetch_add(x);dy.fetch_add(y);++packets;}
        }
    }
    if(message==WM_SETCURSOR&&capturing&&foreground()&&LOWORD(l)==HTCLIENT){SetCursor(nullptr);return TRUE;}

    return previous?CallWindowProcW(previous,window,message,w,l):DefWindowProcW(window,message,w,l);
}
struct WindowChoice {HWND window{};LONG area{};};
BOOL CALLBACK choose(HWND window,LPARAM data){
    DWORD pid{};GetWindowThreadProcessId(window,&pid);if(pid!=GetCurrentProcessId()||!IsWindowVisible(window)||GetWindow(window,GW_OWNER))return TRUE;
    RECT client{};if(!GetClientRect(window,&client))return TRUE;LONG area=(client.right-client.left)*(client.bottom-client.top);auto& c=*reinterpret_cast<WindowChoice*>(data);if(area>c.area){c={window,area};}return TRUE;
}
bool install(){
    WindowChoice choice;EnumWindows(choose,reinterpret_cast<LPARAM>(&choice));if(!choice.window)return false;gameWindow=choice.window;
    HWND target=choice.window;UINT count{};
    GetRegisteredRawInputDevices(nullptr,&count,sizeof(RAWINPUTDEVICE));if(count>256)return false;
    std::vector<RAWINPUTDEVICE> registered(count);bool mouseRegistered=false;
    if(count){auto n=GetRegisteredRawInputDevices(registered.data(),&count,sizeof(RAWINPUTDEVICE));if(n==UINT(-1))return false;registered.resize(n);}
    for(const auto& device:registered)if(device.usUsagePage==1&&device.usUsage==2){mouseRegistered=true;if(device.hwndTarget)target=device.hwndTarget;break;}
    DWORD owner{};GetWindowThreadProcessId(target,&owner);if(owner!=GetCurrentProcessId())return false;
    previous=reinterpret_cast<WNDPROC>(GetWindowLongPtrW(target,GWLP_WNDPROC));if(!previous)return false;
    SetLastError(0);auto old=SetWindowLongPtrW(target,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(&observer));if(!old&&GetLastError())return false;
    if(old)previous=reinterpret_cast<WNDPROC>(old);inputWindow=target;

    if(!mouseRegistered){RAWINPUTDEVICE device{1,2,0,target};if(!RegisterRawInputDevices(&device,1,sizeof(device))){SetWindowLongPtrW(target,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(previous));inputWindow=nullptr;previous=nullptr;return false;}}
    installed=true;return true;
}
void release_clip(){
    if(!clipped)return;
    RECT current{};if(GetClipCursor(&current)&&EqualRect(&current,&ourClip))ClipCursor(&savedClip);
    clipped=false;
}
}
void update(bool active,bool confine) noexcept{
    try{
        if(installed&&(!IsWindow(inputWindow)||!IsWindow(gameWindow))){capturing=false;release_clip();installed=false;inputWindow=nullptr;}
        if(!installed&&GetTickCount64()-lastAttempt>1000){lastAttempt=GetTickCount64();install();}
        const bool enable=active&&installed&&IsWindow(inputWindow)&&foreground();
        if(!enable){capturing=false;discard();release_clip();return;}
        capturing=true;
        if(!confine){release_clip();return;}
        RECT rectangle{};if(!GetClientRect(gameWindow,&rectangle))return;
        POINT start{rectangle.left,rectangle.top},end{rectangle.right,rectangle.bottom};
        if(!ClientToScreen(gameWindow,&start)||!ClientToScreen(gameWindow,&end))return;
        RECT next{start.x,start.y,end.x,end.y};if(next.right<=next.left||next.bottom<=next.top)return;
        if(!clipped&&!GetClipCursor(&savedClip))return;
        if(ClipCursor(&next)){

            RECT effective{};ourClip=GetClipCursor(&effective)?effective:next;clipped=true;
        }
    }catch(...){capturing=false;discard();release_clip();}
}
Delta take() noexcept{return {float(dx.exchange(0)),float(dy.exchange(0))};}
void discard() noexcept{dx=0;dy=0;}
bool ready() noexcept{return installed.load();}
uint64_t events() noexcept{return packets.load();}
}
