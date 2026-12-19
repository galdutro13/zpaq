// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

// Only enable the intrinsics on the tested platform. The portable
// implementation is also used if the OS does not report the instruction set.
#if defined(__APPLE__) && defined(__clang__) && defined(__aarch64__) && \
    defined(__AARCH64EL__) && !defined(ZPAQ_PORTABLE)
#include <TargetConditionals.h>
#if TARGET_OS_OSX
#define ZPAQ_APPLE_ARM_CRYPTO
#include <arm_neon.h>
#include <cerrno>
#include <sys/sysctl.h>

namespace zpaq_detail {

inline bool armFeature(const char* name) {
  const int saved=errno;
  int enabled=0;
  size_t size=sizeof(enabled);
  const int result=sysctlbyname(name, &enabled, &size, nullptr, 0);
  errno=saved;
  return result==0 && size==sizeof(enabled) && enabled!=0;
}

}  // namespace zpaq_detail
#endif
#endif
