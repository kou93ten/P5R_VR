#pragma once
#include "src/input/controller_input.h"
#include "third_party/openxr/include/openxr/openxr.h"
#include <memory>
namespace p5rvr {
class XrControllerInput {
public:
    using Status=controllers::Status;
    XrControllerInput();~XrControllerInput();
    void initialize(XrInstance,XrSession,PFN_xrGetInstanceProcAddr,const controllers::Settings&,controllers::Publish,controllers::GetRumble,controllers::Report=nullptr);
    void poll(bool focused) noexcept;
    void configure(const controllers::Settings&);
    void release() noexcept;
    void profile_changed() noexcept;
    Status status()const;
private:struct State;std::unique_ptr<State> state_;
};
}
