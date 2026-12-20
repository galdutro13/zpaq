// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "platform/system.h"
#include <CoreFoundation/CFString.h>
#include <dlfcn.h>
#include <memory>
#include <type_traits>

namespace zpaq {

// Loading CoreFoundation at process start adds work even to list and -test.
// Resolve the system's Unicode operations only on the first non-ASCII path.
class MacFilename {
  std::unique_ptr<void, decltype(&dlclose)> library{
    dlopen("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation",
           RTLD_LAZY | RTLD_LOCAL), dlclose};

  template<class Function> Function symbol(const char* name) const {
    auto address=library ? dlsym(library.get(), name) : nullptr;
    if (!address) error("cannot load system filename normalization");
    return reinterpret_cast<Function>(address);
  }
  decltype(&CFStringCreateWithCString) create=symbol<decltype(create)>("CFStringCreateWithCString");
  decltype(&CFStringCreateMutableCopy) copy=symbol<decltype(copy)>("CFStringCreateMutableCopy");
  decltype(&CFRelease) release=symbol<decltype(release)>("CFRelease");
  decltype(&CFStringLowercase) lower=symbol<decltype(lower)>("CFStringLowercase");
  decltype(&CFStringNormalize) normalize=symbol<decltype(normalize)>("CFStringNormalize");
  decltype(&CFStringGetLength) length=symbol<decltype(length)>("CFStringGetLength");
  decltype(&CFStringGetMaximumSizeForEncoding) capacity=
      symbol<decltype(capacity)>("CFStringGetMaximumSizeForEncoding");
  decltype(&CFStringGetCString) encode=symbol<decltype(encode)>("CFStringGetCString");

public:
  void apply(string& key, bool insensitive) const {
    auto source=create(nullptr, key.c_str(), kCFStringEncodingUTF8);
    if (!source) return;
    std::unique_ptr<std::remove_pointer_t<CFMutableStringRef>, decltype(release)>
        text(copy(nullptr, 0, source), release);
    release(source);
    if (!text) throw std::bad_alloc();
    if (insensitive) lower(text.get(), nullptr);
    normalize(text.get(), kCFStringNormalizationFormD);
    key.resize(capacity(length(text.get()), kCFStringEncodingUTF8)+1);
    if (!encode(text.get(), key.data(), key.size(), kCFStringEncodingUTF8))
      error("cannot normalize extraction destination");
    key.resize(strlen(key.c_str()));
  }
};

inline void normalizeDestination(string& key, bool insensitive) {
  if (std::ranges::any_of(key, [](unsigned char c) { return c>=128; })) {
    static const MacFilename unicode;
    unicode.apply(key, insensitive);
  }
  else if (insensitive) {
    for (auto& c : key) if (c>='A' && c<='Z') c+='a'-'A';
  }
}

}  // namespace zpaq
