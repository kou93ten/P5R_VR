#pragma once
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <map>
#include <set>
#include <span>
#include <stdexcept>
#include <vector>

namespace p5rvr {

class FgObjectHistory {
public:
  using Matrix = std::array<float, 16>;

  using Geometry = std::array<uint64_t, 8>;
  struct Input {
    Geometry geometry{};
    Matrix current{}, nativePrevious{};

    uint64_t previousWorldStream{};

    uint64_t currentWorldStream{};
    bool skinned{}, streamIdentityVerified{};
  };
  struct Match {
    uint64_t object{};
    bool continued{};
  };
  std::vector<Match> advance(uint64_t nativeSequence, uint64_t epoch,
                             std::span<const Input> inputs) {
    if (!nativeSequence)
      throw std::invalid_argument("FG native recording identity");
    const bool adjacent = valid_ && sequence_ != UINT64_MAX &&
                          nativeSequence == sequence_ + 1 && epoch == epoch_;
    if (!adjacent)
      previous_.clear();
    struct Proposal {
      Signature signature;
      Key current;
      uint64_t candidate{};
    };
    std::vector<Proposal> proposals;
    proposals.reserve(inputs.size());
    std::map<uint64_t, std::set<Signature>> destinations;
    std::map<Key, std::set<Bits>> skinModels;
    std::vector<bool> accepted;
    accepted.reserve(inputs.size());
    for (const auto &input : inputs) {
      Signature signature;
      signature.current = bits(input.current);

      signature.previous = input.skinned ? Bits{} : bits(input.nativePrevious);
      signature.previousStream = input.skinned ? input.previousWorldStream : 0;
      signature.key = {input.geometry,
                       input.skinned ? input.currentWorldStream : 0,
                       input.skinned,
                       {}};
      bool okay = affine(input.current) && input.geometry != Geometry{} &&
                  (input.skinned ? (input.streamIdentityVerified &&
                                    input.previousWorldStream != 0 &&
                                    input.currentWorldStream != 0)
                                 : affine(input.nativePrevious));
      Key current = signature.key, old = signature.key;
      if (input.skinned)
        old.stream = input.previousWorldStream;
      if (!input.skinned) {
        current.model = signature.current;
        old.model = signature.previous;
      }
      uint64_t candidate{};
      if (okay && adjacent)
        if (auto found = previous_.find(old);
            found != previous_.end() && found->second.size() == 1)
          candidate = *found->second.begin();
      if (candidate)
        destinations[candidate].insert(signature);
      if (okay && input.skinned)
        skinModels[current].insert(signature.current);
      proposals.push_back({signature, current, candidate});
      accepted.push_back(okay);
    }
    std::map<Key, std::set<uint64_t>> next;
    std::map<Signature, Match> assigned;
    std::vector<Match> result;
    result.reserve(inputs.size());
    for (size_t i = 0; i < proposals.size(); ++i) {
      const auto &proposal = proposals[i];
      if (!accepted[i]) {
        result.push_back({});
        continue;
      }
      auto found = assigned.find(proposal.signature);
      if (found != assigned.end()) {
        result.push_back(found->second);
        continue;
      }
      auto object = proposal.candidate;

      if (object && destinations[object].size() != 1)
        object = 0;
      const bool skinAmbiguous =
          proposal.current.skinned && skinModels[proposal.current].size() != 1;
      if (skinAmbiguous)
        object = 0;
      Match match{object, object != 0};
      if (!object) {
        if (nextObject_ == UINT64_MAX)
          throw std::overflow_error("FG object token exhaustion");
        match.object = ++nextObject_;
      }
      assigned.emplace(proposal.signature, match);
      result.push_back(match);
      next[proposal.current].insert(match.object);
    }
    previous_ = std::move(next);
    sequence_ = nativeSequence;
    epoch_ = epoch;
    valid_ = true;
    return result;
  }
  void invalidate() {
    previous_.clear();
    valid_ = false;
  }

private:
  using Bits = std::array<uint32_t, 16>;
  struct Key {
    Geometry geometry;
    uint64_t stream{};
    bool skinned{};
    Bits model{};
    auto operator<=>(const Key &) const = default;
  };
  struct Signature {
    Key key;
    Bits current{}, previous{};
    uint64_t previousStream{};
    auto operator<=>(const Signature &) const = default;
  };
  static Bits bits(const Matrix &matrix) {
    Bits result;
    for (size_t i = 0; i < 16; ++i)
      result[i] = matrix[i] == 0 ? 0 : std::bit_cast<uint32_t>(matrix[i]);
    return result;
  }
  static bool affine(const Matrix &matrix) {
    for (auto value : matrix)
      if (!std::isfinite(value))
        return false;
    return matrix[12] == 0 && matrix[13] == 0 && matrix[14] == 0 &&
           matrix[15] == 1;
  }
  std::map<Key, std::set<uint64_t>> previous_;
  uint64_t nextObject_{}, sequence_{}, epoch_{};
  bool valid_{};
};
}
