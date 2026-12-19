// Included once, in jit.cpp. One registered write callback per executable.
#include "runtime.hpp"
#include <CoreFoundation/CoreFoundation.h>
#include <Security/SecTask.h>
#include <dlfcn.h>
#include <libkern/OSCacheControl.h>
#include <mach-o/dyld.h>
#include <mach-o/getsect.h>
#include <pthread.h>
#include <sys/mman.h>
#include <time.h>
#include <cstring>

namespace libzpaq::a64 {
namespace {
struct Request {
  Byte* base;
  size_t offset, limit;
  const Word* words;
  size_t count;
  CopyMode mode;
  PublishTimes* times;
};

thread_local const Request* pending = nullptr;

inline std::uint64_t ticks() noexcept {
  return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}

// No locks, user callbacks, exceptions or allocations in the write window.
// Only the synchronous request of this publishing thread can enter it.
int writeImage(void* context) noexcept {
  if (!context || context != pending) return 1;
  const Request& r = *pending;
  if (!r.base || !r.words || !r.count || r.offset % 64 || r.offset > r.limit ||
      r.limit > Arena::maxBytes || r.count > (r.limit - r.offset) / sizeof(Word))
    return 1;
  const auto before = r.times ? ticks() : 0;
  const bool stop = r.mode == CopyMode::interrupt;
  std::memcpy(r.base + r.offset, r.words, (stop ? r.count / 2 : r.count) * sizeof(Word));
  if (stop) std::memset(r.base + r.offset, 0, r.count * sizeof(Word));
  if (r.times) r.times->copy = ticks() - before;
  return stop ? 1 : 0;
}
// This constant is an OS-defined Mach-O record, exactly two pointers.
// A global ASan red zone here changes the runtime callback list itself.
// Keep instrumentation on the callback, all data copied and all callers.
__attribute__((no_sanitize("address"))) PTHREAD_JIT_WRITE_ALLOW_CALLBACKS_NP(writeImage);

// Late freezing belongs to the host. Calling the write API before that host
// freezes its list can terminate the process. Do not freeze it on its behalf.
// Soft-link the two system frameworks only on the first real JIT request.
bool hostPolicy() noexcept {
#ifdef ZPAQ_A64_DENY
  return false;
#else
  if (!pthread_jit_write_protect_supported_np()) return false;
  Dl_info location{};
  const auto* mainImage = _dyld_get_image_header(0);
  if (!dladdr(reinterpret_cast<void*>(writeImage), &location) || location.dli_fbase != mainImage)
    return false;  // host-loaded bundle
  unsigned long bytes = 0;
  const auto* list = getsectiondata(reinterpret_cast<const mach_header_64*>(mainImage),
                                    "__DATA_CONST", "__pth_jit_func", &bytes);
  pthread_jit_write_callback_t registered[2];
  if (!list || bytes != sizeof(registered)) return false;
  std::memcpy(registered, list, sizeof(registered));
  if (registered[0] != writeImage || registered[1]) return false;
  void* security =
      dlopen("/System/Library/Frameworks/Security.framework/Security", RTLD_LOCAL | RTLD_LAZY);
  if (!security) return false;
  struct Close {
    void* handle;
    ~Close() { dlclose(handle); }
  } closeOnExit{security};
  const auto taskFromSelf =
      reinterpret_cast<decltype(&SecTaskCreateFromSelf)>(dlsym(security, "SecTaskCreateFromSelf"));
  const auto entitlement = reinterpret_cast<decltype(&SecTaskCopyValueForEntitlement)>(
      dlsym(security, "SecTaskCopyValueForEntitlement"));
  const auto makeKey = reinterpret_cast<decltype(&CFStringCreateWithCString)>(
      dlsym(security, "CFStringCreateWithCString"));
  const auto release = reinterpret_cast<decltype(&CFRelease)>(dlsym(security, "CFRelease"));
  if (!taskFromSelf || !entitlement || !makeKey || !release) return false;
  const auto task = taskFromSelf(nullptr);
  if (!task) return false;
  auto key = makeKey(nullptr, "com.apple.security.cs.jit-write-allowlist-freeze-late",
                     kCFStringEncodingUTF8);
  CFErrorRef error = nullptr;
  CFTypeRef value = key ? entitlement(task, key, &error) : nullptr;
  const bool ok = key && !error && !value;
  if (value) release(value);
  if (error) release(error);
  if (key) release(key);
  release(task);
  return ok;
#endif
}
}  // namespace

Arena::Arena(size_t limit, Availability mode) noexcept {
  if (!limit || limit > maxBytes || mode == Availability::denied) return;
  if (__builtin_available(macOS 11.4, *)) {
    static const bool supported = hostPolicy();
    if (!supported || mode == Availability::reservationFailed) return;
    void* region = mmap(nullptr, limit, PROT_READ | PROT_WRITE | PROT_EXEC,
                        MAP_PRIVATE | MAP_ANON | MAP_JIT, -1, 0);
    if (region == MAP_FAILED) return;
    base = static_cast<Byte*>(region);
    capacity = limit;
  }
}
Arena::~Arena() {
  if (base) munmap(base, capacity);
}

size_t Arena::used() const {
  std::lock_guard lock(publication);
  return cursor;
}

Image Arena::publish(const Words& words, int update, PublishTimes* times, CopyMode mode) {
  if (times) *times = {};
  if (!base || pending || words.empty() || words.size() > capacity / 4 || update < 0 ||
      update % 4 || size_t(update) >= words.size() * 4)
    return {};
  if (__builtin_available(macOS 11.4, *)) {
    const size_t length = words.size() * sizeof(Word);
    const size_t aligned = (length + 63) & ~size_t(63);
    std::lock_guard lock(publication);
    if (aligned > capacity - cursor) return {};
    Request r{base, cursor, capacity, words.data(), words.size(), mode, times};
    const auto before = times ? ticks() : 0;
    pending = &r;
    const int result = pthread_jit_write_with_callback_np(writeImage, &r);
    pending = nullptr;
    if (result != 0) return {};  // RX again. No pointer, no cursor advance.
    const auto written = times ? ticks() : 0;
    Byte* start = base + cursor;
    sys_icache_invalidate(start, length);
    if (times) {
      times->protect = written - before - times->copy;
      times->synchronize = ticks() - written;
    }
    cursor += aligned;
    return {start, int(length), update, false};
  }
  return {};
}

Arena& arena() {
  // Generated functions can be used by clients with static storage duration.
  // The process releases this bounded region after the last static destructor.
  alignas(Arena) static std::byte storage[sizeof(Arena)];
  static Arena* const shared = ::new (storage) Arena;
  return *shared;
}
}  // namespace libzpaq::a64
