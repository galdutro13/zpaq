// Benchmark the private parser in its own translation unit. Do not link reader.o.
#include "archive/reader.cpp"
#include "archive/journal.h"
#include <algorithm>
#include <chrono>
#include <numeric>
#include <random>

#ifdef ZPAQ_COUNT_NEW
// This single-threaded diagnostic is built and run separately from the timer.
// Only count calls to scalar operator new, not malloc or process-wide RSS.
static size_t calls, requested;
void* operator new(size_t n) {
  ++calls;
  requested+=n;
  if (void* p=std::malloc(n ? n : 1)) return p;
  throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }
#endif

void libzpaq::error(const char* message) { throw std::runtime_error(message); }

using namespace zpaq;

int main(int argc, char** argv) {
  if (argc != 4 && argc != 5) return 2;
  const unsigned count = std::stoul(argv[1]);
  const unsigned width = std::stoul(argv[2]);
  if (!count || !width) return 2;
  const bool replace = std::stoi(argv[3]) != 0;
  constexpr int64_t date = 20200101000000LL;
  Options options;
  FileEntry entry;
  entry.date = date;
  entry.attr = 'u' + (0644 << 8);
  vector<unsigned> ids(width);
  std::iota(ids.begin(), ids.end(), 1);
  vector<unsigned> order(count);
  std::iota(order.begin(), order.end(), 0);
  const string layout = argc == 5 ? argv[4] : "sorted";
  if (layout == "renamed")  // Two lexicographically ordered prefixes exchanged.
    std::rotate(order.begin(), order.begin() + count/2, order.end());
  else if (layout == "reverse")
    std::reverse(order.begin(), order.end());
  else if (layout == "shuffled")
    std::shuffle(order.begin(), order.end(), std::mt19937(715));
  else if (layout != "sorted" && layout != "medium" &&
           layout != "long" && layout != "filtered") return 2;
  const bool filtered = layout == "filtered";
  // The CLI listing fixtures have 26-byte paths, just beyond libc++'s
  // small-string buffer. A growth policy may allocate more than needed.
  string prefix = "dir/file";
  if (layout == "medium") prefix = "data/listing-file-";
  if (filtered || layout == "long") prefix = "dir/long-directory-name/subdirectory/document-";
  if (filtered) options.onlyfiles.push_back(prefix + "000000??");
  StringBuffer contents;
  for (unsigned i : order)
    appendEntry(contents, prefix + itos(i, 8), entry, ids);

#ifdef ZPAQ_COUNT_NEW
  // Hash the actual input separately from both the timer and the allocator.
  libzpaq::SHA1 hash;
  hash.write(contents.c_str(), contents.size());
  const char* digest = hash.result();
  for (int i = 0; i < 20; ++i) printf("%02x", unsigned(libzpaq::U8(digest[i])));
#endif
  // Keep data generation, pre-existing entries and validation outside the timer.
  for (int pass = 0; pass < 4; ++pass) {
    ArchiveState state;
    unsigned files = 0;
    if (replace) {
      readIndex(options, state, contents, date, false, files);
      for (auto& item : state.entries) {
        item.second.date = 0;
        item.second.attr = 0;
        item.second.data = -1;
        item.second.size = -1;
        item.second.ptr.back() = 0;
      }
      files = 0;
    }
#ifdef ZPAQ_COUNT_NEW
    calls = requested = 0;
#else
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
#endif
    readIndex(options, state, contents, date, false, files);
#ifdef ZPAQ_COUNT_NEW
    if (pass == 3) printf(" %zu %zu\n", calls, requested);
#else
    const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start);
    if (pass == 3) printf("%lld\n", static_cast<long long>(ns.count()));
#endif
    const auto& version = state.versions.back();
    if (files != count || state.entries.size() != (filtered ? 100 : count) || version.lastdate != date
        || version.deletes || unsigned(version.updates) != count * (replace ? 2 : 1)) return 3;
    unsigned i = 0;
    for (const auto& item : state.entries) {
      if (item.first != prefix + itos(i++, 8) || item.second.ptr != ids
          || item.second.date != date || item.second.attr != entry.attr
          || item.second.size != 0 || item.second.data != 0) return 4;
    }
  }
}
