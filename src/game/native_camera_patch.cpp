#include "src/game/native_camera_patch.h"
#include "src/renderer/shared/effective_camera.h"
#include <cstring>
#include <numbers>
namespace p5rvr {
namespace {
void require(bool value,const char* why){if(!value)throw std::runtime_error(why);}
gfd::Rows rows(const unsigned char* data){Matrix columns;memcpy(columns.data(),data,64);gfd::Rows result{};for(unsigned r=0;r<4;++r)for(unsigned c=0;c<4;++c)result[r*4+c]=columns[c*4+r];return result;}
bool rigid(const gfd::Rows& m){for(float v:m)if(!std::isfinite(v))return false;for(unsigned r=0;r<3;++r)for(unsigned c=0;c<3;++c){float dot{};for(unsigned k=0;k<3;++k)dot+=m[r*4+k]*m[c*4+k];if(std::abs(dot-(r==c?1.f:0.f))>.002f)return false;}const auto determinant=m[0]*(m[5]*m[10]-m[6]*m[9])-m[1]*(m[4]*m[10]-m[6]*m[8])+m[2]*(m[4]*m[9]-m[5]*m[8]);return determinant>.998f&&determinant<1.002f&&std::abs(m[12])<1e-5&&std::abs(m[13])<1e-5&&std::abs(m[14])<1e-5&&std::abs(m[15]-1)<1e-5;}
}
NativeCameraPatch::NativeCameraPatch(std::span<unsigned char> source,const gfd::Rows& delta,Fov fov,float nearOverride,float farOverride,const gfd::Rows* parentView):source_(source){
    require(source.size()>=sourceBytes,"native camera object bounds");uintptr_t parent{};float roll{};memcpy(&parent,source.data()+8,8);memcpy(&roll,source.data()+0x1b0,4);
    require((parent!=0)==(parentView!=nullptr),"Camera parent input mismatch");savedParent_=parent;savedRoll_=roll;
    memcpy(savedView_.data(),source.data()+0x20,64);memcpy(savedProjection_.data(),source.data()+0x60,64);memcpy(savedInputs_.data(),source.data()+0x1a0,16);memcpy(&savedFlags_,source.data()+0x1b4,4);memcpy(inputs_.data(),savedInputs_.data(),16);
    const auto original=effective_camera_view(rows(savedView_.data()),parentView,roll),oldProjection=rows(savedProjection_.data());require(rigid(original)&&rigid(delta),"native camera rigid view");baseView_=original;
    require(std::all_of(oldProjection.begin(),oldProjection.end(),[](float v){return std::isfinite(v);})&&oldProjection[0]>0&&oldProjection[5]>0&&oldProjection[10]<0&&oldProjection[11]<0&&std::abs(oldProjection[14]+1)<.001&&std::abs(oldProjection[15])<.001,"native camera must be perspective");
    require(std::all_of(inputs_.begin(),inputs_.end(),[](float v){return std::isfinite(v);})&&inputs_[0]>0&&inputs_[1]>inputs_[0]&&inputs_[2]>0&&inputs_[2]<179&&inputs_[3]>0,"native camera clip inputs");
    if(nearOverride!=0||farOverride!=0){require(std::isfinite(nearOverride)&&std::isfinite(farOverride)&&nearOverride>0&&farOverride>nearOverride,"invalid stereo culling clip bounds");inputs_[0]=nearOverride;inputs_[1]=farOverride;}
    view_=gfd::multiply(delta,original);require(rigid(view_),"native tracked view handedness");const auto projection=p5rvr::projection(fov,inputs_[0],inputs_[1],DepthRange::OpenGL);for(unsigned r=0;r<4;++r)for(unsigned c=0;c<4;++c)projection_[r*4+c]=projection[c*4+r];
    inputs_[2]=(fov.up-fov.down)*180.f/std::numbers::pi_v<float>;inputs_[3]=(std::tan(fov.right)-std::tan(fov.left))/(std::tan(fov.up)-std::tan(fov.down));require(inputs_[2]>0&&inputs_[2]<179&&std::isfinite(inputs_[3])&&inputs_[3]>0,"native headset FOV bounds");
    const auto nativeView=gfd::columns(view_),nativeProjection=gfd::columns(projection_);const auto flags=savedFlags_&~1u;

    const uintptr_t noParent{};const float noRoll{};
    memcpy(source.data()+8,&noParent,8);memcpy(source.data()+0x1b0,&noRoll,4);
    memcpy(source.data()+0x20,nativeView.data(),64);memcpy(source.data()+0x60,nativeProjection.data(),64);memcpy(source.data()+0x1a0,inputs_.data(),16);memcpy(source.data()+0x1b4,&flags,4);
}
NativeCameraPatch::~NativeCameraPatch(){memcpy(source_.data()+8,&savedParent_,8);memcpy(source_.data()+0x20,savedView_.data(),64);memcpy(source_.data()+0x60,savedProjection_.data(),64);memcpy(source_.data()+0x1a0,savedInputs_.data(),16);memcpy(source_.data()+0x1b0,&savedRoll_,4);memcpy(source_.data()+0x1b4,&savedFlags_,4);}
}
