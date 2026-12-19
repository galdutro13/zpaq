// Pure preflight for COMP. It does not allocate the tables described by the header.
#pragma once
#include "libzpaq.h"
#include "assembler.hpp"
#include <array>
#include <span>

namespace libzpaq::a64 {
using ModelBytes = std::span<const Byte>;
enum class ModelIssue { none, structure, component, dependency, dimension, backendWidth, limits };
struct ModelPlan {
  static constexpr size_t maxHeader = 2 + 255 * 6;
  std::array<std::uint16_t, 255> offsets{};
  Word count = 0;
  std::uint64_t tableBytes = 0;
  bool history = false;
  ModelIssue issue = ModelIssue::none;
  explicit operator bool() const { return issue == ModelIssue::none; }
  explicit ModelPlan(ModelBytes code) : issue(scan(code)) {}

 private:
  ModelIssue scan(ModelBytes code) {
    using M = ModelIssue;
    if (code.size() < 2 || code.size() > maxHeader || !code.front() || code.back())
      return M::structure;
    count = code.front();
    size_t pos = 1;
    bool wide = false;
    for (Word i = 0; i < count; ++i) {
      if (pos >= code.size() - 1) return M::structure;
      const Byte* p = code.data() + pos;
      offsets[i] = std::uint16_t(pos);
      const Word type = p[0];
      if (!type || type > SSE || compsize[type] < 2) return M::component;
      pos += compsize[type];
      if (pos > code.size() - 1) return M::structure;
      if (type != CONS && type != AVG && p[1] > 32) return M::dimension;
      const std::uint64_t contexts = (type == CONS || type == AVG) ? 0 : std::uint64_t(1) << p[1];
      switch (type) {
        case CONS:
          break;
        case CM:
          tableBytes += contexts * 4;
          break;
        case ICM:
        case ISSE:
          if (type == ICM && p[1] > 26) return M::dimension;
          if (type == ISSE && p[2] >= i) return M::dependency;
          wide |= p[1] > 26;
          history = true;
          tableBytes += 64 * contexts + (type == ICM ? 1024 : 2048);
          break;
        case MATCH:
          if (p[2] > 32) return M::dimension;
          // The interpreter uses a signed shift to form the ring mask.
          wide |= p[2] > 30;
          tableBytes += 4 * contexts + (std::uint64_t(1) << p[2]);
          break;
        case AVG:
          if (p[1] >= i || p[2] >= i) return M::dependency;
          break;
        case MIX2:
        case MIX:
          if (p[2] >= i || (type == MIX ? (!p[3] || p[3] > i - p[2]) : p[3] >= i))
            return M::dependency;
          tableBytes += contexts * (type == MIX ? 4 * p[3] : 2);
          break;
        case SSE:
          if (p[2] >= i) return M::dependency;
          if (p[3] > p[4] * 4) return M::limits;
          wide |= p[1] > 27;
          tableBytes += 128 * contexts;
          break;
        default:
          return M::component;
      }
    }
    if (pos != code.size() - 1) return M::structure;
    return wide ? M::backendWidth : M::none;
  }
};
}  // namespace libzpaq::a64
