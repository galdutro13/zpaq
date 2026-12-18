#include "archive/deduplication.h"
#include "archive/compress_jobs.h"
#include "archive/io.h"
#include "archive/journal.h"
#include "archive/reader.h"
#include "archive/selection.h"
#include "libzpaq/config.h"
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

static void bufferedOutput(const string& directory) {
  constexpr int capacity = 1 << 16;
  string data(2 * capacity + 37, '\0');
  for (size_t i = 0; i < data.size(); ++i) data[i] = char(i);
  OutputArchive sizeOnly("");
  sizeOnly.write(nullptr, data.size());
  CHECK(sizeOnly.tell() == int64_t(data.size()));
  const string path = directory + "/buffered";
  {
    OutputArchive out(path.c_str());
    out.write(nullptr, 0);
    out.put(data[0]);
    out.write(data.data() + 1, capacity - 1);
    CHECK(out.tell() == capacity);
    // An exactly full buffer is still pending. No close on this path.
  }
  {
    OutputArchive out(path.c_str());
    CHECK(out.tell() == 0);
    out.write(data.data(), 7);
    out.write(data.data() + 7, data.size() - 7);
    CHECK(out.tell() == int64_t(data.size()));
    out.seek(capacity - 1, SEEK_SET);
    out.write("xyz", 3);
    data.replace(capacity - 1, 3, "xyz");
    out.close();
  }
  InputArchive input(path.c_str());
  string actual(data.size(), '\0');
  CHECK(input.read(actual.data(), actual.size()) == int(data.size()));
  CHECK(actual == data && input.read(actual.data(), 1) == 0);
}

static void numbers() {
  for (auto convert : {zpaq::itos, libzpaq::itos}) {
    CHECK(convert(0, 0).empty());
    CHECK(convert(0, 1) == "0");
    CHECK(convert(7, 4) == "0007");
    CHECK(convert(42, 1) == "42");
    CHECK(convert(8, 128) == string(127, '0') + "8");
    CHECK(convert(INT64_MAX, 0) == "9223372036854775807");
  }
  CHECK(libzpaq::lg(0) == 0 && libzpaq::nbits(0) == 0);
  for (int i = 0; i < 32; ++i) {
    unsigned power = 1u << i;
    CHECK(libzpaq::lg(power) == i + 1 && libzpaq::lg(power - 1) == i);
    CHECK(libzpaq::nbits(power) == 1 && libzpaq::nbits(power - 1) == i);
  }
  CHECK(libzpaq::lg(0xffffffff) == 32 && libzpaq::nbits(0xffffffff) == 32);
}

static void selection() {
  Options options;
  options.files.push_back("src");
  options.tofiles.push_back("dest");
  CHECK(renamePath(options, "src/file") == "dest/file");
  CHECK(renamePath(options, "src") == "dest");
  CHECK(renamePath(options, "sr") == "sr");
  CHECK(renamePath(options, "src2/file") == "dest2/file");
  CHECK(isSelected(options, "src/file"));
  CHECK(!isSelected(options, "src2/file"));
  CHECK(isSelected(options, "dest/file", true));
  CHECK(!isSelected(options, "src/file", true));
  options.files.push_back("unmapped");
  CHECK(isSelected(options, "unmapped/file", true));
  CHECK(!isSelected(options, "other/file", true));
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
  alignas(unsigned) char unaligned[21] = {};
  memcpy(unaligned + 1, digest, sizeof(digest));
  CHECK(lookup.find(unaligned + 1) == lookup.find(digest));
}

// Materialize the index records in memory, just as the decompressor does.
static void indexRecords() {
  constexpr int64_t date = 20200102030405LL;
  Options options;
  ArchiveState state;
  state.versions.emplace_back();
  unsigned files = 0;
  StringBuffer block;
  auto read = [&] { readIndex(options, state, block, date, false, files); };
  auto begin = [&](const string& name) {
    block.resize(0);
    puti(block, date, 8);
    block.write(name.data(), name.size());
    block.put(0);
  };
  auto invalid = [&](const char* message) {
    try { read(); }
    catch (const std::runtime_error& e) {
      CHECK(string(e.what()) == message);
      return;
    }
    throw std::runtime_error("accepted invalid index record");
  };

  // No full record fits. The original reader ignores these trailing bytes.
  read();
  puti(block, date, 8);
  read();
  CHECK(!files && !state.versions.back().updates);
  begin("abc");
  block.resize(block.size()-1); // the zero just past the logical end is not part of the block
  invalid("filename too long");
  begin(string(65536, 'x'));
  invalid("filename too long");
  CHECK(!files && state.versions.back().updates == 2);
  begin("entry");
  invalid("missing attr");
  puti(block, 65536, 4);
  invalid("attr too long");
  begin("entry");
  puti(block, 3, 4);
  block.put('u');
  invalid("attr too long");
  puti(block, 0644, 2);
  invalid("missing ptr");
  puti(block, 2, 4);
  puti(block, 1, 4);
  invalid("ptr list too long");
  CHECK(state.entries.empty() && files == 5);
  puti(block, 0xffffffff, 4);
  read();
  CHECK(state.entries.at("entry").ptr == vector<unsigned>({1, 0xffffffff}));
  CHECK(state.entries.at("entry").attr == ('u' | (0644 << 8)));

  // Keep a previous entry intact if its replacement is incomplete.
  begin("entry");
  puti(block, 0, 4);
  puti(block, 0xffffffff, 4);
  invalid("ptr list too long");
  CHECK(state.entries.at("entry").ptr.size() == 2);

  const string longName(65535, 'x');
  begin(longName);
  puti(block, 65535, 4);
  puti(block, 0x0102030405060708LL, 8);
  for (unsigned i = 8; i < 65535; ++i) block.put('a');
  puti(block, 0, 4);
  read();
  CHECK(state.entries.at(longName).attr == 0x0102030405060708LL);
  block.reset();
  CHECK(state.entries.at(longName).ptr.empty());
  puti(block, 0, 8);
  block.write("entry", 6);
  read();
  CHECK(state.versions.back().deletes == 1);
  CHECK(!state.entries.at("entry").date && state.entries.at("entry").ptr.empty());

  options.all = 4;
  options.noattributes = true;
  options.notfiles.push_back("0001/skip");
  block.resize(0);
  FileEntry entry;
  entry.date = date;
  entry.attr = 'u' | (0640 << 8);
  appendEntry(block, "skip", entry, {7, 1, 2});
  appendEntry(block, "keep", entry, {42});
  read();
  CHECK(!state.entries.count("0001/skip"));
  CHECK(state.entries.at("0001/keep").ptr == vector<unsigned>{42});
  CHECK(state.entries.at("0001/keep").attr == 0);
  CHECK(state.versions.back().lastdate == date);
  // Prefix remapping can put keys out of order. The last record wins even
  // when the previous insertion hint points elsewhere.
  block.resize(0);
  appendEntry(block, "z", entry, {9});
  appendEntry(block, "a", entry, {1});
  appendEntry(block, "z", entry, {5, 6});
  appendEntry(block, "", entry, {});
  puti(block, 0, 8);
  block.write("a", 2);
  read();
  CHECK(state.entries.at("0001/z").ptr == vector<unsigned>({5, 6}));
  CHECK(state.entries.at("0001/").date == date);
  CHECK(!state.entries.at("0001/a").date && state.entries.at("0001/a").ptr.empty());
  // Descending replacements can reach the first key. An intervening
  // insertion and a change of direction must keep earlier iterators valid.
  const auto first = state.entries.begin();
  const auto last = state.entries.find("0001/z");
  block.resize(0);
  appendEntry(block, "z", entry, {10});
  appendEntry(block, "keep", entry, {11});
  appendEntry(block, "a", entry, {12});
  appendEntry(block, "", entry, {13});
  appendEntry(block, "b", entry, {14});
  appendEntry(block, "a", entry, {15});
  read();
  CHECK(first == state.entries.begin() && first->second.ptr == vector<unsigned>{13});
  CHECK(last == state.entries.find("0001/z") && last->second.ptr == vector<unsigned>{10});
  CHECK(state.entries.at("0001/a").ptr == vector<unsigned>{15});
  CHECK(state.entries.at("0001/b").ptr == vector<unsigned>{14});
  begin("skip");
  invalid("missing attr"); // selection does not excuse incomplete metadata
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
    bufferedOutput(argv[1]);
    defaults();
    spuriousWakeup();
    permits();
    interruptedProducer();
    numbers();
    selection();
    fragments();
    indexRecords();
    journal();
    puts("archive contracts passed");
  } catch (const std::exception& e) {
    fprintf(stderr, "%s\n", e.what());
    return 1;
  }
}
