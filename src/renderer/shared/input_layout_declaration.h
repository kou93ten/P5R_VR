#pragma once
#include "src/renderer/shared/vertex_fetch.h"
#include <span>

namespace p5rvr {
inline constexpr GUID inputLayoutDeclarationGuid{
    0x391718c4,
    0x7de8,
    0x4d6d,
    {0x9a, 0x42, 0xa1, 0x31, 0x82, 0x61, 0x6e, 0x77}};

struct InputLayoutDeclaration {
  struct Element {
    std::array<char, 256> semantic{};
    uint32_t semanticIndex{}, format{}, slot{}, declaredOffset{}, offset{},
        classification{}, step{};
  };
  uint64_t magic{0x503552494c444331ull};
  uint32_t complete{}, runtimeEntry{}, count{};
  std::array<unsigned char, 32> shaderHash{}, signatureHash{};
  std::array<Element, 32> elements{};
};
using LayoutRead = bool (*)(void *, const void *, size_t);
inline InputLayoutDeclaration
input_layout_declaration(std::span<const D3D11_INPUT_ELEMENT_DESC> inputs,
                         LayoutRead read) {
  InputLayoutDeclaration result;
  if (inputs.size() > result.elements.size() || !read)
    return result;
  std::array<uint64_t, 32> next{};
  for (size_t i = 0; i < inputs.size(); ++i) {
    const auto &src = inputs[i];
    auto &dst = result.elements[i];
    const auto size = vertex_format_size(src.Format);
    if (!src.SemanticName || src.InputSlot >= 32 || !size ||
        src.InputSlotClass > D3D11_INPUT_PER_INSTANCE_DATA ||
        (src.InputSlotClass == D3D11_INPUT_PER_VERTEX_DATA &&
         src.InstanceDataStepRate))
      return InputLayoutDeclaration{};
    bool terminated = false;
    for (size_t j = 0; j < dst.semantic.size(); ++j) {
      if (!read(&dst.semantic[j], src.SemanticName + j, 1))
        return InputLayoutDeclaration{};
      if (!dst.semantic[j]) {
        terminated = j != 0;
        break;
      }
    }
    if (!terminated)
      return InputLayoutDeclaration{};
    const auto alignment = std::min(size, 4u);
    const uint64_t offset =
        src.AlignedByteOffset == D3D11_APPEND_ALIGNED_ELEMENT
            ? (next[src.InputSlot] + alignment - 1) & ~uint64_t(alignment - 1)
            : src.AlignedByteOffset;
    if (offset + size > UINT32_MAX)
      return InputLayoutDeclaration{};
    dst.semanticIndex = src.SemanticIndex;
    dst.format = src.Format;
    dst.slot = src.InputSlot;
    dst.declaredOffset = src.AlignedByteOffset;
    dst.offset = UINT(offset);
    dst.classification = src.InputSlotClass;
    dst.step = src.InstanceDataStepRate;
    next[src.InputSlot] = offset + size;
  }
  result.count = UINT(inputs.size());
  result.complete = 1;
  return result;
}
}
