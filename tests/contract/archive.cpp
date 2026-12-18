#include "archive/deduplication.h"
#include "archive/compress_jobs.h"
#include "archive/io.h"
#include "archive/journal.h"
#include "archive/reader.h"
#include "archive/selection.h"
#include "platform/time.h"
#include "platform/threads.h"
#include <atomic>
#include <chrono>
#include <future>
#include <thread>
#include <type_traits>

using namespace zpaq;

void libzpaq::error(const char* message) { throw std::runtime_error(message); }

#define CHECK(condition) do { if (!(condition)) throw std::runtime_error(#condition); } while (0)

static_assert(!std::is_move_constructible<Options>::value, "password pointers must stay valid");
static_assert(!std::is_copy_constructible<ArchiveState>::value, "iterators belong to their map");
static_assert(!std::is_copy_constructible<Semaphore>::value, "permits cannot be duplicated");
static_assert(!std::is_copy_constructible<CompressJob>::value, "the queue owns its workers");
static_assert(!std::is_copy_constructible<FileHandle>::value, "one owner per file");
static_assert(!std::is_copy_constructible<InputArchive>::value, "encrypted input owns its state");
static_assert(!std::is_copy_constructible<OutputArchive>::value, "output cannot be duplicated");

static void defaults() {
  Options opt;
  CHECK(opt.version == DEFAULT_VERSION && opt.fragment == 6 && opt.threads == 0);
  CHECK(!opt.index && !opt.password && !opt.repack && !opt.new_password);
  ArchiveState state;
  CHECK(state.fragments.front().usize == -2);
  for (auto byte : state.fragments.front().sha1) CHECK(byte == 0);
  const auto& v = state.versions.front();
  CHECK(!v.date && !v.lastdate && !v.offset && !v.data_offset && !v.csize);
  CHECK(!v.updates && !v.deletes && !v.firstFragment);
  Block block(3, 10);
  CHECK(block.state == Block::State::READY && block.usize == -1 && block.start == 3);
  CHECK(block.offset == 10 && !block.bsize && !block.size && !block.frags && !block.extracted);
}

// Simulate a spurious return with the mutex reacquired. The second wait
// proves that the semaphore did not treat the first return as a permit.
struct SpuriousWake {
  struct WaitingAgain {};
  bool awakened = false;
  void wait(std::unique_lock<std::mutex>& lock) {
    CHECK(lock.owns_lock());
    if (awakened) throw WaitingAgain{};
    awakened = true;
    lock.unlock();
    lock.lock();
  }
  void notify_one() {}
};

static void spuriousWakeup() {
  CountingSemaphore<SpuriousWake> available;
  try {
    available.wait();
    throw std::runtime_error("spurious wake consumed a permit");
  }
  catch (const SpuriousWake::WaitingAgain&) {}
  available.signal();
  CHECK(available.wait());
}

static void permits() {
  // Deliberately wake the remaining consumers without granting any permit.
  // Even threads that start their wait after cancellation must abort.
  Semaphore available(1);
  CHECK(available.wait());
  std::atomic<int> consumed{0};
  std::promise<void> done;
  auto completion = done.get_future();
  vector<std::thread> workers;
  for (int i = 0; i < 8; ++i)
    workers.emplace_back([&] {
      if (available.wait() && ++consumed == 3) done.set_value();
    });
  for (int i = 0; i < 3; ++i) available.signal();
  const auto status = completion.wait_for(std::chrono::seconds(10));
  available.cancel();
  for (auto& thread : workers) thread.join();
  CHECK(status == std::future_status::ready && consumed == 3);
  CHECK(!available.wait());
}

static void interruptedProducer() {
  StringBuffer archive;
  // An exception before the end marker must not strand the writer or a
  // worker waiting on an empty slot. The output outlives every worker.
  struct Interrupted {};
  try {
    CompressJob job(3, &archive);
    job.start();
    StringBuffer block;
    block.write("data", 4);
    job.write(block, "name", "0");
    throw Interrupted();
  }
  catch (const Interrupted&) {}
}

static void ownership(const string& directory) {
  const string path = directory + "/output";
  FileHandle missing(path.c_str(), RB);
  CHECK(!missing);
  struct Interrupted {};
  try {
    OutputArchive output(path.c_str());
    output.put('a');
    output.flush();
    output.put('b');
    throw Interrupted();
  }
  catch (const Interrupted&) {}
  {
    InputArchive input(path.c_str());
    char result[2];
    CHECK(input.read(result, 2) == 1 && result[0] == 'a');
  }
  {
    OutputArchive output(path.c_str());
    output.put('c');
    output.close();
    output.close();
    CHECK(!output.isopen());
  }
  FileHandle f(path.c_str(), RB);
  char content[2];
  CHECK(f && fread(content, 1, 2, f.get()) == 2 && !memcmp(content, "ac", 2));
  FP raw = f.release();
  CHECK(!f);
  f.reset();
  CHECK(fclose(raw) == 0);
#ifdef unix
  int descriptor = -1;
  try {
    FileHandle handle(path.c_str(), RB);
    descriptor = fileno(handle.get());
    throw Interrupted();
  }
  catch (const Interrupted&) {}
  CHECK(descriptor >= 0 && fcntl(descriptor, F_GETFD) == -1 && errno == EBADF);
#endif
}

static void selection() {
  Options options;
  options.files.push_back("src");
  options.tofiles.push_back("dest");
  CHECK(renamePath(options, "src/file") == "dest/file");
  CHECK(isSelected(options, "src/file"));
  CHECK(!isSelected(options, "src2/file"));
  CHECK(isSelected(options, "dest/file", true));
  options.onlyfiles.push_back("src/*.txt");
  options.notfiles.push_back("src/?.txt");
  CHECK(isSelected(options, "src/ok.txt"));
  CHECK(!isSelected(options, "src/x.txt"));
  CHECK(!isSelected(options, "src/plain"));
  CHECK(subpart("arc*??", 12345) == "arc12345");
  CHECK(subpart("arc??", 2) == "arc02");
  CHECK(decimal_time(unix_time(20240229010203LL)) == 20240229010203LL);
}

static void fragments() {
  ArchiveState state;
  CHECK(state.fragments.size() == 1 && state.versions.size() == 1);
  FragmentIndex lookup(state.fragments, 4);
  // All digests below share a prefix. Only complete, nonzero hashes count.
  alignas(4) char digest[20] = {};
  state.fragments.push_back(Fragment(digest, 42));
  digest[19] = 1;
  state.fragments.push_back(Fragment(digest, -1));
  lookup.update();
  CHECK(lookup.find(digest) == 0);
  for (int i = 1; i <= 16; ++i) {
    digest[19] = i;
    state.fragments.push_back(Fragment(digest, i));
    lookup.update();
  }
  for (int i = 1; i <= 16; ++i) {
    digest[19] = i;
    CHECK(lookup.find(digest) == unsigned(i+2));
  }
}

static void journal() {
  Options options;
  options.command = 'l';
  options.archive = "tests/fixtures/history.zpaq";
  ArchiveState state;
  int errors = -1;
  CHECK(readArchive(options, state, options.archive.c_str(), &errors) == 1635);
  CHECK(errors == 0 && state.versions.size() == 3);
  CHECK(state.versions[2].updates == 2 && state.versions[2].deletes == 1);
  CHECK(state.entries.at("b").date == 0 && state.entries.at("a").size == 6);
  CHECK(state.indexedDataSize == state.declaredDataSize);
  StringBuffer header;
  writeJidacHeader(&header, state.versions[1].date, state.versions[1].csize, 1);
  InputArchive input(options.archive.c_str());
  try {
    input.get();
    CHECK(false);
  } catch (const std::runtime_error& e) {
    CHECK(string(e.what()) == "get() not implemented");
  }
  char bytes[104];
  CHECK(header.size() == sizeof(bytes) && input.read(bytes, sizeof(bytes)) == sizeof(bytes));
  CHECK(memcmp(bytes, header.c_str(), sizeof(bytes)) == 0);
  input.seek(-1, SEEK_END);
  CHECK(input.tell() == 1634 && input.read(bytes, sizeof(bytes)) == 1);
  CHECK(input.read(bytes, 1) == 0);
}

int main(int argc, char** argv) {
  try {
    CHECK(argc == 2);
    ownership(argv[1]);
    defaults();
    spuriousWakeup();
    permits();
    interruptedProducer();
    selection();
    fragments();
    journal();
    puts("archive contracts passed");
  } catch (const std::exception& e) {
    fprintf(stderr, "%s\n", e.what());
    return 1;
  }
}
