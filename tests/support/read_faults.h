// Inject a real stdio error in a single synthetic input on macOS/BSD.
#pragma once
#include "platform/system.h"
#include <cerrno>
#include <cstdio>
#include <cstring>

namespace zpaq {
namespace read_test {
struct Input { int left; };
inline int read(void* cookie, char* dest, int n) {
  auto& input=*static_cast<Input*>(cookie);
  if (!input.left) {
    errno=EIO;
    return -1;
  }
  int count=std::min(input.left, n);
  std::memset(dest, 'a', count);
  input.left-=count;
  return count;
}
inline int finish(void* cookie) { delete static_cast<Input*>(cookie); return 0; }
}
inline FILE* fopen(const char* file, const char* mode) {
  const char* stop=std::getenv("ZPAQ_TEST_IO_AFTER");
  if (stop && !std::strcmp(file, "partial") && !std::strcmp(mode, "rb"))
    return funopen(new read_test::Input{std::atoi(stop)}, read_test::read, nullptr,
                   nullptr, read_test::finish);
  return std::fopen(file, mode);
}
}
