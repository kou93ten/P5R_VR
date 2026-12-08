#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>
namespace p5rvr {
struct BufferCopyRange {uint32_t left{},right{};};

inline BufferCopyRange constant_buffer_copy_range(uint32_t bytes,uint32_t first,uint32_t count){
    const uint64_t left=uint64_t(first)*16,right=left+uint64_t(count)*16;
    if(!count||count>4096||first%16||count%16||left>=bytes)return {};
    return {uint32_t(left),uint32_t(std::min<uint64_t>(bytes,right))};
}

template<class Copy>
void extend_buffer_copy_ranges(std::vector<BufferCopyRange>& ranges,uint32_t left,uint32_t right,Copy copy){
    if(left>=right)return;
    auto cursor=left;
    for(const auto& range:ranges){
        if(range.right<=cursor)continue;
        if(range.left>=right)break;
        if(range.left>cursor)copy(cursor,std::min(right,range.left));
        cursor=std::max(cursor,range.right);
        if(cursor>=right)break;
    }
    if(cursor<right)copy(cursor,right);
    auto first=std::lower_bound(ranges.begin(),ranges.end(),left,[](const auto& range,uint32_t value){return range.right<value;});
    auto last=first;
    while(last!=ranges.end()&&last->left<=right){left=std::min(left,last->left);right=std::max(right,last->right);++last;}
    if(first==last)ranges.insert(first,{left,right});
    else{first->left=left;first->right=right;ranges.erase(first+1,last);}
}
}
