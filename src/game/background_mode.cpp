#include "src/game/background_mode.h"
#include <atomic>
#include <cstring>
#include <mutex>
namespace p5rvr {
namespace {
std::mutex installMutex;std::atomic<HWND> window{};std::atomic<DWORD> windowThread{};std::atomic<bool> enabled{},installed{};std::atomic<uint64_t> suppressed{},queries{};WNDPROC previous{};HHOOK messageHook{};UINT controlMessage{};
using Foreground=HWND(WINAPI*)();Foreground originalForeground{};void** importSlot{};bool initialEnabled{};
HWND WINAPI game_foreground(){const auto hwnd=window.load();if(enabled.load()&&hwnd&&IsWindow(hwnd)){queries.fetch_add(1,std::memory_order_relaxed);return hwnd;}return originalForeground?originalForeground():nullptr;}
bool write_slot(void** slot,void* expected,void* replacement){DWORD protection{};if(!VirtualProtect(slot,sizeof(*slot),PAGE_READWRITE,&protection))return false;const bool changed=InterlockedCompareExchangePointer(slot,replacement,expected)==expected;DWORD unused{};const bool restored=VirtualProtect(slot,sizeof(*slot),protection,&unused)!=FALSE;return changed&&restored;}
bool install_import(){
#ifdef P5R_BACKGROUND_EXISTING_IMPORT

    const auto prior=GetModuleHandleW(L"P5R_Background.dll");if(!prior||!GetProcAddress(prior,"P5RBackgroundEnabled"))return false;originalForeground=reinterpret_cast<Foreground>(GetProcAddress(GetModuleHandleW(L"user32.dll"),"GetForegroundWindow"));return originalForeground!=nullptr;
#else
    if(importSlot)return *importSlot==reinterpret_cast<void*>(&game_foreground);
    auto image=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));const auto dos=reinterpret_cast<IMAGE_DOS_HEADER*>(image);if(dos->e_magic!=IMAGE_DOS_SIGNATURE)return false;const auto pe=reinterpret_cast<IMAGE_NT_HEADERS64*>(image+dos->e_lfanew);if(pe->Signature!=IMAGE_NT_SIGNATURE||pe->OptionalHeader.Magic!=IMAGE_NT_OPTIONAL_HDR64_MAGIC)return false;
    const auto size=pe->OptionalHeader.SizeOfImage;const auto directory=pe->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];if(directory.VirtualAddress>=size||directory.Size>size-directory.VirtualAddress)return false;
    const auto user32=GetModuleHandleW(L"user32.dll");const auto native=GetProcAddress(user32,"GetForegroundWindow");if(!native)return false;
    for(UINT off=0;off+sizeof(IMAGE_IMPORT_DESCRIPTOR)<=directory.Size;off+=sizeof(IMAGE_IMPORT_DESCRIPTOR)){const auto entry=reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(image+directory.VirtualAddress+off);if(!entry->Name)break;if(entry->Name>=size||_stricmp(reinterpret_cast<const char*>(image+entry->Name),"USER32.dll")||!entry->OriginalFirstThunk)continue;
        for(UINT n=0;n<4096;++n){const auto nameRva=uint64_t(entry->OriginalFirstThunk)+uint64_t(n)*8,slotRva=uint64_t(entry->FirstThunk)+uint64_t(n)*8;if(nameRva+8>size||slotRva+8>size)return false;const auto name=reinterpret_cast<IMAGE_THUNK_DATA64*>(image+nameRva)->u1.AddressOfData;if(!name)break;if(IMAGE_SNAP_BY_ORDINAL64(name))continue;if(name+sizeof(IMAGE_IMPORT_BY_NAME)>size)return false;const auto imported=reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(image+name);if(strcmp(reinterpret_cast<const char*>(imported->Name),"GetForegroundWindow"))continue;
            auto slot=reinterpret_cast<void**>(image+slotRva);if(*slot!=reinterpret_cast<void*>(native))return false;originalForeground=reinterpret_cast<Foreground>(native);if(!write_slot(slot,*slot,reinterpret_cast<void*>(&game_foreground)))return false;importSlot=slot;return true;
        }
    }return false;
#endif
}
bool actually_foreground(HWND hwnd){const auto foreground=originalForeground?originalForeground():nullptr;DWORD pid{};return foreground&&(foreground==hwnd||(GetWindowThreadProcessId(foreground,&pid)&&pid==GetCurrentProcessId()));}
void apply(bool value){const auto hwnd=window.load();if(!hwnd||!previous)return;enabled.store(value);const bool active=value||actually_foreground(hwnd);const auto foreground=originalForeground?originalForeground():nullptr;

    CallWindowProcW(previous,hwnd,active?WM_SETFOCUS:WM_KILLFOCUS,reinterpret_cast<WPARAM>(foreground),0);
}
LRESULT CALLBACK procedure(HWND hwnd,UINT message,WPARAM wparam,LPARAM lparam){
    if(message==controlMessage){apply(wparam!=0);return 0;}
    if(enabled.load()&&((message==WM_ACTIVATEAPP&&!wparam)||(message==WM_ACTIVATE&&LOWORD(wparam)==WA_INACTIVE))){suppressed.fetch_add(1,std::memory_order_relaxed);return 0;}
    if(enabled.load()&&message==WM_KILLFOCUS){const auto result=CallWindowProcW(previous,hwnd,message,wparam,lparam);CallWindowProcW(previous,hwnd,WM_SETFOCUS,wparam,0);suppressed.fetch_add(1,std::memory_order_relaxed);return result;}
    const auto original=previous;if(message==WM_NCDESTROY){enabled.store(false);installed.store(false);SetWindowLongPtrW(hwnd,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(original));window.store(nullptr);}
    return original?CallWindowProcW(original,hwnd,message,wparam,lparam):DefWindowProcW(hwnd,message,wparam,lparam);
}
LRESULT CALLBACK install_on_window_thread(int code,WPARAM wparam,LPARAM lparam){
    if(code>=0&&wparam==PM_REMOVE){const auto& message=*reinterpret_cast<MSG*>(lparam);if(message.hwnd==window.load()&&message.message==controlMessage&&!installed.load()){
        previous=reinterpret_cast<WNDPROC>(GetWindowLongPtrW(message.hwnd,GWLP_WNDPROC));SetLastError(0);const auto old=SetWindowLongPtrW(message.hwnd,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(&procedure));if(old||!GetLastError()){previous=reinterpret_cast<WNDPROC>(old);installed.store(true);apply(initialEnabled);}const auto hook=messageHook;messageHook=nullptr;if(hook)UnhookWindowsHookEx(hook);
    }}return CallNextHookEx(nullptr,code,wparam,lparam);
}
BOOL CALLBACK enumerate(HWND hwnd,LPARAM output){DWORD pid{};GetWindowThreadProcessId(hwnd,&pid);RECT rect{};if(pid==GetCurrentProcessId()&&IsWindowVisible(hwnd)&&!GetWindow(hwnd,GW_OWNER)&&GetClientRect(hwnd,&rect)&&rect.right>=320&&rect.bottom>=200){*reinterpret_cast<HWND*>(output)=hwnd;return FALSE;}return TRUE;}
}
HWND find_game_window(){HWND result{};EnumWindows(&enumerate,reinterpret_cast<LPARAM>(&result));return result;}
bool install_background_mode(HMODULE owner,HWND hwnd,bool desired){
    std::lock_guard lock(installMutex);if(installed.load())return request_background_mode(desired);if(messageHook)return true;DWORD pid{};const auto thread=hwnd?GetWindowThreadProcessId(hwnd,&pid):0;if(!thread||pid!=GetCurrentProcessId()||!owner)return false;
    HMODULE pinned{};if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&procedure),&pinned)||!install_import())return false;
    if(!controlMessage)controlMessage=RegisterWindowMessageW(L"P5RVR.BackgroundMode.Control.1");if(!controlMessage)return false;window.store(hwnd);windowThread.store(thread);initialEnabled=desired;messageHook=SetWindowsHookExW(WH_GETMESSAGE,&install_on_window_thread,nullptr,thread);if(!messageHook){window.store(nullptr);return false;}
    if(!PostMessageW(hwnd,controlMessage,desired,0)){UnhookWindowsHookEx(messageHook);messageHook=nullptr;window.store(nullptr);return false;}return true;
}
bool request_background_mode(bool value){const auto hwnd=window.load();return hwnd&&controlMessage&&PostMessageW(hwnd,controlMessage,value,0)!=FALSE;}
BackgroundStatus background_status(){return {window.load(),windowThread.load(),installed.load(),enabled.load(),suppressed.load(),queries.load()};}
}
