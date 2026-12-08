#pragma once
#include <d3d11.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <wrl/client.h>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>
#include <stdexcept>
#include <algorithm>

namespace p5rvr::fullscreen {
namespace detail {
inline void need(bool value){if(!value)throw std::runtime_error("Unproven fullscreen program");}
inline std::string trim(std::string text){const auto a=text.find_first_not_of(" \t\r\n\0",0,5);if(a==std::string::npos)return {};const auto b=text.find_last_not_of(" \t\r\n\0",std::string::npos,5);return text.substr(a,b-a+1);}
inline std::vector<std::string> split(const std::string& text){std::vector<std::string> result;size_t start{};int depth{};for(size_t i=0;i<text.size();++i){depth+=text[i]=='(';depth-=text[i]==')';need(depth>=0);if(text[i]==','&&!depth){result.push_back(trim(text.substr(start,i-start)));start=i+1;}}need(depth==0);if(start<text.size())result.push_back(trim(text.substr(start)));return result;}
inline std::string assembly(std::span<const unsigned char> code){Microsoft::WRL::ComPtr<ID3DBlob> blob;need(SUCCEEDED(D3DDisassemble(code.data(),code.size(),0,nullptr,&blob)));need(blob->GetBufferSize()<256*1024);std::string result(static_cast<const char*>(blob->GetBufferPointer()),blob->GetBufferSize());while(!result.empty()&&!result.back())result.pop_back();return result;}
struct Operand{char kind{};unsigned index{},mask{15};std::array<unsigned,4> swizzle{0,1,2,3};std::array<uint32_t,4> literal{};bool negate{};};
inline Operand operand(std::string text,bool destination=false){
    Operand out;if(!text.empty()&&text[0]=='-'){need(!destination);out.negate=true;text.erase(0,1);}
    if(text.starts_with("l(")&&text.ends_with(')')){need(!destination);out.kind='l';auto parts=split(text.substr(2,text.size()-3));need(parts.size()==1||parts.size()==4);for(unsigned i=0;i<4;++i){const auto& value=parts[parts.size()==1?0:i];size_t used{};uint32_t bits{};if(value.find_first_of(".eE")!=std::string::npos&&!value.starts_with("0x")){const float number=std::stof(value,&used);bits=std::bit_cast<uint32_t>(number);}else{const auto number=std::stoll(value,&used,0);need(number>=INT32_MIN&&number<=UINT32_MAX);bits=uint32_t(number);}need(used==value.size());out.literal[i]=bits;}return out;}
    need(text.size()>=2);out.kind=text[0];need(out.kind=='r'||out.kind=='v'||out.kind=='o');size_t end=1;while(end<text.size()&&text[end]>='0'&&text[end]<='9')++end;need(end>1);out.index=unsigned(std::stoul(text.substr(1,end-1)));need(out.index<32);if(end<text.size()){need(text[end++]=='.');const auto components=text.substr(end);need(!components.empty()&&components.size()<=4);if(destination){out.mask=0;for(char c:components){const auto p=std::string_view("xyzw").find(c);need(p<4&&!(out.mask&(1u<<p)));out.mask|=1u<<p;}}else{need(components.size()==1||components.size()==4);for(unsigned i=0;i<4;++i){const auto p=std::string_view("xyzw").find(components[components.size()==1?0:i]);need(p<4);out.swizzle[i]=unsigned(p);}}}return out;
}
struct Instruction{std::string op;Operand output;std::vector<Operand> input;};
inline std::vector<Instruction> instructions(const std::string& text){
    std::vector<Instruction> result;std::istringstream stream(text);std::string line;bool returned=false;
    while(std::getline(stream,line)){if(auto at=line.find("//");at!=std::string::npos)line.resize(at);line=trim(line);if(line.empty())continue;need(!returned);const auto at=line.find_first_of(" \t");const auto op=line.substr(0,at);if(op=="vs_5_0"||op=="vs_4_0"||op=="vs_4_1"||op=="dcl_globalFlags"||op=="dcl_input_sgv"||op=="dcl_output_siv"||op=="dcl_output"||op=="dcl_temps")continue;
        if(op=="ret"){need(at==std::string::npos||trim(line.substr(at)).empty());returned=true;continue;}if(op=="nop")continue;
        const unsigned count=op=="mov"||op=="utof"||op=="itof"?1u:op=="bfi"?4u:op=="mad"?3u:op=="and"||op=="or"||op=="xor"||op=="ishl"||op=="ushr"||op=="iadd"||op=="add"||op=="mul"||op=="min"||op=="max"?2u:0u;need(count&&at!=std::string::npos);auto parts=split(line.substr(at+1));need(parts.size()==count+1);Instruction instruction{op,operand(parts[0],true),{}};need(instruction.output.kind=='r'||instruction.output.kind=='o');for(unsigned i=1;i<parts.size();++i)instruction.input.push_back(operand(parts[i]));result.push_back(std::move(instruction));need(result.size()<=128);
    }need(returned&&!result.empty());return result;
}

inline std::array<uint8_t,8> pixel_output_writes(const std::string& text,bool branches=false){
    std::array<uint8_t,8> masks{};bool returned{};std::istringstream stream(text);std::string line;
    struct Branch{std::array<uint8_t,8> before,then;bool hasElse{};};std::vector<Branch> stack;
    while(std::getline(stream,line)){
        if(auto at=line.find("//");at!=std::string::npos)line.resize(at);line=trim(line);if(line.empty())continue;need(!returned);
        const auto at=line.find_first_of(" \t");const auto op=line.substr(0,at);if(op.starts_with("ps_")||op.starts_with("dcl_"))continue;
        const auto base=op.substr(0,op.find('_'));
        if(base=="if"){need(branches&&stack.size()<64&&at!=std::string::npos&&!trim(line.substr(at)).empty());stack.push_back({masks,{}});continue;}
        if(base=="else"){need(branches&&!stack.empty()&&!stack.back().hasElse&&at==std::string::npos);auto& branch=stack.back();branch.then=masks;branch.hasElse=true;masks=branch.before;continue;}
        if(base=="endif"){need(branches&&!stack.empty()&&at==std::string::npos);const auto branch=stack.back();stack.pop_back();for(UINT i=0;i<8;++i)masks[i]&=branch.hasElse?branch.then[i]:branch.before[i];continue;}
        need(base!="loop"&&base!="endloop"&&base!="switch"&&base!="case"&&base!="default"&&base!="endswitch"&&base!="break"&&base!="breakc"&&base!="continue"&&base!="continuec"&&base!="call"&&base!="callc"&&base!="label"&&base!="retc"&&!op.starts_with("interface_call")&&!op.starts_with("discard")&&!op.starts_with("abort")&&op!="debug_break");
        if(op=="ret"){need(stack.empty()&&(at==std::string::npos||trim(line.substr(at)).empty()));returned=true;continue;}
        if(at==std::string::npos)continue;auto arguments=trim(line.substr(at));auto destination=trim(arguments.substr(0,arguments.find(',')));
        if(destination.size()>1&&destination[0]=='o'&&destination[1]>='0'&&destination[1]<='9'){
            const auto output=operand(destination,true);need(output.index<8);masks[output.index]|=uint8_t(output.mask);
        }
    }
    need(returned&&stack.empty());return masks;
}
struct Register{std::array<uint32_t,4> values{};unsigned defined{};};
inline float exact_float(uint32_t bits){const float f=std::bit_cast<float>(bits);need(std::isfinite(f)&&std::abs(f)<=16&&std::trunc(double(f)*65536)==double(f)*65536);return f;}
inline uint32_t exact_result(double value){const float f=float(value);need(double(f)==value);(void)exact_float(std::bit_cast<uint32_t>(f));return std::bit_cast<uint32_t>(f);}
inline std::array<float,4> evaluate(const std::vector<Instruction>& code,unsigned id,unsigned inputRegister,unsigned positionRegister,unsigned requiredMask=15){
    std::array<Register,32> temps{},outputs{},inputs{};inputs[inputRegister].defined=1;inputs[inputRegister].values[0]=id;
    auto read=[&](const Operand& operand,unsigned lane){uint32_t value{};if(operand.kind=='l')value=operand.literal[lane];else{const auto& reg=(operand.kind=='r'?temps:operand.kind=='o'?outputs:inputs)[operand.index];const auto component=operand.swizzle[lane];need(reg.defined&(1u<<component));value=reg.values[component];}if(operand.negate)value^=0x80000000u;return value;};
    for(const auto& instruction:code){auto& target=(instruction.output.kind=='r'?temps:outputs)[instruction.output.index];auto next=target;
        for(unsigned lane=0;lane<4;++lane)if(instruction.output.mask&(1u<<lane)){std::array<uint32_t,4> a{};for(unsigned i=0;i<instruction.input.size();++i)a[i]=read(instruction.input[i],lane);const auto& op=instruction.op;uint32_t value{};
            if(op=="mov")value=a[0];
            else if(op=="add")value=exact_result(double(exact_float(a[0]))+exact_float(a[1]));
            else if(op=="mul")value=exact_result(double(exact_float(a[0]))*exact_float(a[1]));
            else if(op=="mad"){const auto product=exact_result(double(exact_float(a[0]))*exact_float(a[1]));value=exact_result(double(exact_float(product))+exact_float(a[2]));}
            else if(op=="min"||op=="max"){const auto x=exact_float(a[0]),y=exact_float(a[1]);value=std::bit_cast<uint32_t>(op=="min"?std::min(x,y):std::max(x,y));}
            else{for(const auto& source:instruction.input)need(!source.negate);if(op=="utof"){const float f=float(a[0]);need(double(f)==double(a[0]));value=std::bit_cast<uint32_t>(f);}else if(op=="itof"){const auto x=std::bit_cast<int32_t>(a[0]);const float f=float(x);need(double(f)==double(x));value=std::bit_cast<uint32_t>(f);}else if(op=="and")value=a[0]&a[1];else if(op=="or")value=a[0]|a[1];else if(op=="xor")value=a[0]^a[1];else if(op=="ishl")value=a[0]<<(a[1]&31);else if(op=="ushr")value=a[0]>>(a[1]&31);else if(op=="iadd")value=a[0]+a[1];else if(op=="bfi"){need(a[0]>0&&a[0]<32&&a[1]<32&&a[0]+a[1]<=32);const auto mask=((1u<<a[0])-1)<<a[1];value=(a[3]&~mask)|((a[2]<<a[1])&mask);}else need(false);}
            next.values[lane]=value;next.defined|=1u<<lane;
        }target=next;
    }
    need((outputs[positionRegister].defined&requiredMask)==requiredMask);std::array<float,4> result{};for(unsigned i=0;i<4;++i)if(requiredMask&(1u<<i))result[i]=exact_float(outputs[positionRegister].values[i]);return result;
}
}

inline bool resource_free_quad(std::span<const unsigned char> code)noexcept{try{
    Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;detail::need(SUCCEEDED(D3DReflect(code.data(),code.size(),IID_PPV_ARGS(&reflection))));D3D11_SHADER_DESC desc{};detail::need(SUCCEEDED(reflection->GetDesc(&desc))&&(desc.Version>>16)==1&&!(reflection->GetRequiresFlags()&D3D_SHADER_REQUIRES_MINIMUM_PRECISION)&&desc.BoundResources==0&&desc.InputParameters==1);D3D11_SIGNATURE_PARAMETER_DESC input{};detail::need(SUCCEEDED(reflection->GetInputParameterDesc(0,&input))&&input.SystemValueType==D3D_NAME_VERTEX_ID&&input.ComponentType==D3D_REGISTER_COMPONENT_UINT32&&input.Mask==1&&input.Register<32);
    unsigned position=32;for(UINT i=0;i<desc.OutputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC output{};detail::need(SUCCEEDED(reflection->GetOutputParameterDesc(i,&output)));if(output.SystemValueType==D3D_NAME_POSITION){detail::need(position==32&&output.Register<32&&output.Mask==15);position=output.Register;}else detail::need(output.SystemValueType==D3D_NAME_UNDEFINED);}detail::need(position<32);
    const auto program=detail::instructions(detail::assembly(code));std::array<unsigned,4> corners{};unsigned unique{};float z{};
    for(unsigned id=0;id<4;++id){const auto p=detail::evaluate(program,id,input.Register,position);detail::need((p[0]==-1||p[0]==1)&&(p[1]==-1||p[1]==1)&&p[2]>=0&&p[2]<=1&&p[3]==1);if(!id)z=p[2];else detail::need(p[2]==z);corners[id]=unsigned(p[0]==1)|unsigned(p[1]==1)*2;detail::need(!(unique&(1u<<corners[id])));unique|=1u<<corners[id];}
    return unique==15&&(corners[1]^corners[2])==3&&(corners[0]^corners[3])==3;
}catch(...){return false;}}
inline std::array<uint8_t,8> pixel_write_masks(std::span<const unsigned char> code,bool branches=false)noexcept{try{
    Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;detail::need(SUCCEEDED(D3DReflect(code.data(),code.size(),IID_PPV_ARGS(&reflection))));D3D11_SHADER_DESC desc{};detail::need(SUCCEEDED(reflection->GetDesc(&desc))&&(desc.Version>>16)==0);
    const auto writes=detail::pixel_output_writes(detail::assembly(code),branches);std::array<uint8_t,8> masks{};

    for(UINT i=0;i<desc.OutputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC output{};detail::need(SUCCEEDED(reflection->GetOutputParameterDesc(i,&output))&&output.SystemValueType==D3D_NAME_TARGET&&output.Register<8);masks[output.Register]|=uint8_t(output.Mask&~output.ReadWriteMask&writes[output.Register]);}
    return masks;
}catch(...){return {};}}
inline unsigned color_components(DXGI_FORMAT format){switch(format){
    case DXGI_FORMAT_R32_FLOAT:case DXGI_FORMAT_R16_FLOAT:case DXGI_FORMAT_R16_UNORM:case DXGI_FORMAT_R8_UNORM:case DXGI_FORMAT_R8_UINT:return 1;
    case DXGI_FORMAT_R32G32_FLOAT:case DXGI_FORMAT_R16G16_FLOAT:case DXGI_FORMAT_R16G16_UNORM:case DXGI_FORMAT_R8G8_UNORM:return 3;
    case DXGI_FORMAT_R11G11B10_FLOAT:return 7;
    case DXGI_FORMAT_R8G8B8A8_UNORM:case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:case DXGI_FORMAT_B8G8R8A8_UNORM:case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:case DXGI_FORMAT_R10G10B10A2_UNORM:case DXGI_FORMAT_R16G16B16A16_FLOAT:case DXGI_FORMAT_R32G32B32A32_FLOAT:return 15;
    default:return 0;
}}
}
