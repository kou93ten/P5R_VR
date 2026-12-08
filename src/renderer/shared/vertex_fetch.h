#pragma once
#include <d3d11.h>
#include <array>
#include <cstdint>
#include <algorithm>
#include <span>
#include <cstring>
namespace p5rvr {

inline bool sequential_quad_indices(std::span<const unsigned char> data,DXGI_FORMAT format,UINT offset){
    const UINT stride=format==DXGI_FORMAT_R16_UINT?2u:format==DXGI_FORMAT_R32_UINT?4u:0u;
    if(!stride||uint64_t(offset)+4ull*stride>data.size())return false;
    for(UINT i=0;i<4;++i){UINT value{};std::memcpy(&value,data.data()+offset+i*stride,stride);if(value!=i)return false;}
    return true;
}
inline constexpr GUID vertexFetchGuid{0x437b3c52,0x840e,0x46bd,{0xbd,0xdf,0x4c,0x90,0x9e,0x9d,0x74,0x19}};
struct VertexFetchSlot{uint32_t present{},minimum{},maximum{},classification{},step{};};
struct VertexFetchFacts{
    uint64_t magic{0x5035525646455431ull};
    uint32_t complete{},runtimeEntry{};
    std::array<unsigned char,32> shaderHash{},signatureHash{};
    std::array<VertexFetchSlot,32> slots{};
};
inline UINT vertex_format_size(DXGI_FORMAT format){
    switch(format){
    case DXGI_FORMAT_R32G32B32A32_FLOAT:case DXGI_FORMAT_R32G32B32A32_UINT:case DXGI_FORMAT_R32G32B32A32_SINT:return 16;
    case DXGI_FORMAT_R32G32B32_FLOAT:case DXGI_FORMAT_R32G32B32_UINT:case DXGI_FORMAT_R32G32B32_SINT:return 12;
    case DXGI_FORMAT_R32G32_FLOAT:case DXGI_FORMAT_R32G32_UINT:case DXGI_FORMAT_R32G32_SINT:
    case DXGI_FORMAT_R16G16B16A16_FLOAT:case DXGI_FORMAT_R16G16B16A16_UNORM:case DXGI_FORMAT_R16G16B16A16_UINT:case DXGI_FORMAT_R16G16B16A16_SNORM:case DXGI_FORMAT_R16G16B16A16_SINT:return 8;
    case DXGI_FORMAT_R32_FLOAT:case DXGI_FORMAT_R32_UINT:case DXGI_FORMAT_R32_SINT:
    case DXGI_FORMAT_R16G16_FLOAT:case DXGI_FORMAT_R16G16_UNORM:case DXGI_FORMAT_R16G16_UINT:case DXGI_FORMAT_R16G16_SNORM:case DXGI_FORMAT_R16G16_SINT:
    case DXGI_FORMAT_R8G8B8A8_UNORM:case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:case DXGI_FORMAT_R8G8B8A8_UINT:case DXGI_FORMAT_R8G8B8A8_SNORM:case DXGI_FORMAT_R8G8B8A8_SINT:
    case DXGI_FORMAT_R10G10B10A2_UNORM:case DXGI_FORMAT_R10G10B10A2_UINT:case DXGI_FORMAT_R11G11B10_FLOAT:case DXGI_FORMAT_B8G8R8A8_UNORM:case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:return 4;
    case DXGI_FORMAT_R16_FLOAT:case DXGI_FORMAT_R16_UNORM:case DXGI_FORMAT_R16_UINT:case DXGI_FORMAT_R16_SNORM:case DXGI_FORMAT_R16_SINT:
    case DXGI_FORMAT_R8G8_UNORM:case DXGI_FORMAT_R8G8_UINT:case DXGI_FORMAT_R8G8_SNORM:case DXGI_FORMAT_R8G8_SINT:return 2;
    case DXGI_FORMAT_R8_UNORM:case DXGI_FORMAT_R8_UINT:case DXGI_FORMAT_R8_SNORM:case DXGI_FORMAT_R8_SINT:return 1;
    default:return 0;
    }
}
inline VertexFetchFacts vertex_fetch_facts(std::span<const D3D11_INPUT_ELEMENT_DESC> elements){
    VertexFetchFacts result;if(elements.size()>32)return result;std::array<uint64_t,32> next{};
    for(const auto& input:elements){
        const auto bytes=vertex_format_size(input.Format);if(input.InputSlot>=32||!bytes||input.InputSlotClass>D3D11_INPUT_PER_INSTANCE_DATA||(input.InputSlotClass==D3D11_INPUT_PER_VERTEX_DATA&&input.InstanceDataStepRate))return VertexFetchFacts{};
        auto& slot=result.slots[input.InputSlot];const auto alignment=std::min(bytes,4u);const uint64_t offset=input.AlignedByteOffset==D3D11_APPEND_ALIGNED_ELEMENT?(next[input.InputSlot]+alignment-1)&~uint64_t(alignment-1):input.AlignedByteOffset;
        const auto end=offset+bytes;if(end>UINT32_MAX)return VertexFetchFacts{};
        if(slot.present&&(slot.classification!=input.InputSlotClass||slot.step!=input.InstanceDataStepRate))return VertexFetchFacts{};
        if(!slot.present){slot.minimum=UINT(offset);slot.classification=input.InputSlotClass;slot.step=input.InstanceDataStepRate;}
        slot.minimum=std::min(slot.minimum,UINT(offset));slot.maximum=std::max(slot.maximum,UINT(end));slot.present=1;next[input.InputSlot]=end;
    }result.complete=1;return result;
}
struct VertexByteRange{uint32_t left{},right{};bool precise{};};
struct VertexIndexBounds{uint32_t minimum{},maximum{};};

inline VertexByteRange vertex_byte_range(const VertexFetchSlot& slot,UINT byteWidth,UINT bindingOffset,UINT stride,bool indexed,DXGI_FORMAT indexFormat,UINT start,UINT count,INT baseVertex,UINT instances,UINT startInstance,const VertexIndexBounds* indices=nullptr){
    VertexByteRange fallback{std::min(bindingOffset&~3u,byteWidth),byteWidth,false};
    if(!slot.present||!count||!instances||stride>2048||bindingOffset>=byteWidth)return fallback;
    uint64_t first{},last{};
    if(slot.classification==D3D11_INPUT_PER_INSTANCE_DATA){first=startInstance;last=first+(slot.step?(instances-1)/slot.step:0);}
    else if(slot.classification!=D3D11_INPUT_PER_VERTEX_DATA)return fallback;
    else if(!stride){first=last=0;}
    else if(!indexed){first=start;last=first+count-1;}
    else if(indices){const int64_t low=int64_t(indices->minimum)+baseVertex,high=int64_t(indices->maximum)+baseVertex;if(low<0||high<low||high>UINT32_MAX)return fallback;first=uint64_t(low);last=uint64_t(high);}
    else if(indexFormat==DXGI_FORMAT_R16_UINT&&baseVertex>=0){first=UINT(baseVertex);last=first+65535;}
    else return fallback;
    const uint64_t left=uint64_t(bindingOffset)+first*stride+slot.minimum,right=uint64_t(bindingOffset)+last*stride+slot.maximum;
    if(first>UINT32_MAX||last>UINT32_MAX||left>=byteWidth||right>UINT32_MAX||right<=left)return fallback;
    return {UINT(left)&~3u,UINT(std::min<uint64_t>(byteWidth,(right+3)&~3ull)),true};
}
}
