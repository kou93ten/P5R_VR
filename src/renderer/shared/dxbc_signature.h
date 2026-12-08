#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

namespace p5rvr {

struct SignatureParameter {std::string_view semantic;uint32_t index{},system{},slot{};uint8_t mask{},reads{};};
struct InputSignature {
    std::span<const unsigned char> chunk;
    std::array<SignatureParameter,32> parameters{};
    uint32_t count{};
};
inline bool input_signature(std::span<const unsigned char> bytes,InputSignature& output){
    output={};auto word=[&](size_t at){uint32_t v{};std::memcpy(&v,bytes.data()+at,4);return v;};
    if(bytes.size()<32||std::memcmp(bytes.data(),"DXBC",4)||word(20)!=1||word(24)!=bytes.size())return false;
    const auto chunks=word(28);if(chunks>128||chunks>(bytes.size()-32)/4)return false;
    size_t part=0,length=0;bool modern=false;
    for(uint32_t i=0;i<chunks;++i){const size_t at=word(32+i*4);
        if(at%4||at<32+chunks*4||at>bytes.size()-8)return false;const size_t size=word(at+4);
        if(size>bytes.size()-at-8)return false;
        if(!std::memcmp(bytes.data()+at,"ISGN",4)||!std::memcmp(bytes.data()+at,"ISG1",4)){
            if(length)return false;part=at;length=size+8;modern=bytes[at+3]=='1';
        }
    }
    if(length<16)return false;const size_t payload=part+8,end=part+length,stride=modern?32:24;
    const auto count=word(payload),offset=word(payload+4);
    if(count>32||offset<8||offset>length-8||count>(length-8-offset)/stride)return false;
    InputSignature result{};result.count=count;result.chunk=bytes.subspan(part,length);
    for(uint32_t i=0;i<count;++i){const size_t at=payload+offset+i*stride,base=at+(modern?4:0);
        if(modern&&word(at)!=0)return false;
        const size_t name=word(base);if(name<offset+count*stride||name>=end-payload)return false;
        const char* text=reinterpret_cast<const char*>(bytes.data()+payload+name);
        const auto max=end-payload-name;size_t n=0;while(n<max&&n<256&&text[n]){if(static_cast<unsigned char>(text[n])>127)return false;++n;}
        if(!n||n==max||n==256)return false;
        auto& p=result.parameters[i];p.semantic={text,n};p.index=word(base+4);p.system=word(base+8);p.slot=word(base+16);p.mask=bytes[base+20];p.reads=bytes[base+21];
        if(p.slot>=32||!p.mask||(p.mask&~15)||(p.reads&~p.mask))return false;
    }
    output=result;return true;
}
}
