#pragma once
#include "src/renderer/shared/vr_math.h"
#include <span>
#include <vector>
namespace p5rvr::gfd {
using Rows=std::array<float,16>;
struct Layout {uint32_t slot{},bytes{},viewProjection{},view{},eye{},previous{UINT32_MAX};};
struct Source {Rows view,projection,previous;bool previousKnown{true};};
enum class History {ResetFrozenDraw,PreviousEye};
Layout reflect(std::span<const unsigned char> vertexCode);
Source decode(Layout,std::span<const unsigned char> constantBytes,uint32_t firstConstant=0);

bool try_decode(Layout,std::span<const unsigned char>,Source&,uint32_t firstConstant=0) noexcept;

bool affine_projection(Layout,std::span<const unsigned char>,uint32_t firstConstant=0) noexcept;
Rows identity();Rows multiply(const Rows&,const Rows&);Rows inverse(const Rows&);
Matrix columns(const Rows&);

Rows with_fov(const Rows& sourceProjection,Fov);

Rows with_pixel_jitter(const Rows& sourceProjection,Extent,float x,float y);
struct PixelJitter {Extent extent;float x{},y{};};
struct Patch {std::vector<unsigned char> bytes;Rows viewProjection,view;};
Patch patch(Layout,std::span<const unsigned char>,uint32_t firstConstant,const Rows& viewSpaceDelta,
    History,const Rows* previousEyeViewProjection=nullptr,const Fov* headsetFov=nullptr,const PixelJitter* jitter=nullptr);
}
