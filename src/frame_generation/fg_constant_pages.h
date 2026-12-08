#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <span>
#include <stdexcept>
#include <vector>
namespace p5rvr {

class FgConstantPages {
public:
    struct Page {const void* source{};std::span<const unsigned char> bytes;std::map<uint32_t,uint32_t> words;};
    std::vector<Page> pages;
    size_t add(const void* source,std::span<const unsigned char> bytes,uint32_t offset,const std::array<uint32_t,16>& matrix){
        if(!source||offset%4||uint64_t(offset)+64>bytes.size())throw std::invalid_argument("FG CPU history page range");
        for(size_t p=0;p<pages.size();++p){auto& page=pages[p];if(page.source!=source)continue;bool compatible=true;
            for(uint32_t i=0;i<16;++i){auto at=page.words.find(offset+i*4);if(at!=page.words.end()&&at->second!=matrix[i]){compatible=false;break;}}
            if(compatible){for(uint32_t i=0;i<16;++i)page.words.emplace(offset+i*4,matrix[i]);return p;}
        }
        Page page{source,bytes};for(uint32_t i=0;i<16;++i)page.words.emplace(offset+i*4,matrix[i]);pages.push_back(std::move(page));return pages.size()-1;
    }
    std::vector<unsigned char> materialize(size_t p)const{const auto& page=pages.at(p);std::vector<unsigned char> bytes(page.bytes.begin(),page.bytes.end());for(auto [offset,word]:page.words)memcpy(bytes.data()+offset,&word,4);return bytes;}
};
}
