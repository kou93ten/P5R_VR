#pragma once
#include <stdexcept>
#include <new>
namespace p5rvr {

class FrameGenerationResourceUnavailable : public std::runtime_error {
public:using std::runtime_error::runtime_error;
};
inline void fg_resource_budget(bool available,const char* reason){if(!available)throw FrameGenerationResourceUnavailable(reason);}
inline bool fg_retryable_initialization(const std::exception& error,bool deviceHealthy)noexcept{return deviceHealthy&&(dynamic_cast<const FrameGenerationResourceUnavailable*>(&error)||dynamic_cast<const std::bad_alloc*>(&error));}
}
