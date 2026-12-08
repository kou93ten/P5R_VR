#pragma once
#include <dxgi.h>
namespace p5rvr {

constexpr UINT vr_desktop_sync(UINT requested,UINT flags,bool vrActive){return vrActive&&!(flags&DXGI_PRESENT_TEST)?0:requested;}

struct VrMirrorPresent {UINT flags{};bool ownsBusy{},vrActive{};};
constexpr VrMirrorPresent vr_mirror_present(UINT sync,UINT flags,bool vrActive,bool nonblocking){
    VrMirrorPresent result{flags,false,vrActive&&nonblocking&&!(flags&DXGI_PRESENT_TEST)};
    if(result.vrActive&&nonblocking&&sync==0&&!(flags&(DXGI_PRESENT_DO_NOT_WAIT|DXGI_PRESENT_RESTART))){result.flags|=DXGI_PRESENT_DO_NOT_WAIT;result.ownsBusy=true;}return result;
}
constexpr HRESULT vr_mirror_result(HRESULT result,bool vrActive,bool ownsBusy){
    return vrActive&&(result==DXGI_STATUS_OCCLUDED||(ownsBusy&&result==DXGI_ERROR_WAS_STILL_DRAWING))?S_OK:result;
}
}
