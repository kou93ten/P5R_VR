#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include "src/host/shader_capture.h"
namespace p5rvr::passes {
enum Known : uint32_t {Targets=1,Viewports=2,VertexShader=4,PixelShader=8,Blend=16,Depth=32,Raster=64,Scissors=128,Topology=256,All=511};
struct Knowledge {
    uint32_t mask{},inputs{};
    uint64_t computeUavs{};
    std::array<uint64_t,2> vsInputs{},psInputs{},csInputs{};
    uint32_t vertexBuffers{},vsConstants{},psConstants{},csConstants{},indexBuffer{},inputLayout{},computeShader{};
    static void slots(std::array<uint64_t,2>& bits,uint32_t start,uint32_t count){for(uint32_t i=start;i<128&&i-start<count;++i)bits[i/64]|=uint64_t(1)<<(i%64);}
    void touch(uint32_t bits){mask|=bits;}
    void resources(uint32_t start,uint32_t count){for(uint32_t i=start;i<16&&i-start<count;++i)inputs|=1u<<i;slots(psInputs,start,count);}
    void uavs(uint32_t start,uint32_t count){for(uint32_t i=start;i<64&&i-start<count;++i)computeUavs|=uint64_t(1)<<i;}
    void clear(){mask=All;inputs=0xffff;computeUavs=~uint64_t(0);vsInputs=psInputs=csInputs={~uint64_t(0),~uint64_t(0)};
        vertexBuffers=~uint32_t(0);vsConstants=psConstants=csConstants=0x3fff;indexBuffer=inputLayout=computeShader=1;}
    void finish(bool restore){if(restore)*this={};else clear();}
};
struct Surface {
    uint64_t view{},resource{};
    uint32_t width{},height{},resourceWidth{},resourceHeight{},format{},resourceFormat{},samples{},bind{};
    uint32_t mip{},mips{},firstSlice{},slices{},dimension{},flags{},shapeKnown{};
};
struct Viewport {float x{},y{},width{},height{},minimum{},maximum{};};
struct Rect {int32_t left{},top{},right{},bottom{};};
struct BlendTarget {uint32_t enabled{},source{},destination{},operation{},sourceAlpha{},destinationAlpha{},operationAlpha{},writeMask{};};

struct ResourceRef {uint64_t resource{};uint32_t dimension{},simple{};};
struct Snapshot {
    std::array<Surface,8> colors{};Surface depth{};std::array<Surface,16> inputs{};
    uint64_t vertexShader{},pixelShader{},blendState{},depthState{},rasterState{};
    ShaderFacts vertexCode{},pixelCode{};
    uint32_t vertexClasses{},pixelClasses{},otherGraphicsStages{};
    uint64_t graphicsUavs{};
    std::array<Viewport,16> viewports{};std::array<Rect,16> scissors{};
    std::array<BlendTarget,8> blend{};
    std::array<float,4> blendFactor{};
    uint32_t known{},inputKnown{},viewportCount{},scissorCount{},topology{},sampleMask{},alphaToCoverage{},independentBlend{};
    uint32_t depthEnabled{},depthWrite{},depthFunction{},stencilEnabled{},stencilReference{},stencilReadMask{},stencilWriteMask{};
    uint32_t scissorEnabled{},cullMode{},fillMode{};
    std::array<ResourceRef,128> vertexInputs{},pixelInputs{};
    std::array<ResourceRef,32> vertexBuffers{};
    std::array<uint32_t,32> vertexStrides{},vertexOffsets{};
    std::array<ResourceRef,14> vertexConstants{},pixelConstants{};
    ResourceRef indexBuffer{},arguments{};
    uint64_t inputLayout{};
    LayoutFacts layoutCode{};
    uint32_t indexFormat{},indexOffset{},argumentOffset{},argumentBytes{},argumentValid{};
    Knowledge resourceKnown{};
};
struct Bindings {
    std::array<uint64_t,14> versions{};
    std::array<uint32_t,14> first{},count{};
};
struct Run {
    Snapshot state{};Bindings bindings{};
    uint64_t generation{},record{},context{},coreDraw{},firstOrdinal{},lastOrdinal{},draws{},firstQpc{},lastQpc{},caller{};
    uint32_t kind{},deferred{},minimumElements{},maximumElements{},argumentsKnown{};
};
inline bool same_key(const Run& a,const Run& b){
    return a.generation==b.generation&&a.record==b.record&&a.context==b.context&&a.kind==b.kind&&a.caller==b.caller&&
        a.deferred==b.deferred&&a.argumentsKnown==b.argumentsKnown&&a.lastOrdinal+1==b.firstOrdinal&&
        !std::memcmp(&a.state,&b.state,sizeof(Snapshot))&&!std::memcmp(&a.bindings,&b.bindings,sizeof(Bindings));
}
inline void extend(Run& a,const Run& b){
    a.lastOrdinal=b.lastOrdinal;a.lastQpc=b.lastQpc;a.draws+=b.draws;
    if(b.minimumElements<a.minimumElements)a.minimumElements=b.minimumElements;
    if(b.maximumElements>a.maximumElements)a.maximumElements=b.maximumElements;
}
}
