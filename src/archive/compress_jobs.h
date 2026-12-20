// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "platform/threads.h"
#include <exception>

namespace zpaq {

// One slot per requested compressor bounds both concurrency and retained
// buffers. The writer visits slots in order, regardless of completion order.
struct CompressionSlot {
  enum class State { EMPTY, FULL, COMPRESSING, COMPRESSED, WRITING };
  State state = State::EMPTY;
  bool started = false;  // only the producer starts workers
  StringBuffer in, out;
  string filename, comment, method;
  Semaphore full, compressed;
};

class CompressJob {
  std::mutex mutex;
  vector<CompressionSlot> slots;  // fixed size for the lifetime of the workers
  size_t front = 0;
  libzpaq::Writer* out;
  Semaphore empty;
  std::exception_ptr failure;
  ThreadGroup workers;

  void compress(size_t index);
  void writeBlocks();
  void cancel();
  void fail(std::exception_ptr reason);

public:
  struct CompressionError {};
  vector<int> csize;  // compressed block sizes in archive order
  CompressJob(unsigned threads, libzpaq::Writer* output):
      slots(threads), out(output), empty(threads),
      workers(slots.size()+1) {}
  ~CompressJob();
  void join() {
    workers.join();
    if (failure) std::rethrow_exception(failure);
  }
  void write(StringBuffer& s, const char* filename, const string& method,
             const char* comment=nullptr, bool prepare=false);
};

}  // namespace zpaq
