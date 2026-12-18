// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include <bit>
#include <concepts>
#include <cstdint>
#include <cstring>

namespace zpaq_detail {

// Only the fixed-width words used by the format have multi-byte loads.
template<class T>
concept WireWord = std::same_as<T, std::uint16_t> ||
                   std::same_as<T, std::uint32_t> ||
                   std::same_as<T, std::uint64_t>;

// The caller supplies a complete word. Neither journal fields nor key or
// message buffers are required to be aligned for integer access.
template<WireWord T, std::endian Order>
  requires (Order==std::endian::little || Order==std::endian::big)
inline T loadWord(const void* source) noexcept {
  if constexpr (std::endian::native==std::endian::little ||
                std::endian::native==std::endian::big) {
    T value;
    std::memcpy(&value, source, sizeof(T));
    if constexpr (Order==std::endian::native) return value;
    else return std::byteswap(value);
  }
  else {
    const auto* p=static_cast<const unsigned char*>(source);
    T value=0;
    for (std::size_t i=0; i<sizeof(T); ++i)
      value|=T(p[Order==std::endian::little ? i : sizeof(T)-1-i])<<(i*8);
    return value;
  }
}

inline std::uint32_t loadBE32(const void* source) noexcept {
  return loadWord<std::uint32_t, std::endian::big>(source);
}

inline void storeBE32(std::uint32_t word, void* destination) noexcept {
  auto* p=static_cast<unsigned char*>(destination);
  p[0]=word>>24;
  p[1]=word>>16;
  p[2]=word>>8;
  p[3]=word;
}

}  // namespace zpaq_detail
