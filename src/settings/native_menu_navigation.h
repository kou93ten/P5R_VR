#pragma once
#include "src/settings/native_menu_settings.h"
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace p5rvr::menu {

struct NativeListRequest {
    std::array<std::byte,0x3c> bytes;
    int32_t get(size_t at)const{int32_t value{};if(at>bytes.size()-4)throw std::out_of_range("Native list field");memcpy(&value,bytes.data()+at,4);return value;}
    void set(size_t at,int32_t value){if(at>bytes.size()-4)throw std::out_of_range("Native list field");memcpy(bytes.data()+at,&value,4);}
};
static_assert(sizeof(NativeListRequest)==0x3c);

class NativeMenuNavigation {
    Viewport viewport_;
public:
    static constexpr size_t gameRows=7;
    explicit NativeMenuNavigation(size_t modRows,size_t initialSelection=0):viewport_{gameRows+modRows,7}{
        if(modRows>size_t(INT32_MAX)-gameRows)throw std::invalid_argument("Native menu is too large");viewport_.select(initialSelection);
    }
    const Viewport& viewport()const{return viewport_;}
    size_t selected()const{return viewport_.selected;}
    bool selected_mod()const{return selected()>=gameRows;}
    size_t setting_row()const{if(!selected_mod())throw std::logic_error("Native game option has no INI setting row");return selected()-gameRows;}
    NativeListRequest request(const NativeListRequest& original)const{
        auto extended=original;extended.set(4,int32_t(viewport_.total));extended.set(8,int32_t(viewport_.visible));
        extended.set(0x24,int32_t(viewport_.local_selection()));extended.set(0x28,int32_t(viewport_.first));return extended;
    }
    void accept(int32_t local,int32_t first){
        if(local<0||first<0||size_t(local)>=viewport_.visible||size_t(first)>=viewport_.total||size_t(local)>=viewport_.total-size_t(first))throw std::out_of_range("Native controller returned invalid viewport");
        viewport_.first=size_t(first);viewport_.select(size_t(first)+size_t(local));
    }

    int32_t game_callback_row()const{return selected_mod()?0:int32_t(selected());}
};
}
