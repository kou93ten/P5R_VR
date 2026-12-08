#pragma once
#include "src/renderer/shared/vr_math.h"
#include <deque>
#include <limits>
#include <optional>

namespace p5rvr {

class FrameGenerationSchedule {
public:
  struct View {
    Pose pose;
    Fov fov;
  };
  struct Endpoint {
    uint64_t sequence{}, epoch{}, resolution{};
    int64_t time{}, period{};
    std::array<View, 2> views;
  };
  enum class Work { Real, Generate, HoldGenerated, HoldReal };
  static bool has_more_display_phases(Work work,uint32_t phase){return phase&&(work==Work::Generate||work==Work::HoldGenerated);}
  struct Plan {
    Work work{Work::Real};
    Endpoint render;
    uint32_t generatedIndex{};
  };
  void set_multiplier(uint32_t value) {
    require(!planning_ && value > 0, "FG multiplier configuration");
    multiplier_ = value;
    invalidate_state();
  }

  void allow_late_delivery(bool value){require(!planning_,"FG delivery configuration");lateDelivery_=value;invalidate_state();}

  void use_runtime_pacing(bool value){require(!planning_,"FG runtime pacing configuration");runtimePaced_=value;invalidate_state();}

  Plan begin(const Endpoint &current, const std::optional<Endpoint> &future,
             bool enabled = true, bool ordinaryStereo = true) {
    require(!planning_, "FG schedule plan already open");
    validate(current);
    bool futureValid = false;
    if (future) {
      try {
        validate(*future);
        futureValid = true;
      } catch (const std::invalid_argument &) {
      }
    }
    planning_ = true;
    current_ = current;
    plan_ = {Work::Real, current, 0};
    bypass_ = !enabled || !ordinaryStereo || multiplier_ == 1;
    if (bypass_) {
      invalidate_state();
      return plan_;
    }
    if (!pending_.empty()) {
      const auto &next = pending_.front();
      if (compatible(next.render, current) &&
          (close_time(next.render.time, current.time, current.period / 4)||
           (runtimePaced_&&image_due(next.render,current))||
           (lateDelivery_&&std::abs(static_cast<long double>(next.render.time)-current.time)<250000000))) {
        plan_ = next;
        return plan_;
      }
      invalidate_state();
    }
    const long double ahead =
        static_cast<long double>(current.period) * (multiplier_ - 1);
    if (previous_ && futureValid && compatible(*previous_, current) &&
        compatible(current, *future) &&
        (previous_->sequence + 1 == current.sequence||(runtimePaced_&&previous_->sequence<current.sequence)) &&
        future->sequence == current.sequence &&
        (close_time(current.time - previous_->time, current.period,current.period / 4)||
         (runtimePaced_&&current.time>previous_->time)||
         (lateDelivery_&&current.time>previous_->time&&current.time-previous_->time<250000000)) &&
        std::abs(static_cast<long double>(future->time - current.time) -
                 ahead) <= current.period / 4 &&
        (lateDelivery_||(runtimePaced_&&interpolate(*previous_,*future,1,multiplier_).time<=current.time+1000)||close_time(interpolate(*previous_, *future, 1, multiplier_).time,
             current.time, current.period / 4)))
      plan_ = {Work::Generate, *future, 1};
    else
      previous_.reset();
    return plan_;
  }
  Endpoint complete(bool generated) {
    require(planning_, "FG schedule completion without plan");
    planning_ = false;
    if (plan_.work == Work::HoldGenerated || plan_.work == Work::HoldReal) {
      auto result = plan_.render;
      result.sequence = current_.sequence;
      pending_.pop_front();
      if (plan_.work == Work::HoldReal)
        previous_ = result;
      return result;
    }
    if (plan_.work == Work::Generate && generated) {
      sourceInterval_=plan_.render.time-previous_->time;
      auto result = interpolate(*previous_, plan_.render, 1, multiplier_);
      for (uint32_t index = 2; index < multiplier_; ++index)
        pending_.push_back(
            {Work::HoldGenerated,
             interpolate(*previous_, plan_.render, index, multiplier_), index});
      pending_.push_back({Work::HoldReal, plan_.render, 0});
      previous_.reset();
      result.sequence = current_.sequence;
      return result;
    }
    if (plan_.work == Work::Generate) {
      invalidate_state();
      return plan_.render;
    }
    if (!bypass_)
      previous_ = plan_.render;
    return plan_.render;
  }
  void invalidate() {
    require(!planning_, "FG invalidate during open plan");
    invalidate_state();
  }
  static Endpoint interpolate(const Endpoint &a, const Endpoint &b,
                              uint32_t index = 1, uint32_t total = 2) {
    validate(a);
    validate(b);
    require(compatible(a, b), "FG endpoint coordinate systems differ");
    require(b.time > a.time, "FG endpoint time order");
    require(total > 1 && index > 0 && index < total, "FG interpolation phase");
    const double alpha = double(index) / total;
    Endpoint result = b;
    result.time = a.time + int64_t(static_cast<long double>(b.time - a.time) *
                                   index / total);
    for (unsigned eye = 0; eye < 2; ++eye) {
      auto q0 = a.views[eye].pose.orientation,
           q1 = b.views[eye].pose.orientation;
      float dot = 0;
      for (unsigned i = 0; i < 4; ++i)
        dot += q0[i] * q1[i];
      if (dot < 0)
        for (auto &v : q1)
          v = -v;
      const double angle = std::acos(std::clamp(double(std::abs(dot)), 0., 1.));
      const auto sine = std::sin(angle);
      const auto weight0 = sine > 1e-6 ? std::sin((1 - alpha) * angle) / sine
                                       : 1 - alpha,
                 weight1 = sine > 1e-6 ? std::sin(alpha * angle) / sine : alpha;
      float norm = 0;
      for (unsigned i = 0; i < 4; ++i) {
        const auto v = float(q0[i] * weight0 + q1[i] * weight1);
        result.views[eye].pose.orientation[i] = v;
        norm += v * v;
      }
      require(norm > 1e-10f, "FG midpoint orientation");
      norm = 1 / std::sqrt(norm);
      for (auto &v : result.views[eye].pose.orientation)
        v *= norm;
      for (unsigned i = 0; i < 3; ++i)
        result.views[eye].pose.position[i] =
            float(a.views[eye].pose.position[i] * (1 - alpha) +
                  b.views[eye].pose.position[i] * alpha);
    }
    return result;
  }

private:
  bool image_due(const Endpoint& image,const Endpoint& current)const{
    const auto age=static_cast<long double>(current.time)-image.time;
    return age>=-1000&&age<=std::max(static_cast<long double>(current.period)*multiplier_,static_cast<long double>(sourceInterval_));
  }
  static void require(bool ok, const char *text) {
    if (!ok)
      throw std::invalid_argument(text);
  }
  static bool close_time(int64_t a, int64_t b, int64_t tolerance) {
    return std::abs(static_cast<long double>(a) - b) <= tolerance;
  }
  static int64_t midpoint_time(int64_t a, int64_t b) { return a + (b - a) / 2; }
  static void validate(const Endpoint &e) {
    require(e.sequence && e.time > 0 && e.period > 0 && e.period < 1000000000,
            "FG endpoint clock");
    for (const auto &view : e.views) {
      float norm = 0;
      for (auto f : view.pose.orientation) {
        require(std::isfinite(f), "FG nonfinite orientation");
        norm += f * f;
      }
      require(std::abs(norm - 1) < .002f, "FG non-unit orientation");
      for (auto f : view.pose.position)
        require(std::isfinite(f), "FG nonfinite position");
      (void)projection(view.fov, .1f, 100.f, DepthRange::D3D);
    }
  }
  static bool compatible(const Endpoint &a, const Endpoint &b) {
    if (a.epoch != b.epoch || a.resolution != b.resolution ||
        !close_time(a.period, b.period, std::max<int64_t>(1000,a.period / 1000)))
      return false;
    for (unsigned eye = 0; eye < 2; ++eye) {
      const auto &f = a.views[eye].fov;
      const auto &g = b.views[eye].fov;
      if (std::abs(f.left - g.left) > .0001f ||
          std::abs(f.right - g.right) > .0001f ||
          std::abs(f.up - g.up) > .0001f || std::abs(f.down - g.down) > .0001f)
        return false;
    }
    return true;
  }
  void invalidate_state() {
    pending_.clear();
    previous_.reset();
    sourceInterval_=0;
  }
  bool planning_{}, bypass_{},lateDelivery_{},runtimePaced_{};
  uint32_t multiplier_{2};
  int64_t sourceInterval_{};
  Plan plan_;
  Endpoint current_;
  std::optional<Endpoint> previous_;
  std::deque<Plan> pending_;
};
}
