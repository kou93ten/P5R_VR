#pragma once
#include <array>
#include <cmath>
#include <optional>
#include <cstdint>
namespace p5rvr::shadows {
struct Lens {float verticalDegrees{},aspect{};};

inline std::optional<Lens> packet_lens(const std::array<float,16>& p){
    for(auto v:p)if(!std::isfinite(v))return {};
    if(p[0]<=0||p[5]<=0||std::abs(p[11]+1)>.0001f||std::abs(p[15])>.0001f||
       std::abs(p[1])+std::abs(p[2])+std::abs(p[3])+std::abs(p[4])+std::abs(p[6])+std::abs(p[7])+std::abs(p[12])+std::abs(p[13])>.0001f)return {};
    const double x=(1.+std::abs(double(p[8])))/p[0],y=(1.+std::abs(double(p[9])))/p[5];
    const double degrees=2*std::atan(y)*57.29577951308232,aspect=x/y;
    if(!(degrees>0&&degrees<179.99&&aspect>0&&std::isfinite(aspect)))return {};
    return Lens{float(degrees),float(aspect)};
}

inline uint32_t selected_resolution(uint8_t quality,uint32_t current){
    if(quality>2||(current!=1024&&current!=2048&&current!=4096))return current;
    return 1024u<<quality;
}
}
