#pragma once
#include "src/renderer/shared/fullscreen_overwrite.h"
#include <optional>

namespace p5rvr::fullscreen {
struct CanvasCopy {UINT texture{},sampler{},vertices{4};};

inline std::optional<CanvasCopy> canvas_copy(std::span<const unsigned char> vertex,std::span<const unsigned char> pixel)noexcept{try{
    using namespace detail;
    Microsoft::WRL::ComPtr<ID3D11ShaderReflection> vs,ps;
    need(SUCCEEDED(D3DReflect(vertex.data(),vertex.size(),IID_PPV_ARGS(&vs))));
    need(SUCCEEDED(D3DReflect(pixel.data(),pixel.size(),IID_PPV_ARGS(&ps))));
    D3D11_SHADER_DESC desc{};need(SUCCEEDED(ps->GetDesc(&desc))&&(desc.Version>>16)==0&&desc.BoundResources==2&&desc.OutputParameters==1);
    CanvasCopy copy;bool texture{},sampler{};
    for(UINT i=0;i<desc.BoundResources;++i){D3D11_SHADER_INPUT_BIND_DESC b{};need(SUCCEEDED(ps->GetResourceBindingDesc(i,&b))&&b.BindCount==1);
        if(b.Type==D3D_SIT_TEXTURE){need(!texture&&b.Dimension==D3D_SRV_DIMENSION_TEXTURE2D&&b.ReturnType==D3D_RETURN_TYPE_FLOAT&&b.BindPoint<128);copy.texture=b.BindPoint;texture=true;}
        else {need(b.Type==D3D_SIT_SAMPLER&&!sampler&&b.BindPoint<16);copy.sampler=b.BindPoint;sampler=true;}}
    need(texture&&sampler);D3D11_SIGNATURE_PARAMETER_DESC target{};need(SUCCEEDED(ps->GetOutputParameterDesc(0,&target))&&target.SystemValueType==D3D_NAME_TARGET&&target.Register==0&&target.Mask==15);
    D3D11_SIGNATURE_PARAMETER_DESC uv{};bool foundUv{};
    for(UINT i=0;i<desc.InputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC input{};need(SUCCEEDED(ps->GetInputParameterDesc(i,&input)));if(!input.ReadWriteMask)continue;
        need(!foundUv&&input.SystemValueType==D3D_NAME_UNDEFINED&&input.ComponentType==D3D_REGISTER_COMPONENT_FLOAT32&&input.Mask==3&&input.ReadWriteMask==3&&input.Register<32);uv=input;foundUv=true;}
    need(foundUv);D3D11_SHADER_DESC vd{};need(SUCCEEDED(vs->GetDesc(&vd))&&(vd.Version>>16)==1&&!vd.BoundResources&&vd.InputParameters==1&&!(vs->GetRequiresFlags()&D3D_SHADER_REQUIRES_MINIMUM_PRECISION));unsigned position=32,texcoord=32;D3D11_SIGNATURE_PARAMETER_DESC id{};need(SUCCEEDED(vs->GetInputParameterDesc(0,&id))&&id.SystemValueType==D3D_NAME_VERTEX_ID&&id.ComponentType==D3D_REGISTER_COMPONENT_UINT32&&id.Mask==1&&id.Register<32);
    for(UINT i=0;i<vd.OutputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC output{};need(SUCCEEDED(vs->GetOutputParameterDesc(i,&output)));
        if(output.SystemValueType==D3D_NAME_POSITION){need(position==32&&output.ComponentType==D3D_REGISTER_COMPONENT_FLOAT32&&output.Mask==15);position=output.Register;}
        else {need(output.SystemValueType==D3D_NAME_UNDEFINED);if(output.SemanticIndex==uv.SemanticIndex&&_stricmp(output.SemanticName,uv.SemanticName)==0){need(texcoord==32&&output.ComponentType==D3D_REGISTER_COMPONENT_FLOAT32&&(output.Mask&3)==3);texcoord=output.Register;}}}
    need(position<32&&texcoord<32);const auto program=instructions(assembly(vertex));
    copy.vertices=resource_free_quad(vertex)?4u:3u;std::array<std::array<float,4>,4> positions{};
    for(UINT n=0;n<copy.vertices;++n){const auto p=evaluate(program,n,id.Register,position),t=evaluate(program,n,id.Register,texcoord,3);positions[n]=p;need(p[3]==1&&p[2]>=0&&p[2]<=1&&(!n||p[2]==positions[0][2])&&t[0]==(p[0]+1)*.5f&&t[1]==(1-p[1])*.5f);}
    if(copy.vertices==3){auto cross=[](const auto& a,const auto& b,float x,float y){return (double(b[0])-a[0])*(double(y)-a[1])-(double(b[1])-a[1])*(double(x)-a[0]);};const auto area=cross(positions[0],positions[1],positions[2][0],positions[2][1]);need(area!=0);for(float x:{-1.f,1.f})for(float y:{-1.f,1.f})for(UINT edge=0;edge<3;++edge)need(cross(positions[edge],positions[(edge+1)%3],x,y)*area>=0);}

    std::array<std::array<unsigned,4>,32> inputs{},temps{},outputs{};inputs[uv.Register]={1,2,0,0};
    auto read=[&](const Operand& a,unsigned lane){need(!a.negate&&a.kind!='l');const auto& reg=(a.kind=='v'?inputs:a.kind=='r'?temps:outputs)[a.index];auto token=reg[a.swizzle[lane]];need(token!=0);return token;};
    bool returned{};unsigned samples{},count{};std::istringstream stream(assembly(pixel));std::string line;
    while(std::getline(stream,line)){if(auto at=line.find("//");at!=std::string::npos)line.resize(at);line=trim(line);if(line.empty())continue;need(!returned&&++count<128);auto at=line.find_first_of(" \t");auto op=line.substr(0,at);if(op.starts_with("ps_")||op.starts_with("dcl_"))continue;
        if(op=="ret"){need(at==std::string::npos||trim(line.substr(at)).empty());returned=true;continue;}
        need(at!=std::string::npos);auto args=split(line.substr(at+1));need(!args.empty());auto dst=operand(args[0],true);need(dst.kind=='r'||dst.kind=='o');auto& reg=(dst.kind=='r'?temps:outputs)[dst.index];auto next=reg;
        if(op=="mov"){need(args.size()==2);auto src=operand(args[1]);for(unsigned lane=0;lane<4;++lane)if(dst.mask&(1u<<lane))next[lane]=read(src,lane);}
        else {need((op=="sample_indexable(texture2d)(float,float,float,float)"||op=="sample")&&++samples==1&&args.size()==4);
            auto coords=operand(args[1]);need(read(coords,0)==1&&read(coords,1)==2);
            need(args[2]=="t"+std::to_string(copy.texture)+".xyzw"&&args[3]=="s"+std::to_string(copy.sampler));
            for(unsigned lane=0;lane<4;++lane)if(dst.mask&(1u<<lane))next[lane]=3+lane;}
        reg=next;
    }
    need(returned&&samples==1&&outputs[0]==std::array<unsigned,4>{3,4,5,6});return copy;
}catch(...){return std::nullopt;}}
}
