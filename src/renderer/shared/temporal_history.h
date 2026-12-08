#pragma once
#include "src/game/gfd_camera.h"
#include <array>
#include <cmath>
#include <stdexcept>

namespace p5rvr {

inline std::array<float,2> reconstruction_jitter(std::array<float,2> sample){return {-sample[0],-sample[1]};}

class TemporalHistory {
public:
  struct Source {
    uint64_t recording{}, presentation{}, camera{}, generation{};
    gfd::Rows baseView{gfd::identity()}, projection{gfd::identity()};

    uint64_t motionRecording{},motionPresentation{};

    uint64_t sampleSequence{};
  };
  struct Step {
    gfd::Rows previous{gfd::identity()};
    bool reset{true}, sameSnapshot{true};
    uint64_t sequence{}, epoch{},sampleSequence{};
  };
  Step begin(unsigned eye, const Source &source,
             const gfd::Rows &current) const {
    if (eye >= 2 || !source.recording || !source.presentation || !source.camera)
      throw std::invalid_argument("Temporal source identity");
    const auto &old = eyes_[eye];
    const bool same = old.valid && source.recording == old.source.recording;
    const bool adjacent = old.valid && old.source.recording != UINT64_MAX &&
                          old.source.presentation != UINT64_MAX &&
                          source.recording == old.source.recording + 1 &&
                          source.presentation == old.source.presentation + 1;
    const bool explicitMotion=source.motionRecording||source.motionPresentation;
    const bool endpointMotion=explicitMotion&&old.valid&&
      source.motionRecording==old.source.recording&&source.motionPresentation==old.source.presentation&&
      source.recording>=old.source.recording&&source.presentation>=old.source.presentation;
    bool cut{};
    for (size_t i = 0; i < 16; ++i) {
      if (!std::isfinite(current[i]) || !std::isfinite(source.baseView[i]) ||
          !std::isfinite(source.projection[i]))
        throw std::invalid_argument("Nonfinite temporal camera");

      if(i/4!=2)
        cut |= std::abs(source.projection[i] - old.source.projection[i]) > .001f;
    }
    if(old.valid){

      const auto relative=gfd::multiply(source.baseView,gfd::inverse(old.source.baseView));
      const double distance2=double(relative[3])*relative[3]+
          double(relative[7])*relative[7]+double(relative[11])*relative[11];
      cut |= distance2>300.*300.;

      cut |= relative[0]+relative[5]+relative[10]<1.f;
    }
    const bool reset = !old.valid || (!same && !adjacent && !endpointMotion) ||
                       (explicitMotion&&!endpointMotion) || cut ||
                       source.camera != old.source.camera ||
                       source.generation != old.source.generation;
    return {reset ? current : old.viewProjection, reset, reset || same,
            old.sequence + 1, old.epoch + uint64_t(reset),
            source.sampleSequence?source.sampleSequence:old.sequence+1};
  }
  void commit(unsigned eye, const Source &source, const gfd::Rows &current,
              const Step &step) {
    if (eye >= 2 || step.sequence != eyes_[eye].sequence + 1)
      throw std::invalid_argument("Temporal history commit order");
    eyes_[eye] = {source, current, step.sequence, step.epoch, true};
  }
  void invalidate() {
    for (auto &eye : eyes_)
      eye.valid = false;
  }
  void invalidate(unsigned eye) {
    if(eye>=2)throw std::invalid_argument("Temporal eye index");
    eyes_[eye].valid=false;
  }

private:
  struct Eye {
    Source source;
    gfd::Rows viewProjection{gfd::identity()};
    uint64_t sequence{}, epoch{};
    bool valid{};
  };
  std::array<Eye, 2> eyes_{};
};
}
