#pragma once
#include <cstdint>
namespace p5rvr {

class FrameGenerationSourceContinuity {
  uint64_t time_{},camera_{},resolution_{};bool valid_{};
public:
  void reset(){valid_=false;}
  void accept(uint64_t time,uint64_t camera,uint64_t resolution){time_=time;camera_=camera;resolution_=resolution;valid_=camera!=0;}
  bool suspend(uint64_t now,uint64_t camera,uint64_t resolution,int64_t period,uint32_t multiplier)const{
    return valid_&&camera==camera_&&resolution==resolution_&&now>=time_&&period>0&&multiplier>1&&
      static_cast<long double>(now-time_)*1000000.L<=static_cast<long double>(period)*multiplier*2;
  }
};
}
