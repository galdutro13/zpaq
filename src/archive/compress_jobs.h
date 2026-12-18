// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "platform/threads.h"

namespace zpaq {

// One worker per slot, with a separate limit on active compressions. A
// single writer visits the slots in order, regardless of completion order.
struct CompressionSlot {
  enum class State { EMPTY, FULL, COMPRESSING, COMPRESSED, WRITING };
  State state = State::EMPTY;
  StringBuffer in, out;
  string filename, comment, method;
  Semaphore full, compressed;
};

class CompressJob {
  std::mutex mutex;
  vector<CompressionSlot> slots;  // fixed size for the lifetime of the workers
  size_t front = 0;
  libzpaq::Writer* out;
  Semaphore empty, compressors;
  ThreadGroup workers;

  void compress(size_t index);
  void writeBlocks();

public:
  vector<int> csize;  // compressed block sizes in archive order
  CompressJob(unsigned threads, libzpaq::Writer* output):
      slots(2*threads-1), out(output), empty(slots.size()), compressors(threads),
      workers(slots.size()+1) {}
  ~CompressJob();
  void start();
  void join() { workers.join(); }
  void write(StringBuffer& s, const char* filename, const string& method,
             const char* comment=nullptr);
};

}  // namespace zpaq
