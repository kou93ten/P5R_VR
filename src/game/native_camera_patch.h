#pragma once
#include "src/game/gfd_camera.h"
#include <span>
namespace p5rvr {

class NativeCameraPatch {
public:
    static constexpr size_t sourceBytes=0x1d0;
    NativeCameraPatch(std::span<unsigned char> source,const gfd::Rows& headViewDelta,Fov centerFov,float nearOverride=0,float farOverride=0,const gfd::Rows* parent=nullptr);
    ~NativeCameraPatch();
    NativeCameraPatch(const NativeCameraPatch&)=delete;NativeCameraPatch& operator=(const NativeCameraPatch&)=delete;
    const gfd::Rows& view()const{return view_;}
    const gfd::Rows& base_view()const{return baseView_;}
    const gfd::Rows& projection()const{return projection_;}
    float near_z()const{return inputs_[0];}float far_z()const{return inputs_[1];}
private:
    std::span<unsigned char> source_;
    std::array<unsigned char,64> savedView_,savedProjection_;
    std::array<unsigned char,16> savedInputs_;
    uint32_t savedFlags_{};uintptr_t savedParent_{};float savedRoll_{};std::array<float,4> inputs_{};gfd::Rows baseView_,view_,projection_;
};
}
