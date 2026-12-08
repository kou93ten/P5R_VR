#include "src/renderer/shared/ui_depth.h"
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <string>
#include <sstream>
#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <vector>
using Microsoft::WRL::ComPtr;
namespace p5rvr {
namespace {
void check(HRESULT hr,const char* why){if(FAILED(hr))throw std::runtime_error(why);}
ComPtr<ID3DBlob> compile(const std::string& source,const char* entry,const char* profile){ComPtr<ID3DBlob> code,error;const auto result=D3DCompile(source.data(),source.size(),nullptr,nullptr,nullptr,entry,profile,D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);if(FAILED(result))throw std::runtime_error(error?static_cast<const char*>(error->GetBufferPointer()):"stable UI compile");return code;}
std::vector<std::string> instructions(std::span<const unsigned char> code){ComPtr<ID3DBlob> text;check(D3DDisassemble(code.data(),code.size(),0,nullptr,&text),"UI pixel disassembly");std::istringstream input(std::string(static_cast<const char*>(text->GetBufferPointer()),text->GetBufferSize()));std::vector<std::string> result;std::string line;while(std::getline(input,line)){auto comment=line.find("//");if(comment!=std::string::npos)line.resize(comment);line.erase(std::remove_if(line.begin(),line.end(),[](unsigned char c){return c==0||std::isspace(c)!=0;}),line.end());if(line.empty()||line.starts_with("dcl_")||line=="ps_5_0")continue;result.push_back(std::move(line));}return result;}
}
bool UiDepthProgram::camera_independent_sprite(std::span<const unsigned char> pixel,bool allowMrt){
    if(pixel.empty())return false;ComPtr<ID3D11ShaderReflection> shader;if(FAILED(D3DReflect(pixel.data(),pixel.size(),IID_PPV_ARGS(&shader))))return false;D3D11_SHADER_DESC desc{};if(FAILED(shader->GetDesc(&desc))||!desc.OutputParameters||desc.OutputParameters>(allowMrt?8u:1u))return false;
    unsigned targets{};for(UINT i=0;i<desc.OutputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC output{};if(FAILED(shader->GetOutputParameterDesc(i,&output))||output.SystemValueType!=D3D_NAME_TARGET||output.SemanticIndex>=8||output.ComponentType!=D3D_REGISTER_COMPONENT_FLOAT32||(targets&(1u<<output.SemanticIndex)))return false;targets|=1u<<output.SemanticIndex;}if(!(targets&1))return false;
    bool color{};for(UINT i=0;i<desc.InputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC input{};if(FAILED(shader->GetInputParameterDesc(i,&input)))return false;if(!input.ReadWriteMask)continue;
        const std::string_view name=input.SemanticName;if(name=="COLOR"&&input.SemanticIndex==0&&input.ComponentType==D3D_REGISTER_COMPONENT_FLOAT32)color=true;
        else if(name!="TEXCOORD"||input.SemanticIndex!=0||input.ComponentType!=D3D_REGISTER_COMPONENT_FLOAT32)return false;
    }
    for(UINT i=0;i<desc.BoundResources;++i){D3D11_SHADER_INPUT_BIND_DESC resource{};if(FAILED(shader->GetResourceBindingDesc(i,&resource)))return false;if(resource.Type==D3D_SIT_CBUFFER||resource.Type==D3D_SIT_SAMPLER)continue;if(resource.Type!=D3D_SIT_TEXTURE||resource.Dimension!=D3D_SRV_DIMENSION_TEXTURE2D)return false;}
    return color;
}
UiDepthProgram UiDepthProgram::create(ID3D11Device* device,std::span<const unsigned char> vertex,std::span<const unsigned char> pixel,D3D11_PRIMITIVE_TOPOLOGY topology,bool projectiveScreen){
    UiDepthProgram result;if(!device||vertex.empty()||pixel.empty())return result;
    const auto ops=instructions(pixel);
    const std::vector<std::string> solid{"movr0.xyzw,v1.xyzw","movo0.xyzw,r0.xyzw","ret"},solidOptimized{"movo0.xyzw,v1.xyzw","ret"};
    const std::vector<std::string> textured{"sample_indexable(texture2d)(float,float,float,float)r0.xyzw,v2.xyxx,t0.xyzw,s0","mulr0.xyzw,r0.xyzw,v1.xyzw","movo0.xyzw,r0.xyzw","ret"};
    const std::vector<std::string> texturedOptimized{"sample_indexable(texture2d)(float,float,float,float)r0.xyzw,v2.xyxx,t0.xyzw,s0","mulo0.xyzw,r0.xyzw,v1.xyzw","ret"};
    const bool texture=ops==textured||ops==texturedOptimized;if(!texture&&ops!=solid&&ops!=solidOptimized)return result;
    ComPtr<ID3D11ShaderReflection> pixelReflection;check(D3DReflect(pixel.data(),pixel.size(),IID_PPV_ARGS(&pixelReflection)),"UI pixel signature");D3D11_SHADER_DESC pixelDesc{};check(pixelReflection->GetDesc(&pixelDesc),"UI pixel descriptor");if(pixelDesc.OutputParameters!=1)return result;D3D11_SIGNATURE_PARAMETER_DESC output{};pixelReflection->GetOutputParameterDesc(0,&output);if(output.SystemValueType!=D3D_NAME_TARGET||output.SemanticIndex!=0||output.Register!=0||output.Mask!=15)return result;
    bool colorInput{},uvInput{};for(UINT i=0;i<pixelDesc.InputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC input{};pixelReflection->GetInputParameterDesc(i,&input);if(!input.ReadWriteMask)continue;const bool color=std::string_view(input.SemanticName)=="COLOR"&&input.SemanticIndex==0&&input.Register==1&&input.Mask==15;const bool uv=texture&&std::string_view(input.SemanticName)=="TEXCOORD"&&input.SemanticIndex==0&&input.Register==2&&input.Mask==3;if(input.ComponentType!=D3D_REGISTER_COMPONENT_FLOAT32||(!color&&!uv))return result;colorInput|=color;uvInput|=uv;}if(!colorInput||(texture&&!uvInput))return result;
    ComPtr<ID3D11ShaderReflection> reflection;check(D3DReflect(vertex.data(),vertex.size(),IID_PPV_ARGS(&reflection)),"UI stable signature");D3D11_SHADER_DESC desc{};check(reflection->GetDesc(&desc),"UI stable descriptor");
    std::string fields,position,color,uv;bool valid=true;UINT components{},colorRegister=UINT32_MAX,uvRegister=UINT32_MAX;
    for(UINT i=0;i<desc.OutputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC p{};check(reflection->GetOutputParameterDesc(i,&p),"UI stable output");if(p.Stream||p.ComponentType!=D3D_REGISTER_COMPONENT_FLOAT32||p.Mask!=15&&p.Mask!=3&&p.Mask!=1){valid=false;break;}std::string semantic=p.SemanticName?p.SemanticName:"";if(semantic.empty()||!std::all_of(semantic.begin(),semantic.end(),[](unsigned char c){return std::isalnum(c)||c=='_';})){valid=false;break;}if(p.SystemValueType!=D3D_NAME_UNDEFINED&&p.SystemValueType!=D3D_NAME_POSITION){valid=false;break;}if(semantic=="TEXCOORD"&&p.SemanticIndex>=14){valid=false;break;}
        const auto count=p.Mask==15?4u:p.Mask==3?2u:1u;const auto name="v"+std::to_string(i);fields+="float"+std::to_string(count)+" "+name+":"+semantic+std::to_string(p.SemanticIndex)+";";components+=count;
        if(p.SystemValueType==D3D_NAME_POSITION&&p.Mask==15)position=name;if(semantic=="COLOR"&&p.SemanticIndex==0&&p.Mask==15){color=name;colorRegister=p.Register;}if(semantic=="TEXCOORD"&&p.SemanticIndex==0&&p.Mask==3){uv=name;uvRegister=p.Register;}
    }
    if(!valid||position.empty()||color.empty()||colorRegister!=1||(texture&&(uv.empty()||uvRegister!=2))||components+(projectiveScreen?13:9)>128)return result;
    UINT points{};std::string primitive,stream;if(topology==D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST||topology==D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP){points=3;primitive="triangle";stream="TriangleStream";}else if(topology==D3D11_PRIMITIVE_TOPOLOGY_LINELIST||topology==D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP){points=2;primitive="line";stream="LineStream";}else if(topology==D3D11_PRIMITIVE_TOPOLOGY_POINTLIST){points=1;primitive="point";stream="PointStream";}else return result;
    fields+="float4 clipping:SV_ClipDistance0;float nativeDepth:TEXCOORD14;nointerpolation float2 flatDepth:TEXCOORD15;";
    if(projectiveScreen){if(!texture)return result;fields+="float4 screenProjection:TEXCOORD16;";}
    std::string source="cbuffer Panel:register(b0){float4x4 transform;float enabled;};cbuffer Clipping:register(b1){float4 bounds;};struct V{"+fields+"};";
    source+="[maxvertexcount("+std::to_string(points)+")]void gs("+primitive+" V input["+std::to_string(points)+"],inout "+stream+"<V> output){float z=input[0]."+position+".z/input[0]."+position+".w;bool flat=true;[unroll]for(uint n=1;n<"+std::to_string(points)+";n++)flat=flat&&(input[n]."+position+".z/input[n]."+position+".w==z);[unroll]for(uint i=0;i<"+std::to_string(points)+";i++){V o=input[i];float4 p=o."+position+";o.nativeDepth=p.z/p.w;o.flatDepth=float2(z,flat?1:0);o.clipping=float4(p.x-bounds.x*p.w,bounds.y*p.w-p.x,p.y-bounds.z*p.w,bounds.w*p.w-p.y);"+(projectiveScreen?"o.screenProjection=float4(o."+uv+"*float2(2,-2)+float2(-1,1),0,1);if(enabled>.5)o.screenProjection=mul(o.screenProjection,transform);":"")+"if(enabled>.5){o."+position+"=mul(float4(p.xy/p.w,0,1),transform);o."+position+".z=p.z/p.w*o."+position+".w;}output.Append(o);}}";
    if(texture)source+="Texture2D diffuseTexture:register(t0);SamplerState diffuseSampler:register(s0);";
    source+="struct O{float4 color:SV_Target0;float depth:SV_Depth;};O ps(V input){O o;o.color="+(texture?"diffuseTexture.Sample(diffuseSampler,"+(projectiveScreen?"input.screenProjection.xy/input.screenProjection.w*float2(.5,-.5)+.5":"input."+uv)+")*input."+color:"input."+color)+";o.depth=input.flatDepth.y>.5?input.flatDepth.x:input.nativeDepth;return o;}";
    auto gs=compile(source,"gs","gs_5_0"),ps=compile(source,"ps","ps_5_0");

    ComPtr<ID3D11ShaderReflection> g,p;check(D3DReflect(gs->GetBufferPointer(),gs->GetBufferSize(),IID_PPV_ARGS(&g)),"UI GS link");check(D3DReflect(ps->GetBufferPointer(),ps->GetBufferSize(),IID_PPV_ARGS(&p)),"UI PS link");D3D11_SHADER_DESC gd{},pd{};g->GetDesc(&gd);p->GetDesc(&pd);for(UINT i=0;i<pd.InputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC field{};p->GetInputParameterDesc(i,&field);if(!field.ReadWriteMask)continue;bool match{};for(UINT j=0;j<gd.OutputParameters;++j){D3D11_SIGNATURE_PARAMETER_DESC out{};g->GetOutputParameterDesc(j,&out);if(std::string_view(field.SemanticName)==out.SemanticName&&field.SemanticIndex==out.SemanticIndex&&field.Register==out.Register&&(field.Mask&out.Mask)==field.Mask)match=true;}if(!match)throw std::runtime_error("UI stable GS/PS register mismatch");}
    check(device->CreateGeometryShader(gs->GetBufferPointer(),gs->GetBufferSize(),nullptr,&result.geometry),"UI stable GS");check(device->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&result.pixel),"UI stable PS");return result;
}
}
