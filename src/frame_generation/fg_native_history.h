#pragma once
#include "src/frame_generation/fg_object_history.h"
#include <limits>
#include <memory>
#include <variant>

namespace p5rvr {

class FgNativeHistory {
public:
  struct Resource {
    uint64_t id{};
    std::shared_ptr<void> lifetime;
  };
  struct Draw {

    FgObjectHistory::Geometry geometry{};
    FgObjectHistory::Matrix current{}, nativePrevious{};
    Resource vertices, indices, previousWorld;
    uint64_t currentStreamRange{}, previousStreamRange{};
    uint64_t drawOrdinal{};
    bool skinned{}, worldStreamVerified{};
  };
  struct Resolved {
    uint64_t execution{}, list{}, drawOrdinal{};
    FgObjectHistory::Input input;
    FgObjectHistory::Match match;
    uint64_t vertexContent{}, indexContent{};
  };
  struct Frame {
    uint64_t nativeSequence{}, epoch{};
    bool complete{};
    std::vector<Resolved> draws;
    std::shared_ptr<const void> authority;
  };
  explicit FgNativeHistory(uint64_t budgetBytes) : budget_(budgetBytes) {
    if (budget_ < sizeof(Command))
      throw std::invalid_argument("FG native history byte budget");
  }
  void begin(uint64_t context) {
    require(context != 0, "FG native context identity");
    if (auto found = recording_.find(context); found != recording_.end())
      release_commands(found->second);
    if (!recording_.contains(context))
      space(nodeBytes);
    recording_[context] = {};
  }
  void draw(uint64_t context, Draw value) {
    require(value.vertices.id && value.vertices.lifetime &&
                (!value.indices.id || value.indices.lifetime) &&
                (!value.previousWorld.id || value.previousWorld.lifetime),
            "FG draw resource lifetime");
    append(context, Command{std::move(value)});
  }

  void write(uint64_t context, Resource resource) {
    require(resource.id && resource.lifetime, "FG write resource lifetime");
    append(context, Command{std::move(resource)});
  }

  void copy(uint64_t context, Resource destination, Resource source) {
    require(destination.id && destination.lifetime && source.id &&
                source.lifetime,
            "FG native copy lifetimes");
    append(context, Command{Copy{std::move(destination), std::move(source)}});
  }
  void immediate_copy(const Resource &destination, const Resource &source) {
    require(destination.id && destination.lifetime && source.id &&
                source.lifetime,
            "FG native immediate copy lifetimes");
    assign_copy(destination.id, source.id);
  }
  void unknown(uint64_t context) { append(context, Command{Unknown{}}); }
  void finish(uint64_t context, uint64_t list, std::shared_ptr<void> lifetime) {
    require(list && lifetime, "FG native list lifetime");
    auto recording = recording_.find(context);
    require(recording != recording_.end(), "FG native finish without begin");
    if (auto found = lists_.find(list); found != lists_.end()) {

      throw std::invalid_argument("FG native command-list identity reused");
    }
    space(nodeBytes);
    lists_.emplace(list,
                   List{std::move(lifetime), std::move(recording->second)});
    recording_.erase(recording);
  }
  void discard(uint64_t context) {
    if (auto found = recording_.find(context); found != recording_.end()) {
      release_commands(found->second);
      recording_.erase(found);
    }
  }
  void retire_list(uint64_t list) {
    if (auto found = lists_.find(list); found != lists_.end()) {
      release_commands(found->second.commands);
      lists_.erase(found);
    }
  }
  void execute(uint64_t list) {
    require(execution_ != UINT64_MAX, "FG execution identity exhaustion");
    const auto serial = ++execution_;
    auto found = lists_.find(list);
    if (found == lists_.end()) {

      complete_ = false;
      invalidate_contents();
      return;
    }
    for (const auto &command : found->second.commands) {
      if (const auto *resource = std::get_if<Resource>(&command)) {
        bump(resource->id);
      } else if (const auto *copy = std::get_if<Copy>(&command)) {
        assign_copy(copy->destination.id, copy->source.id);
      } else if (const auto *draw = std::get_if<Draw>(&command)) {
        historyRows_ = std::max(historyRows_, uint64_t(frame_.size() + 1));
        grow(frame_);
        for (auto id :
             {draw->vertices.id, draw->indices.id, draw->previousWorld.id})
          if (id && !usedResources_.contains(id)) {
            space(nodeBytes);
            usedResources_.insert(id);
          }
        FgObjectHistory::Input input;
        input.current = draw->current;
        input.nativePrevious = draw->nativePrevious;
        input.skinned = draw->skinned;

        GeometryKey key{draw->geometry,
                        draw->skinned ? 0 : draw->vertices.id,
                        draw->skinned ? 0 : version(draw->vertices.id),
                        draw->indices.id,
                        draw->indices.id ? version(draw->indices.id) : 0,
                        contentEpoch_};
        input.geometry[0] = intern(geometries_, key);
        if (draw->skinned) {
          input.streamIdentityVerified = draw->worldStreamVerified &&
                                         draw->previousWorld.id &&
                                         draw->previousWorld.lifetime;
          input.currentWorldStream = intern(
              streams_, StreamKey{version(draw->vertices.id),
                                  draw->currentStreamRange, contentEpoch_});
          if (input.streamIdentityVerified)
            input.previousWorldStream = intern(
                streams_, StreamKey{version(draw->previousWorld.id),
                                    draw->previousStreamRange, contentEpoch_});
        }
        Resolved resolved{serial, list, draw->drawOrdinal, input, {}};
        resolved.vertexContent = version(draw->vertices.id);
        resolved.indexContent =
            draw->indices.id ? version(draw->indices.id) : 0;
        frame_.push_back(std::move(resolved));
      } else {
        complete_ = false;
        invalidate_contents();
      }
    }
  }

  void immediate_write(const Resource &resource) {
    require(resource.id && resource.lifetime, "FG immediate write lifetime");
    bump(resource.id);
  }
  Frame present(uint64_t nativeSequence, uint64_t epoch) {
    require(nativeSequence != 0, "FG native Present identity");
    const bool consecutive =
        !lastSequence_ ||
        (lastSequence_ != UINT64_MAX && nativeSequence == lastSequence_ + 1 &&
         epoch == epoch_);
    Frame result{nativeSequence, epoch, complete_ && consecutive, {}};
    result.authority = authority_;
    result.draws.swap(frame_);
    if (result.complete) {
      std::vector<FgObjectHistory::Input> inputs;
      inputs.reserve(result.draws.size());
      for (const auto &draw : result.draws)
        inputs.push_back(draw.input);
      const auto matches = history_.advance(nativeSequence, epoch, inputs);
      for (size_t i = 0; i < matches.size(); ++i)
        result.draws[i].match = matches[i];
    } else
      history_.invalidate();

    std::set<uint64_t> geometryIds, streamIds;
    for (const auto &draw : result.draws) {
      geometryIds.insert(draw.input.geometry[0]);
      if (draw.input.currentWorldStream)
        streamIds.insert(draw.input.currentWorldStream);
    }
    std::erase_if(geometries_, [&](const auto &item) {
      return !geometryIds.contains(item.second);
    });
    std::erase_if(streams_, [&](const auto &item) {
      return !streamIds.contains(item.second);
    });
    std::erase_if(versions_, [&](const auto &item) {
      return !usedResources_.contains(item.first);
    });
    usedResources_.clear();
    historyRows_ = result.draws.size();
    lastSequence_ = nativeSequence;
    epoch_ = epoch;
    complete_ = true;
    return result;
  }
  uint64_t execution_serial() const { return execution_; }
  uint64_t retained_command_bytes() const { return commandBytes_; }

  uint64_t estimated_bytes() const {
    uint64_t result =
        sizeof(*this) + frame_.capacity() * sizeof(Resolved) +
        (recording_.size() + lists_.size() + usedResources_.size() +
         versions_.size()) *
            nodeBytes +
        geometries_.size() * (sizeof(GeometryKey) + nodeBytes) +
        streams_.size() * (sizeof(StreamKey) + nodeBytes) +
        historyRows_ * 8 * (sizeof(FgObjectHistory::Input) + nodeBytes);
    for (const auto &[_, commands] : recording_)
      result += commands.capacity() * sizeof(Command);
    for (const auto &[_, list] : lists_)
      result += list.commands.capacity() * sizeof(Command);
    return result;
  }

private:
  struct Unknown {};
  struct Copy {
    Resource destination, source;
  };
  using Command = std::variant<Draw, Resource, Copy, Unknown>;
  struct List {
    std::shared_ptr<void> lifetime;
    std::vector<Command> commands;
  };
  struct GeometryKey {
    FgObjectHistory::Geometry geometry;
    uint64_t vertices{}, vertexVersion{}, indices{}, indexVersion{}, epoch{};
    auto operator<=>(const GeometryKey &) const = default;
  };
  struct StreamKey {
    uint64_t content{}, range{}, epoch{};
    auto operator<=>(const StreamKey &) const = default;
  };
  static void require(bool good, const char *reason) {
    if (!good)
      throw std::invalid_argument(reason);
  }
  void append(uint64_t context, Command command) {
    auto found = recording_.find(context);
    require(found != recording_.end(), "FG native command without begin");
    grow(found->second);
    found->second.push_back(std::move(command));
    commandBytes_ += sizeof(Command);
  }
  void release_commands(const std::vector<Command> &commands) {
    commandBytes_ -= commands.size() * sizeof(Command);
  }
  uint64_t fresh_content() {
    require(nextIdentity_ != UINT64_MAX,
            "FG native content identity exhaustion");
    return ++nextIdentity_;
  }
  uint64_t version(uint64_t id) {
    if (auto found = versions_.find(id); found != versions_.end())
      return found->second;
    space(nodeBytes);
    const auto content = fresh_content();
    versions_.emplace(id, content);
    return content;
  }
  void bump(uint64_t id) {
    if (!versions_.contains(id))
      space(nodeBytes);
    versions_[id] = fresh_content();
  }
  void assign_copy(uint64_t destination, uint64_t source) {
    const auto content = version(source);
    if (!versions_.contains(destination))
      space(nodeBytes);
    versions_[destination] = content;
  }
  void invalidate_contents() {
    require(contentEpoch_ != UINT64_MAX, "FG native content epoch exhaustion");
    ++contentEpoch_;
    versions_.clear();
    geometries_.clear();
    streams_.clear();
    history_.invalidate();
  }
  template <class Map, class Key> uint64_t intern(Map &values, const Key &key) {
    if (auto found = values.find(key); found != values.end())
      return found->second;
    space(sizeof(Key) + nodeBytes);
    require(nextIdentity_ != UINT64_MAX, "FG native identity exhaustion");
    const auto id = ++nextIdentity_;
    values.emplace(key, id);
    return id;
  }
  inline static constexpr uint64_t nodeBytes = 128;
  void space(uint64_t extra) {
    const auto used = estimated_bytes();
    if (used > budget_ || extra > budget_ - used) {
      complete_ = false;
      history_.invalidate();
      throw std::length_error("FG native history memory budget");
    }
  }
  template <class Value> void grow(std::vector<Value> &values) {
    if (values.size() < values.capacity())
      return;
    const auto next = std::max<size_t>(1, values.capacity() * 2);
    space((next - values.capacity()) * sizeof(Value));
    values.reserve(next);
  }
  std::set<uint64_t> usedResources_;
  uint64_t historyRows_{};
  uint64_t budget_{}, commandBytes_{}, execution_{}, nextIdentity_{},
      contentEpoch_{}, lastSequence_{}, epoch_{};
  bool complete_{true};
  std::shared_ptr<const void> authority_{std::make_shared<int>(0)};
  FgObjectHistory history_;
  std::map<uint64_t, std::vector<Command>> recording_;
  std::map<uint64_t, List> lists_;
  std::map<uint64_t, uint64_t> versions_;
  std::map<GeometryKey, uint64_t> geometries_;
  std::map<StreamKey, uint64_t> streams_;
  std::vector<Resolved> frame_;
};
}
