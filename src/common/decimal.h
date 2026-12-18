// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include <cassert>
#include <charconv>
#include <cstdint>
#include <limits>
#include <string>

namespace zpaq_detail {

// Minimum decimal width for archive names and generated ZPAQL source.
inline std::string decimal(std::int64_t value, int width) {
  assert(value>=0 && width>=0);
  if (value==0 && width==0) return {};
  if (value<0) {
    // Invalid custom methods can produce a negative context size. Keep
    // the original tokens (e.g. '/' for -1) in the compiler diagnostic.
    std::string tokens;
    for (; value || width>0; value/=10, --width)
      tokens.insert(tokens.begin(), char('0'+value%10));
    return tokens;
  }
  char digits[std::numeric_limits<std::int64_t>::digits10+1];
  const auto [end, ec]=std::to_chars(digits, digits+sizeof(digits), value);
  assert(ec==std::errc{});
  const int length=int(end-digits);
  if (width<=length) return {digits, end};
  std::string result(width-length, '0');
  result.append(digits, length);
  return result;
}

}  // namespace zpaq_detail
