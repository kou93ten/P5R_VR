#pragma once
#include "src/renderer/shared/fullscreen_overwrite.h"

namespace p5rvr {

inline bool system_screen_position(std::span<const unsigned char> code,
                                   ID3D11ShaderReflection* reflection,
                                   const D3D11_SHADER_DESC& desc,UINT systemSlot){
    try{
        using namespace fullscreen::detail;
        need(desc.BoundResources==1&&systemSlot<14);
        UINT positionInput=UINT32_MAX,positionOutput=UINT32_MAX,inputMask{};
        for(UINT i=0;i<desc.InputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC p{};need(SUCCEEDED(reflection->GetInputParameterDesc(i,&p)));if(p.SystemValueType==D3D_NAME_UNDEFINED&&p.SemanticName&&!_stricmp(p.SemanticName,"POSITION")){need(positionInput==UINT32_MAX&&p.ComponentType==D3D_REGISTER_COMPONENT_FLOAT32&&p.Register<32);positionInput=p.Register;inputMask=p.Mask;}}
        for(UINT i=0;i<desc.OutputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC p{};need(SUCCEEDED(reflection->GetOutputParameterDesc(i,&p)));if(p.SystemValueType==D3D_NAME_POSITION){need(positionOutput==UINT32_MAX&&p.Mask==15&&p.Register<32);positionOutput=p.Register;}}
        need(positionInput!=UINT32_MAX&&positionOutput!=UINT32_MAX&&(inputMask&3)==3);
        constexpr unsigned unknown=32,other=16;
        std::array<std::array<unsigned,4>,32> registers{},outputs{};
        for(auto& row:registers)row.fill(unknown);for(auto& row:outputs)row.fill(unknown);
        auto source=[&](std::string text,UINT component){
            if(text.starts_with('-'))text.erase(0,1);
            if(text.starts_with("cb")){
                const auto bracket=text.find('['),close=text.find(']');need(bracket!=std::string::npos&&close>bracket&&text.starts_with("cb"+std::to_string(systemSlot)+"["));
                need(close+2<text.size()&&text[close+1]=='.');for(size_t j=bracket+1;j<close;++j)need(text[j]>='0'&&text[j]<='9');for(size_t j=close+2;j<text.size();++j)need(std::string_view("xyzw").find(text[j])<4);return 0u;
            }
            const auto p=operand(text);if(p.kind=='l')return 0u;
            const auto lane=p.swizzle[component];if(p.kind=='r')return registers[p.index][lane];
            need(p.kind=='v');return p.index==positionInput?((inputMask&(1u<<lane))?1u<<lane:unknown):other;
        };
        bool returned{};UINT instructions{};std::istringstream stream(assembly(code));std::string line;
        while(std::getline(stream,line)){
            if(const auto at=line.find("//");at!=std::string::npos)line.resize(at);line=trim(line);if(line.empty())continue;need(!returned);
            const auto at=line.find_first_of(" \t");const auto op=line.substr(0,at);if(op.starts_with("vs_")||op.starts_with("dcl_"))continue;
            if(op=="ret"){returned=true;continue;}if(op=="nop")continue;
            const UINT count=op=="mov"||op=="itof"||op=="utof"||op=="rcp"?1:op=="add"||op=="mul"||op=="div"?2:op=="mad"?3:0;need(count&&at!=std::string::npos&&++instructions<=256);
            const auto args=split(line.substr(at+1));need(args.size()==count+1);const auto dest=operand(args[0],true);need(dest.kind=='r'||dest.kind=='o');
            std::array<unsigned,4> result{};for(UINT lane=0;lane<4;++lane)if(dest.mask&(1u<<lane))for(UINT j=1;j<=count;++j)result[lane]|=source(args[j],lane);
            auto& target=dest.kind=='r'?registers[dest.index]:outputs[dest.index];for(UINT lane=0;lane<4;++lane)if(dest.mask&(1u<<lane))target[lane]=result[lane];
        }
        const auto p=outputs[positionOutput];
        return returned&&instructions&&!(p[0]&~3u)&&!(p[1]&~3u)&&(p[0]&3)&&(p[1]&3)&&!(p[2]&~12u)&&p[3]==0;
    }catch(...){return false;}
}
}
