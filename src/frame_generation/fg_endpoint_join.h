#pragma once
#include "src/frame_generation/fg_native_history.h"
#include "src/renderer/shared/frame_replay.h"
#include <cstring>
#include <set>
#include <string>

namespace p5rvr {

struct FgEndpointJoin {
  struct Draw {
    FrameReplay::EndpointDraw snapshot;
    uint64_t object{};
    bool skinned{};
    uint64_t vertexContent{};
  };
  bool valid{};
  uint64_t nativeSequence{}, epoch{}, execution{}, list{};
  std::shared_ptr<const void> authority;
  std::string reason;
  std::vector<Draw> draws;
  static FgEndpointJoin
  resolve(const FgNativeHistory::Frame &native, uint64_t execution,
          uint64_t list, std::span<const FrameReplay::EndpointDraw> captured,
          uint64_t observedEpoch = 0) {
    FgEndpointJoin result;
    result.nativeSequence = native.nativeSequence;
    result.epoch = native.epoch;
    result.authority = native.authority;
    result.execution = execution;
    result.list = list;
    auto reject = [&](const char *reason) {
      result.reason = reason;
      result.draws.clear();
      return result;
    };
    if (!native.authority || !native.complete || !native.nativeSequence ||
        !execution || !list || captured.empty())
      return reject("Incomplete native execution or empty endpoint inputs");
    if (observedEpoch && native.epoch != observedEpoch)
      return reject("Snapshot execution belongs to a retired observer generation");
    std::map<uint64_t, const FgNativeHistory::Resolved *> observed;
    for (const auto &draw : native.draws)
      if (draw.execution == execution && draw.list == list) {
        if (!observed.emplace(draw.drawOrdinal, &draw).second)
          return reject("Duplicate native draw ordinal");
      }
    std::set<uint64_t> ordinals;
    std::set<UINT> operations;
    for (const auto &snapshot : captured) {
      if (!snapshot.nativeDrawOrdinal ||
          !ordinals.insert(snapshot.nativeDrawOrdinal).second ||
          !operations.insert(snapshot.operation).second)
        return reject("Duplicate or missing snapshot draw identity");
      const auto found = observed.find(snapshot.nativeDrawOrdinal);
      if (found == observed.end())
        return reject("Snapshot draw absent from exact native execution");
      const auto &draw = *found->second;
      if (!draw.match.object || !draw.vertexContent || !snapshot.geometry ||
          snapshot.modelBytes != 128 || !snapshot.drawPointCaptured)
        return reject("Unproven native object or snapshot model input");
      const bool skinned = snapshot.geometry->previousSlot != UINT32_MAX;
      if (skinned != draw.input.skinned ||
          std::memcmp(snapshot.model.data(), draw.input.current.data(), 64) ||
          std::memcmp(snapshot.model.data() + 16,
                      draw.input.nativePrevious.data(), 64))
        return reject("Snapshot model version or historical route differs from "
                      "native execution");
      result.draws.push_back(
          {snapshot, draw.match.object, skinned, draw.vertexContent});
    }
    result.valid = true;
    return result;
  }
};
}
