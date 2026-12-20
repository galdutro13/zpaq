#include "archive/deduplication.h"
#include "archive/compress_jobs.h"
#include "archive/io.h"
#include "archive/journal.h"
#include "archive/reader.h"
#include "archive/selection.h"
#include "common/byte_order.h"
#include "libzpaq/config.h"
#include "platform/time.h"
#include "platform/utf16.h"
#include "platform/threads.h"
#include <atomic>
#include <chrono>
#include <future>
#include <iterator>
#include <thread>
#include <string_view>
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

template<class T>
concept Loadable = requires(const char* p) {
  zpaq_detail::loadWord<T, std::endian::little>(p);
  zpaq_detail::loadWord<T, std::endian::big>(p);
};

static_assert(Loadable<uint16_t> && Loadable<uint32_t> && Loadable<uint64_t>);
static_assert(!Loadable<bool> && !Loadable<int32_t> && !Loadable<uint8_t>);

static void windowsNames() {
  // Verify each direction independently. An incorrect six-byte encoding
  // also round-trips when the same codec is used at both ends.
  using Unit = zpaq::Utf16Char;
  using Wide = std::basic_string<Unit>;
  const Wide name{'a', '\\', 0xe7, 0x4e2d, 0xd83d, 0xde00, '.', 'z'};
  const char* bytes = "a/\xc3\xa7\xe4\xb8\xad\xf0\x9f\x98\x80.z";
  CHECK(wtou(name.c_str()) == bytes);
  CHECK(utow(bytes) == name);
  auto console = name;
  console[1] = '/';
  CHECK(utow(bytes, '/') == console);
  // Windows archives written by 7.15 encoded each surrogate separately.
  CHECK(utow("\xed\xa0\xbd\xed\xb8\x80") == Wide({0xd83d, 0xde00}));
  const string old = "a/\xc3\xa7\xe4\xb8\xad\xed\xa0\xbd\xed\xb8\x80.z";
  CHECK(windowsPasswordBytes(bytes) == old);
  auto legacy = old + old + "\xed\x95\x9c";
  normalizeWindowsName(legacy);
  CHECK(legacy == string(bytes) + bytes + "\xed\x95\x9c");
  normalizeWindowsName(legacy);
  CHECK(legacy == string(bytes) + bytes + "\xed\x95\x9c");
  const Wide limits{0xd800, 0xdc00, 0xdbff, 0xdfff};
  const char* edges = "\xf0\x90\x80\x80\xf4\x8f\xbf\xbf";
  CHECK(wtou(limits.c_str()) == edges);
  CHECK(utow(edges) == limits);
  CHECK(utow("a\xf0\x9f\x98\x80.txt") != utow("a.txt"));
  CHECK(utow("a\xf0\x9f\x98") == Wide(1, 'a'));
  CHECK(utow("\xf0\x8f\xbf\xbf\xf4\x90\x80\x80").empty());
  CHECK(utow(nullptr).empty() && wtou(nullptr).empty());
}

static void unalignedWords() {
  using zpaq_detail::loadWord;
  alignas(uint64_t) const unsigned char bytes[] = {0, 0x81, 2, 3, 4, 5, 6, 7, 0xff};
  const auto* p = bytes + 1;
  CHECK((loadWord<uint16_t, std::endian::little>(p) == 0x0281));
  CHECK((loadWord<uint16_t, std::endian::big>(p) == 0x8102));
  CHECK((loadWord<uint32_t, std::endian::little>(p) == 0x04030281));
  CHECK((loadWord<uint32_t, std::endian::big>(p) == 0x81020304));
  CHECK((loadWord<uint64_t, std::endian::little>(p) == 0xff07060504030281ULL));
  CHECK((loadWord<uint64_t, std::endian::big>(p) == 0x81020304050607ffULL));
}

template<int N>
concept WritableWidth = requires(StringBuffer& out) { puti<N>(out, 0); };

static_assert(!WritableWidth<0> && !WritableWidth<9>);

static void journalWidths() {
  using Write = void (*)(StringBuffer&, uint64_t);
  constexpr Write write[] = {puti<1>, puti<2>, puti<3>, puti<4>,
                             puti<5>, puti<6>, puti<7>, puti<8>};
  const unsigned char expected[] = {0x81, 2, 3, 4, 5, 6, 7, 0xff};
  for (size_t i = 0; i < std::size(write); ++i) {
    StringBuffer out;
    write[i](out, 0xff07060504030281ULL);
    CHECK(out.size() == i + 1 && !memcmp(out.c_str(), expected, i + 1));
  }

  // A failed field leaves the bytes already accepted by the buffer.
  StringBuffer limited;
  limited.setLimit(2);
  try {
    puti<5>(limited, -1);
    CHECK(false);
  } catch (const std::runtime_error& e) {
    CHECK(string(e.what()) == "StringBuffer overflow");
  }
  CHECK(limited.size() == 2 && limited.get() == 255 && limited.get() == 255);
}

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

static void queueLengths() {
  // Exercise zero work, a partially populated ring, and reuse after wrap.
  for (int blocks : {0, 1, 2, 4, 5, 6, 13}) {
    StringBuffer archive;
    CompressJob job(3, &archive);
    StringBuffer block;
    for (int i=0; i<blocks; ++i) {
      block.put(i);
      job.write(block, "part", "00");
    }
    job.write(block, nullptr, "");
    job.join();
    CHECK(job.csize.size()==size_t(blocks));
    if (blocks) {
      StringBuffer output;
      libzpaq::decompress(&archive, &output);
      CHECK(output.size()==size_t(blocks));
      for (int i=0; i<blocks; ++i) CHECK(output.get()==i);
    }
    else CHECK(!archive.size());
  }
}

static void interruptedProducer() {
  StringBuffer archive;
  // An exception before the end marker must not strand the writer or a
  // worker waiting on an empty slot. The output outlives every worker.
  struct Interrupted {};
  try {
    CompressJob job(3, &archive);
    StringBuffer block;
    block.write("data", 4);
    job.write(block, "name", "0");
    throw Interrupted();
  }
  catch (const Interrupted&) {}
}

static void replacementModes(const string& directory) {
  const string path = directory + "/replacement";
  for (auto mode : {WB, WBPLUS}) {
    FileHandle file(path.c_str(), WBEXCL);
    CHECK(file && fwrite("longer", 1, 6, file.get()) == 6 && file.reset());
    CHECK(!FileHandle(path.c_str(), WBEXCL));
    file.open(path.c_str(), RBPLUS);
    CHECK(file && !fseeko(file.get(), 0, SEEK_END) && ftello(file.get()) == 6);
    CHECK(file.reset());
    file.open(path.c_str(), mode);
    CHECK(file && !fseeko(file.get(), 0, SEEK_END) && ftello(file.get()) == 0);
    CHECK(fwrite("new", 1, 3, file.get()) == 3 && file.reset());
    file.open(path.c_str(), RB);
    char data[6];
    CHECK(file && fread(data, 1, sizeof(data), file.get()) == 3);
    CHECK(!memcmp(data, "new", 3) && file.reset());
    CHECK(delete_file(path.c_str()));
  }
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

// Reopen using an index reader's schedule. A different password or even
// the last byte of a different salt must cause a fresh derivation.
static void readerKeys(const string& directory) {
  PasswordHash first{}, second{}, salt{};
  second[0]=1;
  const string path=directory+"/encrypted";
  const auto write=[&](const string& name, const PasswordHash& password) {
    OutputArchive output(name.c_str(), password.data(), salt.data());
    output.write("key-check", 9);
    output.close();
  };
  write(path, first);
  InputArchive initial(path.c_str(), first.data());
  const InputKey key=std::move(initial).releaseKey();
  const auto read=[&](const string& name, const PasswordHash& password) {
    InputArchive input(name.c_str(), password.data(), &key);
    char bytes[9];
    CHECK(input.tell()==32);
    CHECK(input.read(bytes, 9)==9);
    CHECK(!memcmp(bytes, "key-check", 9));
  };
  read(path, first);
  write(path+"2", second);
  read(path+"2", second);
  salt.back()=1;
  write(path+"3", first);
  read(path+"3", first);
  read(path, first);
}

static void partBoundaries(const string& directory) {
  const auto parts=directory+"/part-??.dat";
  const auto write=[&](int i, const char* bytes) {
    FileHandle f(subpart(parts, i).c_str(), WB);
    CHECK(f && fwrite(bytes, 1, strlen(bytes), f.get())==strlen(bytes));
  };
  write(1, "");
  write(2, "abc");
  write(3, "");
  write(4, "de");
  write(5, "");
  write(7, "ignored after a missing part");
  InputArchive input(parts.c_str());
  char data[8];
  CHECK(input.tell()==0 && input.read(data, 8)==3 && !memcmp(data, "abc", 3));
  CHECK(input.read(data, 8)==2 && !memcmp(data, "de", 2));
  CHECK(input.tell()==5);
  CHECK(input.read(data, 8)==0 && input.read(data, 8)==0);
  input.seek(-1, SEEK_END);
  CHECK(input.tell()==4 && input.read(data, 2)==1 && data[0]=='e');
  input.seek(-2, SEEK_CUR);
  CHECK(input.tell()==3 && input.read(data, 1)==1 && data[0]=='d');
  input.seek(2, SEEK_SET);
  CHECK(input.read(data, 2)==1 && data[0]=='c');
  input.seek(1, SEEK_SET);
  CHECK(input.read(data, 1)==1 && data[0]=='b');
  input.seek(0, SEEK_END);
  CHECK(input.read(data, 4)==0);
  input.seek(0, SEEK_SET);
  CHECK(input.tell()==0 && input.read(data, 1)==1 && data[0]=='a');
  const auto missing=subpart(parts, 4);
  CHECK(std::remove(missing.c_str())==0);
  try {
    input.seek(3, SEEK_SET);
    CHECK(false);
  }
  catch (const std::runtime_error& e) {
    CHECK(missing==e.what() && !input.isopen());
  }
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

// The bounded reference follows the original recursive prefix semantics.
// Never feed long user-controlled patterns to this oracle.
static bool recursiveMatch(std::string_view pattern, std::string_view name) {
  if (pattern.empty()) return name.empty() || name.front()=='/';
  const auto first=pattern.front();
  if (first=='*')
    return recursiveMatch(pattern.substr(1), name) ||
           (!name.empty() && recursiveMatch(pattern, name.substr(1)));
  if (name.empty()) return false;
  if (first=='/' && name.front()=='/' && pattern.size()==1) return true;
  const auto fold=[](char c) {
#ifndef unix
    if (c>='A' && c<='Z') return char(c-'A'+'a');
#endif
    return c;
  };
  return (first=='?' || fold(first)==fold(name.front())) &&
         recursiveMatch(pattern.substr(1), name.substr(1));
}

static void wildcardMatrix() {
  const auto words=[](std::string_view alphabet) {
    vector<string> all{""};
    for (size_t i=0; i<all.size() && all[i].size()<4; ++i)
      for (char c : alphabet) all.push_back(all[i]+c);
    return all;
  };
  Options options;
  options.onlyfiles.emplace_back();
  const auto names=words("aA/b");
  for (const auto& pattern : words("aA/b?*")) {
    options.onlyfiles.front()=pattern;
    for (const auto& name : names)
      CHECK(isSelected(options, name.c_str())==recursiveMatch(pattern, name));
  }
  options.onlyfiles.front()="**/caf??.txt";
  CHECK(isSelected(options, "dir/sub/caf\xc3\xa9.txt"));
  options.onlyfiles.front()="**/caf?.txt";
  CHECK(!isSelected(options, "dir/sub/caf\xc3\xa9.txt"));
  options.onlyfiles.front()=string(512, '*')+"b";
  string longName(65535, 'a');
  CHECK(!isSelected(options, longName.c_str()));
  longName.back()='b';
  CHECK(isSelected(options, longName.c_str()));
}

static void selection() {
  Options options;
  options.files.push_back("src");
  options.tofiles.push_back("dest");
  CHECK(renamePath(options, "src/file") == "dest/file");
  CHECK(renamePath(options, "src") == "dest");
  CHECK(renamePath(options, "sr") == "sr");
  CHECK(renamePath(options, "src2/file") == "src2/file");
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
  CHECK(isSelected(options, "dest/ok.txt", true));
  CHECK(!isSelected(options, "dest/x.txt", true));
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
    puti<8>(block, date);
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
  puti<8>(block, date);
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
  puti<4>(block, 65536);
  invalid("attr too long");
  begin("entry");
  puti<4>(block, 3);
  block.put('u');
  invalid("attr too long");
  puti<2>(block, 0644);
  invalid("missing ptr");
  puti<4>(block, 2);
  puti<4>(block, 1);
  invalid("ptr list too long");
  CHECK(state.entries.empty() && files == 5);
  puti<4>(block, 0xffffffff);
  read();
  CHECK(state.entries.at("entry").ptr == vector<unsigned>({1, 0xffffffff}));
  CHECK(state.entries.at("entry").attr == ('u' | (0644 << 8)));

  // Keep a previous entry intact if its replacement is incomplete.
  begin("entry");
  puti<4>(block, 0);
  puti<4>(block, 0xffffffff);
  invalid("ptr list too long");
  CHECK(state.entries.at("entry").ptr.size() == 2);

  const string longName(65535, 'x');
  begin(longName);
  puti<4>(block, 65535);
  puti<8>(block, 0x0102030405060708LL);
  for (unsigned i = 8; i < 65535; ++i) block.put('a');
  puti<4>(block, 0);
  read();
  CHECK(state.entries.at(longName).attr == 0x0102030405060708LL);
  block.reset();
  CHECK(state.entries.at(longName).ptr.empty());
  puti<8>(block, 0);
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
  // Unaligned lists of different widths, including a skipped list and
  // a subsequent record at the exact end of the previous list.
  for (unsigned count : {0u, 1u, 15u, 16u, 17u, 64u, 1024u}) {
    vector<unsigned> ids;
    for (unsigned i=0; i<count; ++i) ids.push_back(0xf1030507u+i*0x101u);
    block.resize(0);
    appendEntry(block, "first", entry, ids);
    appendEntry(block, "skip", entry, ids);
    appendEntry(block, "following", entry, {0x12345678});
    read();
    CHECK(state.entries.at("0001/first").ptr == ids);
    CHECK(!state.entries.count("0001/skip"));
    CHECK(state.entries.at("0001/following").ptr == vector<unsigned>{0x12345678});
  }
  // Prefix remapping can put keys out of order. The last record wins even
  // when the previous insertion hint points elsewhere.
  block.resize(0);
  appendEntry(block, "z", entry, {9});
  appendEntry(block, "a", entry, {1});
  appendEntry(block, "z", entry, {5, 6});
  appendEntry(block, "", entry, {});
  puti<8>(block, 0);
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
    replacementModes(argv[1]);
    ownership(argv[1]);
    readerKeys(argv[1]);
    partBoundaries(argv[1]);
    bufferedOutput(argv[1]);
    windowsNames();
    unalignedWords();
    journalWidths();
    defaults();
    spuriousWakeup();
    permits();
    queueLengths();
    interruptedProducer();
    numbers();
    wildcardMatrix();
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
