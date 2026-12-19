// Internal macOS arm64 publication interface. Not part of the public ZPAQ ABI.
#pragma once
#include "assembler.hpp"
#include <mutex>
#include <type_traits>

#if !defined(__APPLE__) || !defined(__aarch64__) || defined(__arm64e__) || !defined(NOJIT)
#error ZPAQ_JIT_A64 requires the macOS arm64 ABI and the x86 JIT disabled
#endif

namespace libzpaq::a64 {
struct Image {
  Byte* start = nullptr;
  int bytes = 0;
  int update = 0;  // COMP update entry, in bytes from start
  bool hit = false;
  explicit operator bool() const { return start != nullptr; }
};

struct PublishTimes {
  std::uint64_t copy = 0, protect = 0, synchronize = 0;  // ns, diagnostics only
};

// A failed request never produces an entry point. The deliberately unavailable
// policies exercise the same pre-publication exits used by real failures.
enum class Availability { normal, denied, reservationFailed };
enum class CopyMode { complete, interrupt };

class Arena {
 public:
  static constexpr size_t maxBytes = 8u << 20;
  explicit Arena(size_t limit = maxBytes, Availability mode = Availability::normal) noexcept;
  ~Arena();
  Arena(const Arena&) = delete;
  Arena& operator=(const Arena&) = delete;
  size_t reserved() const noexcept { return capacity; }
  size_t used() const;
  Image publish(const Words& words, int update = 0, PublishTimes* times = nullptr,
                CopyMode mode = CopyMode::complete);

 private:
  Byte* base = nullptr;
  size_t capacity = 0, cursor = 0;
  mutable std::mutex publication;
};

Arena& arena();

// Generated functions are ABI leaves, with no C++ unwinding through them.
// Clang's function sanitizer expects compiler metadata before the entry point.
// Keep all other sanitizer checks, including at every ordinary C++ call.
template <class Fn, class... Args>
[[clang::no_sanitize("function")]]
inline decltype(auto) invoke(const Byte* start, Args... args) noexcept {
  static_assert(std::is_pointer_v<Fn> && std::is_function_v<std::remove_pointer_t<Fn>>);
  return reinterpret_cast<Fn>(const_cast<Byte*>(start))(args...);
}
}  // namespace libzpaq::a64
