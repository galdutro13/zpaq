// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "archive/compress_jobs.h"

namespace zpaq {

using SlotState = CompressionSlot::State;

CompressJob::~CompressJob() {
  // On failure the producer may never enqueue the end markers. Join before
  // destroying any slot or the writer's size table, including partial startup.
  if (!workers.empty()) {
    for (auto& slot : slots) {
      slot.full.cancel();
      slot.compressed.cancel();
    }
    workers.join();
  }
}

// An empty method is an end marker. Each slot must receive its own marker.
void CompressJob::write(StringBuffer& s, const char* fn, const string& method,
                        const char* comment) {
  if (workers.empty()) {
    if (method.empty()) return;
    workers.start([this] { writeBlocks(); });
  }
  for (size_t k=method.empty()?slots.size():1; k>0; --k) {
    empty.wait();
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
    exit(1);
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
  catch (const std::exception& e) {
    fflush(stdout);
    fprintf(stderr, "zpaq exiting from writeThread: %s\n", e.what());
    exit(1);
  }
}

}  // namespace zpaq
