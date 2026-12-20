// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "archive/compress_jobs.h"
#if defined(ZPAQ_JIT_A64) && defined(ZPAQ_NATIVE_A64)
#include "libzpaq/aarch64/options.hpp"
#include "libzpaq/aarch64/runtime.hpp"
#endif

namespace zpaq {

using SlotState = CompressionSlot::State;

CompressJob::~CompressJob() {
  // On failure the producer may never enqueue the end markers. Join before
  // destroying any slot or the writer's size table, including partial startup.
  if (!workers.empty()) {
    cancel();
    workers.join();
  }
}

void CompressJob::cancel() {
  for (auto& slot : slots) {
    slot.full.cancel();
    slot.compressed.cancel();
  }
}

// Publish the first failure, then wake all waiters, including a producer
// blocked on a full queue. The producer unwinds both output transactions.
void CompressJob::fail(std::exception_ptr reason) {
  {
    std::lock_guard<std::mutex> guard(mutex);
    if (failure) return;
    failure=reason;
  }
  empty.cancel();
  cancel();
}

// An empty method is an end marker. Each slot must receive its own marker.
void CompressJob::write(StringBuffer& s, const char* fn, const string& method,
                        const char* comment, [[maybe_unused]] bool prepare) {
  if (workers.empty()) {
    if (method.empty()) return;
#if defined(ZPAQ_JIT_A64) && defined(ZPAQ_NATIVE_A64) && ZPAQ_A64_POLICY == 3 && !defined(ZPAQ_A64_NO_PREPARE)
    // The writer otherwise waits for the first compressor. Overlap
    // normal host-policy checks and the first reservation with input
    // hashing, model setup or sorting. No code is emitted or published.
    workers.start([this, prepare] {
      if (prepare) libzpaq::a64::arena();
      writeBlocks();
    });
#else
    workers.start([this] { writeBlocks(); });
#endif
  }
  for (size_t k=method.empty()?slots.size():1; k>0; --k) {
    if (!empty.wait()) std::rethrow_exception(failure);
    std::lock_guard<std::mutex> guard(mutex);
    size_t i=0;
    for (; i<slots.size(); ++i) {
      const size_t index=(front+i)%slots.size();
      auto& slot=slots[index];
      if (slot.state!=SlotState::EMPTY) continue;
      slot.filename=fn?fn:"";
      slot.comment=comment?comment:"jDC\x01";
      slot.method=method;
      slot.in.resize(0);
      slot.in.swap(s);
      slot.state=SlotState::FULL;
      if (!slot.started && !method.empty()) {
        workers.start([this, index] { compress(index); });
        slot.started=true;
      }
      if (slot.started) slot.full.signal();
      else slot.compressed.signal();  // writer can consume an unused slot's end marker
      break;
    }
    assert(i<slots.size());
  }
}

void CompressJob::compress(size_t index) {
  auto& slot=slots[index];
  try {
    while (slot.full.wait()) {
      {
        std::lock_guard<std::mutex> guard(mutex);
        assert(slot.state==SlotState::FULL);
        if (slot.method.empty()) {
          slot.compressed.signal();
          return;
        }
        slot.state=SlotState::COMPRESSING;
      }

      libzpaq::compressBlock(&slot.in, &slot.out, slot.method.c_str(),
          slot.filename.c_str(), slot.comment.empty()?nullptr:slot.comment.c_str());
      slot.in.resize(0);
      std::lock_guard<std::mutex> guard(mutex);
      slot.state=SlotState::COMPRESSED;
      slot.compressed.signal();
    }
  }
  catch (const std::exception& e) {
    {
      std::lock_guard<std::mutex> guard(mutex);
      fflush(stdout);
      fprintf(stderr, "job %d: %s\n", int(index)+1, e.what());
    }
    fail(std::make_exception_ptr(CompressionError{}));
  }
  catch (...) {
    fail(std::current_exception());
  }
}

void CompressJob::writeBlocks() {
  try {
    for (;;) {
      auto& slot=slots[front];  // only this thread advances front
      if (!slot.compressed.wait()) return;
      std::unique_lock<std::mutex> lock(mutex);
      if (slot.method.empty()) return;
      assert(slot.state==SlotState::COMPRESSED);
      slot.state=SlotState::WRITING;
      csize.push_back(slot.out.size());
      if (out && slot.out.size()>0) {
        lock.unlock();
        const char* p=slot.out.c_str();
        int64_t n=slot.out.size();
        constexpr int chunk=1<<30;
        while (n>chunk) {
          out->write(p, chunk);
          p+=chunk;
          n-=chunk;
        }
        out->write(p, n);
        lock.lock();
      }
      slot.out.resize(0);
      slot.state=SlotState::EMPTY;
      front=(front+1)%slots.size();
      // If the writer caught up, the next producer would otherwise fill
      // another pair of buffers while these allocations sit idle.
      auto& next=slots[front];
      if (&next!=&slot && next.state==SlotState::EMPTY) {
        slot.in.swap(next.in);
        slot.out.swap(next.out);
      }
      empty.signal();
    }
  }
  catch (...) {
    fail(std::current_exception());
  }
}

}  // namespace zpaq
