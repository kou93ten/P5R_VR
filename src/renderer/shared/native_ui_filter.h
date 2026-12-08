#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <memory>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <span>
#include <vector>
namespace p5rvr {

inline bool native_ui_filter_code(std::span<const unsigned char> b,bool vertex){
 constexpr std::array<unsigned char,16> vs{0xab,0x10,0x89,0x0b,0xa9,0x1c,0x09,0xfd,0x65,0xb0,0xb5,0xa1,0x38,0xf9,0x85,0x4f};
 constexpr std::array<unsigned char,16> ps{0xe5,0xdd,0x55,0xfa,0x3e,0xe7,0xb4,0xe9,0xdf,0x95,0xd4,0xac,0xb0,0xf0,0x2b,0xb1};
 const auto& id=vertex?vs:ps;return b.size()==(vertex?1456:3656)&&std::equal(id.begin(),id.end(),b.begin()+4);
}
inline bool native_ui_mask_code(std::span<const unsigned char> vertex,std::span<const unsigned char> pixel){
 constexpr std::array<unsigned char,16> vs{0x7c,0x58,0x2d,0x19,0xe0,0x31,0x66,0x1c,0x44,0x4d,0x0f,0xf8,0x20,0x59,0xce,0x70};
 constexpr std::array<unsigned char,16> ps{0xdc,0xe7,0x83,0x14,0xb0,0x51,0xb7,0x41,0xda,0xa4,0x4a,0xa7,0xc6,0x89,0xe7,0x33};
 return vertex.size()==948&&pixel.size()==1084&&std::equal(vs.begin(),vs.end(),vertex.begin()+4)&&std::equal(ps.begin(),ps.end(),pixel.begin()+4);
}

std::shared_ptr<ID3D11PixelShader> native_ui_mask_program(ID3D11Device*);

inline std::vector<unsigned char> native_ui_filter_constants(std::span<const unsigned char> bytes,unsigned first,bool vertex,float sx,float sy){
 const size_t base=size_t(first)*16;if(bytes.size()<base+32||!std::isfinite(sx)||!std::isfinite(sy)||sx<=0||sy<=0)return {};
 std::vector<unsigned char> out(bytes.begin(),bytes.end());auto scale=[&](size_t offset,float factor){float v{};memcpy(&v,out.data()+base+offset,4);if(!std::isfinite(v))return false;v*=factor;memcpy(out.data()+base+offset,&v,4);return std::isfinite(v);};
 if(vertex){if(!scale(24,sx)||!scale(28,sy))return {};}else if(!scale(16,sx)||!scale(20,sy)||!scale(24,1/sx)||!scale(28,1/sy))return {};return out;
}
}

namespace p5rvr {
class NativeUiConstantResize {
public:
 NativeUiConstantResize(ID3D11Device*,ID3D11Buffer*,UINT first,bool vertex,float sx,float sy,uint64_t& used,uint64_t budget);
 ID3D11Buffer* output()const;
 void record(ID3D11DeviceContext*)const;
private:
 Microsoft::WRL::ComPtr<ID3D11Buffer> source_,raw_,scratch_,constant_,parameters_;
 Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> input_;
 Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> output_;
 std::shared_ptr<ID3D11ComputeShader> shader_;
 UINT groups_{};
};
}
