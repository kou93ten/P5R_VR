#pragma once
#include "src/host/render_trace.h"
namespace execution_bridge {
using Begin=p5rvr::ExecutionToken(*)(ID3D11DeviceContext*,ID3D11CommandList*,BOOL);
using End=void(*)(ID3D11DeviceContext*,BOOL,p5rvr::ExecutionToken);
using Failure=void(*)();
using Execute=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11CommandList*,BOOL);
inline void forward(ID3D11DeviceContext* context,ID3D11CommandList* list,BOOL restore,Execute original,Begin begin,End end,Failure failure){
 p5rvr::ExecutionToken token{};bool observed=false;
 try{token=begin(context,list,restore);observed=true;}catch(...){failure();}
 original(context,list,restore);
 if(observed)try{end(context,restore,token);}catch(...){failure();}
}
}
