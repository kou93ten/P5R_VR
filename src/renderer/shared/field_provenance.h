#pragma once
#include "src/renderer/shared/trace_model.h"
#include <limits>

namespace p5rvr::trace {
inline bool address_range(uint64_t address,uint64_t bytes){return bytes&&address<=UINT64_MAX-bytes;}
inline bool intersects(uint64_t a,uint64_t an,uint64_t b,uint64_t bn){
    return !address_range(a,an)||!address_range(b,bn)||(a<b+bn&&b<a+an);
}
inline bool contains_field(uint64_t base,uint64_t bytes,uint64_t field){
    return address_range(base,bytes)&&bytes>=64&&field>=base&&field-base<=bytes-64;
}
struct CpuField {
    uint64_t address{},version{},root{},proof{},generation{},scope{};
    Camera camera{};std::array<unsigned char,64> bytes{};
};
struct FieldSet {std::array<CpuField,16> values{};size_t count{};};
struct FieldInvalidation {uint64_t address{},version{},scope{};};
struct InvalidatedFields {std::array<FieldInvalidation,16> values{};size_t count{};};

struct FieldLedger {
    std::array<CpuField,16> fields{};uint64_t generation{},scope{},rootAddress{};bool overflow{};
    void clear(){fields={};rootAddress=0;overflow=false;++scope;}
    void ensure(uint64_t gen){if(generation!=gen){generation=gen;clear();}}
    void begin_root(uint64_t gen,uint64_t address){ensure(gen);clear();rootAddress=address;}
    const CpuField* root_field()const{for(const auto& f:fields)if(f.version&&f.address==rootAddress)return &f;return nullptr;}
    bool add(const CpuField& field){
        if(overflow||!rootAddress||field.generation!=generation||field.scope!=scope||!field.version)return false;
        for(auto& old:fields)if(old.version&&old.address==field.address){old=field;return true;}
        for(auto& old:fields)if(!old.version){old=field;return true;}
        clear();overflow=true;return false;
    }
    FieldSet gather(uint64_t source,uint64_t bytes)const{
        FieldSet result{};if(overflow||!root_field())return result;
        for(const auto& f:fields)if(f.version&&contains_field(source,bytes,f.address))result.values[result.count++]=f;
        return result;
    }
    InvalidatedFields invalidate(uint64_t destination,uint64_t bytes){
        InvalidatedFields out{};if(!bytes)return out;
        const bool rootTouched=rootAddress&&intersects(rootAddress,64,destination,bytes);
        for(auto& f:fields)if(f.version&&(rootTouched||intersects(f.address,64,destination,bytes))){
            out.values[out.count++]={f.address,f.version,f.scope};f={};
        }
        if(rootTouched)clear();return out;
    }
    bool current(const CpuField& field)const{
        if(field.generation!=generation||field.scope!=scope||!root_field())return false;
        for(const auto& f:fields)if(f.version==field.version&&f.address==field.address)return true;
        return false;
    }
    CpuField select(uint64_t source,uint64_t bytes,const void* copied)const{
        const auto candidates=gather(source,bytes);
        if(candidates.count!=1||!copied)return {};
        auto f=candidates.values[0];const auto offset=f.address-source;
        return !std::memcmp(static_cast<const unsigned char*>(copied)+offset,f.bytes.data(),64)?f:CpuField{};
    }
};
}
