// Independent consumer of the public header. NDEBUG is enabled in release builds.
#include "libzpaq.h"
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

using namespace libzpaq;
using std::string;

struct Failure: std::runtime_error {
  explicit Failure(const char* message): std::runtime_error(message) {}
};
void libzpaq::error(const char* message) { throw Failure(message); }

// The public header leaves this optional diagnostic hook to the application.
int libzpaq::Predictor::stat(int x) { return isModeled() ? x : 0; }

// An external tracer still needs to advance exactly one instruction per call.
int libzpaq::ZPAQL::step(U32 input, int restart) {
  if (restart) {
    pc = hbegin;
    a = input;
  }
  return execute();
}

#define CHECK(condition) do { if (!(condition)) throw std::runtime_error( \
    string(__FILE__) + ":" + std::to_string(__LINE__) + ": " #condition); } while (0)

static_assert(!std::is_copy_constructible<Array<U8>>::value, "array storage is unique");
static_assert(!std::is_copy_assignable<StringBuffer>::value, "buffer storage is unique");

// Guard the types used by this project without constraining external consumers.
template<class T>
constexpr bool trivialStorage = std::is_trivially_copyable_v<T> &&
                                std::is_trivially_destructible_v<T> && alignof(T) <= 64;
static_assert(trivialStorage<U8> && trivialStorage<U16> && trivialStorage<U32>);
static_assert(trivialStorage<unsigned> && trivialStorage<int> && trivialStorage<char>);
static_assert(trivialStorage<const char*>);

struct Forward;
static_assert(std::is_same_v<decltype(std::declval<Array<Forward>&>()[0]), Forward&>);

template<class F> void expectError(F operation, const char* reason) {
  try { operation(); }
  catch (const Failure& e) {
    CHECK(string(e.what()).find(reason) != string::npos);
    return;
  }
  throw std::runtime_error(string("Missing error: ") + reason);
}

string bytes(const StringBuffer& b) {
  return b.size() ? string(b.c_str(), b.size()) : string();
}

string hex(const char* data, int size) {
  const char* digits = "0123456789abcdef";
  string result;
  for (int i = 0; i < size; ++i) {
    result += digits[U8(data[i]) >> 4];
    result += digits[data[i] & 15];
  }
  return result;
}

struct Input: Reader {
  string data;
  size_t pos;
  explicit Input(string s): data(s), pos(0) {}
  int get() { return pos < data.size() ? U8(data[pos++]) : -1; }
};
struct Output: Writer {
  string data;
  void put(int c) { data += char(c); }
};

template<typename T>
void alignedStorage() {
  Array<T> array;
  for (size_t n : {1, 2, 63, 64, 65, 127, 128, 129, 4095, 4096, 4097, 1, 0}) {
    array.resize(n);
    CHECK(array.size() == n);
    if (!n) continue;
    CHECK(reinterpret_cast<uintptr_t>(&array[0]) % 64 == 0);
    for (size_t i = 0; i < n; ++i) {
      CHECK(array[i] == 0);
      array[i] = T(1);
    }
  }
  expectError([&] { array.resize(size_t(-1)); }, "Array too big");
  CHECK(!array.size());
  array.resize(1, 7);
  CHECK(array.size() == 128 && !array[127]);
}

void postProcessor() {
  PostProcessor pp;
  Output out;
  pp.setOutput(&out);
  CHECK(pp.getState() == 0);
  pp.init(0, 0);
  CHECK(pp.write(0) == 1 && pp.write('A') == 1 && pp.write(-1) == 1);
  CHECK(out.data == "A");

  // Load the two-byte PCOMP program OUT, HALT. It outputs the low byte
  // of both the data and the end-of-segment value (-1).
  pp.init(0, 0);
  CHECK(pp.write(1) == 2 && pp.write(2) == 3 && pp.write(0) == 4);
  CHECK(pp.write(57) == 4 && pp.write(56) == 5);
  CHECK(pp.write('B') == 5 && pp.write(-1) == 5);
  CHECK(out.data == "AB\xff");

  for (int state : {0, 2, 3, 4}) {
    pp.init(0, 0);
    if (state >= 2) pp.write(1);
    if (state >= 3) pp.write(2);
    if (state >= 4) pp.write(0);
    CHECK(pp.getState() == state);
    expectError([&] { pp.write(-1); }, "Unexpected EOS");
  }
  pp.init(0, 0);
  expectError([&] { pp.write(255); }, "unknown post processing type");
  CHECK(pp.getState() == 256);
  pp.init(0, 0);
  pp.write(1);
  pp.write(0);
  expectError([&] { pp.write(0); }, "Empty PCOMP");
}

#ifndef ZPAQ_ORIGINAL_HEADER
template<class T>
concept HasTemporaryView = requires { T{}.view(); };

static_assert(!HasTemporaryView<StringBuffer>);
static_assert(std::is_same_v<decltype(std::declval<const StringBuffer&>().view()),
                             std::span<const char>>);

void bufferView() {
  StringBuffer b;
  CHECK(b.view().empty());
  const string data("a\0b\xff", 4);
  b.write(data.data(), data.size());
  CHECK(b.get() == 'a');
  const auto whole = b.view();
  CHECK(whole.data() == b.c_str() && std::ranges::equal(whole, data));
  CHECK(b.remaining() == 3);
  b.resize(2);
  CHECK(b.view().size() == 2 && b.view().back() == 0);
  for (int i = 0; i < 1024; ++i) b.put(i);
  CHECK(b.view().size() == 1026 && U8(b.view().back()) == 255);
  StringBuffer other;
  b.swap(other);
  CHECK(b.view().empty() && other.view().size() == 1026);
  other.reset();
  CHECK(other.view().empty());
  other.resize(1);  // moves the write position without allocating
  expectError([&] { (void)other.view(); }, "StringBuffer view exceeds allocation");
  other.resize(0);
  CHECK(other.view().empty());
  other.resize(257);
  other.put('a');
  CHECK(other.size() == 258 && other.data()[257] == 'a');
  other.resize(4097);
  other.write("xy", 2);
  CHECK(other.size() == 4099 && other.data()[4097] == 'x' && other.data()[4098] == 'y');
  other.setLimit(4100);
  other.resize(4100);
  expectError([&] { other.put('z'); }, "StringBuffer overflow");
}
#endif

void buffers() {
#ifndef ZPAQ_ORIGINAL_HEADER
  bufferView();
#endif
  alignedStorage<U8>();
  alignedStorage<U16>();
  alignedStorage<U32>();
  alignedStorage<U64>();
  Array<const char*> arguments(2);
  const char name[] = "zpaq";
  arguments[1] = name;
  CHECK(arguments[1] == name);
  struct Pair { U32 first, second; };
  Array<Pair> pairs(2);
  CHECK(reinterpret_cast<uintptr_t>(&pairs[0]) % 64 == 0);
  pairs[1] = {1, 2};
  CHECK(pairs(3).second == 2);
  pairs.resize(2);
  CHECK(!pairs[1].first && !pairs[1].second);
  Input in(string("A\0\xff", 3));
  char buf[8];
  CHECK(in.read(buf, 0) == 0 && in.read(buf, 2) == 2);
  CHECK(in.read(buf + 2, 6) == 1 && in.get() == -1);
  Output out;
  out.write(buf, 3);
  CHECK(out.data == in.data);
  CHECK(toU16(buf + 1) == 65280);
  StringBuffer a, b(512);
  a.write(buf, 3);
  CHECK(a.get() == 'A' && a.remaining() == 2);
  CHECK(a.read(0, 1) == 1 && a.get() == 255 && a.get() == -1);
  a.resize(1);
  CHECK(a.remaining() == 0);
  b.setLimit(513);
  for (int i = 0; i < 513; ++i) b.put(i);
  a.swap(b);
  CHECK(a.size() == 513 && b.size() == 1 && a.data()[512] == 0);
  expectError([&] { a.put(0); }, "StringBuffer overflow");
  a.reset();
  CHECK(!a.data() && !a.size());
  Array<U32> words(2, 3);
  CHECK(words.size() == 16 && uintptr_t(&words[0]) % 64 == 0);
  words(17) = 3;
  CHECK(words[1] == 3);
  words.resize(2);
  CHECK(!words[1] && words.isize() == 2);
  expectError([&] { words.resize(size_t(-1), 1); }, "Array too big");
}

void crypto() {
  SHA1 sha;
  SHA256 sha256;
  for (int i = 0; i < 3; ++i) { sha.put("abc"[i]); sha256.put("abc"[i]); }
  CHECK(sha.size() == 3 && sha256.usize() == 3);
  CHECK(hex(sha.result(), 20) == "a9993e364706816aba3e25717850c26c9cd0d89d");
  CHECK(hex(sha256.result(), 32) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  CHECK(!sha.usize() && !sha256.size());
  CHECK(hex(sha.result(), 20) == "da39a3ee5e6b4b0d3255bfef95601890afd80709");
  string letters(1000000, 'a');
  sha.write(letters.data(), 1);
  sha.write(letters.data()+1, 999999);
  CHECK(hex(sha.result(), 20) == "34aa973cd4c4daa4f61eeb2bdbad27316534016f");
  // Neither a complete SHA-1 block nor an AES key or IV needs word alignment.
  alignas(U32) char storage[65];
  char* const key = storage + 1;
  memset(key, 'a', 64);
  sha.write(key, 64);
  CHECK(hex(sha.result(), 20) == "0098ba824b5c16427bd7a1122a5a442a25ec644d");
  // AES known-answer tests, FIPS 197.
  char zero[32] = {};
  for (int i = 0; i < 32; ++i) key[i] = i;
  const char* expected[] = {"69c4e0d86a7b0430d8cdb78070b4c55a", "dda97ca4864cdfe06eaf70a0ec0d7191",
                            "8ea2b7ca516745bfeafc49904b496089"};
  for (int i = 0; i < 3; ++i) {
    AES_CTR aes(key, 16 + i*8);
    unsigned char block[16];
    aes.encrypt(0x00112233, 0x44556677, 0x8899aabb, 0xccddeeff, block);
    CHECK(hex((const char*)block, 16) == expected[i]);
  }
  AES_CTR ctr(key, 32, key);
  char data[32] = {};
  ctr.encrypt(data, 32, 0);
  CHECK(memcmp(data, zero, 32) != 0);
  ctr.encrypt(data, 7, 0);
  ctr.encrypt(data + 7, 25, 7);
  CHECK(memcmp(data, zero, 32) == 0);
  char derived[64];
  scrypt("", 0, "", 0, 16, 1, 1, derived, 64);
  CHECK(hex(derived, 64) == "77d6576238657b203b19ca42c18a0497f16b4844e3074ae8dfdffa3fede21442"
                            "fcd0069ded0948f8326a753a0fc81f17e8d3e0fb2e0d3628cf35e20c38d18906");
  stretchKey(derived, zero, zero);
  CHECK(hex(derived, 32) == "0b10e3a99464e6a097ce40fea4f5f4389e9a44979f0f22d4e251ee8cf8a3991d");
  libzpaq::random(data, 32);
  CHECK(data[0] != 'z' && data[0] != '7');
}

// SHA-1 of each complete length-prefixed HCOMP record at 53b7731.
void builtinModels() {
  const char* fingerprints[] = {
    "d3757a28670bc4d64c0cce2b08f543f1a381ed59",
    "c629f5bbb5181207e7e76ca99f5e0655d57086e5",
    "858399172b5e1b4032ba95fb092ff0ea164f9ac2"
  };
  for (int level = 1; level <= 3; ++level) {
    StringBuffer archive, header;
    Compressor c;
    c.setOutput(&archive);
    c.startBlock(level);
    c.hcomp(&header);
    SHA1 hash;
    hash.write(header.c_str(), header.size());
    CHECK(hex(hash.result(), 20) == fingerprints[level - 1]);
    Input text("a small block");
    c.startSegment();
    c.setInput(&text);
    CHECK(!c.compress());
    c.endSegment();
    c.endBlock();
    Output restored;
    decompress(&archive, &restored);
    CHECK(restored.data == text.data);
  }
  for (int level : {-1, 0, 4, 1000000}) {
    Compressor c;
    StringBuffer archive;
    c.setOutput(&archive);
    try {
      c.startBlock(level);
      CHECK(false);
    } catch (const Failure& e) {
      CHECK(string(e.what()) == (level < 1 ? "compression level must be at least 1"
                                          : "compression level too high"));
    }
    CHECK(!archive.size());
  }
}

void segments() {
  StringBuffer archive, header;
  Compressor c;
  c.setOutput(&archive);
  c.setVerify(true);
  c.writeTag();
  c.startBlock(1);
  CHECK(c.stat(7) == 7);
  c.hcomp(&header);
  CHECK(!c.pcomp(&header));
  Input source("abcdef");
  c.setInput(&source);
  c.startSegment("file", "note");
  CHECK(c.compress(3));
  int64_t n = -1;
  const char* hash = c.endSegmentChecksum(&n);
  CHECK(n == 3 && hex(hash, 20) == "a9993e364706816aba3e25717850c26c9cd0d89d");
  c.startSegment();
  CHECK(!c.compress());
  CHECK(c.getSize() == 3);
  CHECK(hex(c.getChecksum(), 20) == "589c22335a381f122d129225f5c0ba3056ed5811");
  CHECK(c.getSize() == 0);
  c.endSegment();
  c.endBlock();
  c.writeTag();
  c.startBlock(header.c_str());
  c.startSegment("empty");
  c.endSegment();
  c.endBlock();

  Decompresser d;
  StringBuffer name, comment, out, h;
  d.setInput(&archive);
  d.setOutput(&out);
  double memory = 0;
  CHECK(d.findBlock(&memory) && memory > 0);
  CHECK(d.stat(8) == 8);
  d.hcomp(&h);
  CHECK(bytes(header) == bytes(h));
  CHECK(d.findFilename(&name) && bytes(name) == "file");
  d.readComment(&comment);
  CHECK(bytes(comment) == "note");
  char checksum[21];
  CHECK(d.decompress(1) && !d.decompress(5));
  CHECK(!d.pcomp(&h));
  d.readSegmentEnd(checksum);
  CHECK(checksum[0] == 1 && !memcmp(checksum + 1, hash, 20));
  CHECK(bytes(out) == "abc" && d.findFilename());
  d.readComment();
  CHECK(!d.decompress());
  d.readSegmentEnd(checksum);
  CHECK(!checksum[0] && bytes(out) == "abcdef");
  CHECK(!d.findFilename() && d.findBlock() && d.findFilename());
  d.readComment();
  d.readSegmentEnd();
  CHECK(!d.findFilename() && !d.findBlock());

  Input original(bytes(archive));
  Decompresser skip;
  skip.setInput(&original);
  CHECK(skip.findBlock() && skip.findFilename());
  skip.readComment();
  skip.readSegmentEnd();
  CHECK(skip.findFilename());
  skip.readComment();
  expectError([&] { skip.decompress(); }, "decompression after skipped segment");
}

#ifndef ZPAQ_HISTORICAL
constexpr const char* incrementProgram =
    "comp 0 0 0 0 0 hcomp halt pcomp test ; a> 255 ifnot a++ out endif halt end";

void independentBlocks() {
  Compressor c;
  StringBuffer archive, output;
  c.setOutput(&archive);
  for (int level : {1, 2}) {
    c.startBlock(incrementProgram, nullptr);
    StringBuffer program;
    CHECK(c.pcomp(&program));
    Input first("A");
    c.setInput(&first);
    c.startSegment("first");
    CHECK(!c.compress());
    c.endSegment();
    c.endBlock();
    c.startBlock(level);
    CHECK(!c.pcomp(&program));
    Input next("Y");
    c.setInput(&next);
    c.startSegment("second");
    CHECK(!c.compress());
    c.endSegment();
    c.endBlock();
  }
  decompress(&archive, &output);
  CHECK(bytes(output) == "BYBY");
}

void verifiedSegment(Decompresser& d, const string& expected, const string& comment="") {
  SHA1 hash;
  StringBuffer output, note;
  d.setOutput(&output);
  d.setSHA1(&hash);
  CHECK(d.findFilename());
  d.readComment(&note);
  CHECK(bytes(note)==comment);
  CHECK(!d.decompress());
  char saved[21]{};
  d.readSegmentEnd(saved);
  CHECK(bytes(output)==expected);
  CHECK(saved[0]==1 && !memcmp(saved+1, hash.result(), 20));
  d.setOutput(nullptr);
  d.setSHA1(nullptr);
}

void explicitPostprocessor() {
  StringBuffer program, scratch;
  Compressor compiler;
  compiler.setOutput(&scratch);
  compiler.startBlock("comp 0 0 0 0 0 hcomp halt pcomp test ; a> 255 ifnot out out endif halt end", nullptr);
  CHECK(compiler.pcomp(&program));
  for (bool prefixed : {true, false}) {
    StringBuffer archive;
    Input source("A");
    Compressor c;
    c.setVerify(true);
    c.setOutput(&archive);
    c.startBlock(incrementProgram, nullptr);
    c.startSegment();
    c.setInput(&source);
    if (prefixed) c.postProcess(program.c_str());
    else c.postProcess(program.c_str()+2, int(program.size())-2);
    CHECK(!c.compress());
    int64_t length=-1;
    c.endSegmentChecksum(&length);
    c.endBlock();
    CHECK(length==2);
    Decompresser d;
    d.setInput(&archive);
    CHECK(d.findBlock());
    verifiedSegment(d, "AA");
  }
}

void blockInputRange() {
  for (const char* method : {"0", "1", "x0,3ci1", "x0,0ci1"}) {
    for (int skip : {0, 2, 6}) {
      StringBuffer src, archive;
      src.write("abcdef", 6);
      for (int i=0; i<skip; ++i) src.get();
      compressBlock(&src, &archive, method, "name", nullptr, true);
      Decompresser d;
      d.setInput(&archive);
      CHECK(d.findBlock());
      verifiedSegment(d, "abcdef", "6");
    }
  }
}

void independentChecksums() {
  for (bool firstChecksum : {false, true}) {
    Compressor c;
    StringBuffer archive;
    c.setVerify(true);
    c.setOutput(&archive);
    c.startBlock("comp 0 0 0 0 0 hcomp halt end", nullptr);
    Input first("abc"), next("yz");
    c.startSegment();
    c.setInput(&first);
    CHECK(!c.compress());
    if (firstChecksum) c.endSegmentChecksum(nullptr, false);
    else {
      c.endSegment();
      CHECK(c.getSize()==3);
    }
    c.startSegment();
    c.setInput(&next);
    CHECK(!c.compress());
    int64_t size=0;
    c.endSegmentChecksum(&size);
    c.endBlock();
    CHECK(size==2);
    Decompresser d;
    d.setInput(&archive);
    CHECK(d.findBlock() && d.findFilename());
    d.readComment();
    CHECK(!d.decompress());
    d.readSegmentEnd();
    verifiedSegment(d, "yz");
  }
}
#endif

// A loaded PCOMP program persists across calls and segments. OUT, HALT
// emits 0xff for the end marker, even when the segment has no input.
void postprocessedSegments(bool program) {
  StringBuffer stream;
  Compressor c;
  c.setOutput(&stream);
  c.startBlock("comp 0 0 0 0 0 hcomp halt end", nullptr);
  const string payloads[] = {"abc", "", string(65536, 'x')};
  for (size_t i = 0; i < std::size(payloads); ++i) {
    const auto& payload = payloads[i];
    Input input(payload);
    c.setInput(&input);
    c.startSegment();
    if (i == 0 && program) c.postProcess("\x39\x38", 2);
    CHECK(!c.compress());
    SHA1 expected;
    expected.write(payload.data(), payload.size());
    if (program) expected.put(255);
    c.endSegment(expected.result());
  }
  c.endBlock();

  Decompresser d;
  d.setInput(&stream);
  SHA1 hash;
  d.setSHA1(&hash);
  CHECK(d.findBlock());
  for (const auto& payload : payloads) {
    Output out;
    d.setOutput(&out);
    CHECK(d.findFilename());
    d.readComment();
    CHECK(d.decompress(0) && out.data.empty());
    if (!payload.empty()) CHECK(d.decompress(1));
    while (d.decompress(17)) {}
    CHECK(out.data == (program ? payload + char(255) : payload));
    char checksum[21];
    d.readSegmentEnd(checksum);
    CHECK(checksum[0] == 1 && !memcmp(checksum + 1, hash.result(), 20));
  }
  CHECK(!d.findFilename() && !d.findBlock());
}

// Track observable Reader/Writer boundaries as well as the resulting bytes.
// A full encoder frame is pending until the next byte or the segment end.
// The decoder flushes full 16 KiB output buffers immediately, including a
// final zero-byte callback if the payload ends exactly on a boundary.
void unmodeledFrames() {
  struct Chunked: Input {
    int limit;
    Chunked(const string& s, int n): Input(s), limit(n) {}
    int read(char* p, int n) override {
      return Reader::read(p, n<limit ? n : limit);
    }
  };
  struct Trace: Output {
    std::vector<int> writes;
    void write(const char* p, int n) override {
      writes.push_back(n);
      data.append(p, n);
    }
  };
  for (int n : {0, 1, 17, 16383, 16384, 16385, 65534, 65535, 65536, 65537, 131072}) {
    string data;
    for (int i=0; i<n; ++i) data+=char(i*31+7);
    SHA1 expected;
    expected.write(data.data(), n);
    const string digest(expected.result(), 20);
    string encoded;
    for (bool verify : {false, true}) {
      Trace output;
      Chunked input(data, verify ? 17 : 16384);
      Compressor c;
      c.setInput(&input);
      c.setOutput(&output);
      c.setVerify(verify);
      c.startBlock("comp 0 0 0 0 0 hcomp halt end", nullptr);
      c.startSegment("data", "comment");
      output.writes.clear();
      CHECK(c.compress(0) && !input.pos);
      CHECK(c.compress(n) && input.pos==size_t(n));
      CHECK(output.writes==std::vector<int>(n/65536, 65536));
      CHECK(!c.compress());
      if (verify) {
        int64_t size=0;
        CHECK(!memcmp(c.endSegmentChecksum(&size), digest.data(), 20));
        CHECK(size==n);
      }
      else c.endSegment(digest.data());
      c.endBlock();
      std::vector<int> lengths(n/65536, 65536);
      lengths.push_back(n%65536+1);
      CHECK(output.writes==lengths);
      if (verify) CHECK(encoded==output.data);
      else encoded=output.data;
    }

    // Skipping must resume from the precise unread position, even when
    // the request ended on the last payload byte or crossed a frame.
    if (n>=17) {
      Input source(encoded);
      Decompresser skip;
      skip.setInput(&source);
      CHECK(skip.findBlock() && skip.findFilename());
      skip.readComment();
      CHECK(skip.decompress(n>65536 ? 65536 : 17));
      char saved[21];
      skip.readSegmentEnd(saved);
      CHECK(saved[0]==1 && !memcmp(saved+1, digest.data(), 20));
      CHECK(!skip.findFilename() && !skip.findBlock());
    }

    for (int chunk : {1, 17, 65536}) {
      Chunked source(encoded, chunk);
      Trace output;
      Decompresser d;
      SHA1 actual;
      d.setInput(&source);
      d.setOutput(&output);
      d.setSHA1(&actual);
      CHECK(d.findBlock() && d.findFilename());
      d.readComment();
      CHECK(d.decompress(0) && output.writes.empty());
      if (n>=17) CHECK(d.decompress(1) && d.decompress(16) && d.decompress(n-17));
      else CHECK(d.decompress(n));
      std::vector<int> lengths(n/16384, 16384);
      CHECK(output.writes==lengths);
      CHECK(!d.decompress(1));
      lengths.push_back(n%16384);
      CHECK(output.writes==lengths && output.data==data);
      char saved[21];
      d.readSegmentEnd(saved);
      CHECK(saved[0]==1 && !memcmp(saved+1, digest.data(), 20));
      CHECK(!memcmp(actual.result(), digest.data(), 20));
      CHECK(!d.findFilename() && !d.findBlock());
    }
  }
}

void cryptoSlices(std::ostream* trace=nullptr) {
  string data;
  for (int i=0; i<16387; ++i) data+=char(i*73+29);
  for (int n : {0, 1, 55, 56, 63, 64, 65, 127, 128, 129, 16384}) {
    SHA1 reference;
    for (int i=0; i<n; ++i) reference.put(U8(data[i+1]));
    const string digest(reference.result(), 20);
    if (trace) trace->write(digest.data(), digest.size());
    for (int begin : {0, 1, 15, 31, 63, 64}) {
      if (begin>n) continue;
      SHA1 actual;
      for (int i=0; i<begin; ++i) actual.put(U8(data[i+1]));
      actual.write(data.data()+1+begin, n-begin);
      CHECK(actual.usize()==uint64_t(n));
      CHECK(!memcmp(actual.result(), digest.data(), 20));
      CHECK(actual.usize()==0);
    }
  }

  // Check unaligned buffers, partial final blocks, and the carry from
  // the low 32 bits of the AES counter at byte offset 2^36.
  for (int keySize : {16, 24, 32}) {
    AES_CTR cipher(data.data()+1, keySize, data.data()+3);
    for (U64 start : {U64(0), U64(1), U64(15), U64(16), (U64(1)<<36)-7}) {
      for (int n : {0, 1, 15, 16, 17, 63, 64, 65, 16384}) {
        string whole=data;
        cipher.encrypt(whole.data()+1, n, start);
        if (trace) trace->write(whole.data()+1, n);
        CHECK(whole[0]==data[0] && whole.substr(n+1)==data.substr(n+1));
        for (int i=0; i<n; ) {
          const int chunk=n-i>13 ? 13 : n-i;
          cipher.encrypt(whole.data()+1+i, chunk, start+i);
          i+=chunk;
        }
        CHECK(whole==data);
      }
    }
  }
}

// A short read, temporary EOF, or a failing sink must be observed at the
// same point even when an entire frame fits in a single buffer.
void codecCallbacks() {
  struct InterruptedInput: Input {
    using Input::Input;
    int requests=0;
    int read(char* p, int n) override {
      ++requests;
      if (requests==2) return 0;
      return Reader::read(p, n<17 ? n : 17);
    }
  };
  struct InvalidInput: Reader {
    int get() override { return -1; }
    int read(char*, int n) override { return n+1; }
  };
  struct Reject: Output {
    int count=0;
    void write(const char*, int n) override {
      count=n;
      throw Failure("write interrupted");
    }
  };
  const string payload(65536, 'x');
  InterruptedInput input(payload);
  StringBuffer archive;
  Compressor c;
  c.setInput(&input);
  c.setOutput(&archive);
  c.startBlock("comp 0 0 0 0 0 hcomp halt end", nullptr);
  c.startSegment();
  CHECK(!c.compress() && input.pos==17);
  CHECK(c.compress(65536-17) && input.pos==65536);
  c.endSegment();
  c.endBlock();
  Output restored;
  decompress(&archive, &restored);
  CHECK(restored.data==payload);

  InvalidInput invalid;
  Reject sink;
  Compressor second;
  second.setOutput(&sink);
  second.setInput(&invalid);
  second.startBlock("comp 0 0 0 0 0 hcomp halt end", nullptr);
  second.startSegment();
  expectError([&] { second.compress(17); }, "invalid read size");
  Input all(payload);
  second.setInput(&all);
  expectError([&] { second.compress(); }, "write interrupted");
  CHECK(sink.count==65536 && all.pos==payload.size());

  Input encoded(bytes(archive));
  expectError([&] { decompress(&encoded, &sink); }, "write interrupted");
  CHECK(sink.count==16384);
  Input cut(bytes(archive).substr(0, archive.size()-100));
  Output prefix;
  expectError([&] { decompress(&cut, &prefix); }, "missing end of segment marker");
  CHECK(prefix.data==payload.substr(0, prefix.data.size()));
  CHECK(prefix.data.size()>16384 && prefix.data.size()<payload.size());
}

void transformBoundaries() {
  // Incompressible prefixes reach the 4096-byte literal limit and cross
  // the 16 KiB buffer size. Repeated bytes at the end also exercise matches.
  string data;
  U32 state = 715;
  for (int i = 0; i < 16385; ++i) {
    state = state * 1664525u + 1013904223u;
    data += char(state >> 24);
  }
  data += data;
  // Concatenated complete block encodings from 53b7731, one digest per method.
  const struct { const char* method; const char* digest; } cases[] = {
    {"x0,1,4,0,3,18", "e84176be4c712b90df057d1712bf39d6a7de6ebb"},
    {"x0,2,4,0,3,18", "521a728e867f4280ce1eaba8e15649819c242833"},
    {"x0,1,4,0,4,21,1", "af716e3185fc2b4f8b02e17a191eae9c6f2319ed"},
    {"x0,2,4,0,4,21,1c0,0,511i2", "02de85839a93180db8736ac082edecf0219d1f0c"},
  };
  for (const auto& [method, digest] : cases) {
    SHA1 hash;
    for (int n : {0, 4095, 4096, 4097, 16383, 16384, 16385, 32770}) {
      StringBuffer raw, stream;
      raw.write(data.data(), n);
      compressBlock(&raw, &stream, method, "data", nullptr, false);
      hash.write(stream.c_str(), stream.size());
      Output restored;
      decompress(&stream, &restored);
      CHECK(restored.data == data.substr(0, n));
    }
    CHECK(hex(hash.result(), 20) == digest);
  }
}

void methods() {
  string text;
  for (int i = 0; i < 128; ++i) {
    text += "A text with words and repeats, 123. ";
    text += string("\xe8\x12\x12\x00\x00\xe9\x00\xff\xff\xff", 10);
    text += char(i);
  }
  const char* methods[] = {"0", "1", "2", "3", "4", "5", "x0,0", "x0,1,4,0,3,18",
      "x0,2,4,0,4,21,1c0,0,511i2", "x0,3ci1", "x0,4", "x0,5,4,0,3,18",
      "x0,6,5,0,3,18", "x0,7ci1", "x0c0,0,255c5,2,255t4,24i1m5s5",
      "30,80,1", "40,90,2", "50,160,1", "20,0,0"};
  for (const char* method: methods) {
    StringBuffer raw, stream;
    raw.write(text.data(), int(text.size()));
    compressBlock(&raw, &stream, method, "file", "note", false);
    Output restored;
    decompress(&stream, &restored);
    CHECK(restored.data == text);

    // Loading the postprocessor with a zero-byte request must not consume
    // payload. Repeated calls must resume both plain and PCOMP streams.
    Input copy(bytes(stream));
    Output partial;
    Decompresser reader;
    reader.setInput(&copy);
    reader.setOutput(&partial);
    CHECK(reader.findBlock() && reader.findFilename());
    reader.readComment();
    CHECK(reader.decompress(0) && partial.data.empty());
    CHECK(reader.decompress(1));
    while (reader.decompress(17)) {}
    reader.readSegmentEnd();
    CHECK(partial.data == text && !reader.findFilename() && !reader.findBlock());
  }
  const int block = (1<<20) - 4096;
  Input in(string(block + 1, 'z'));
  StringBuffer stream;
  compress(&in, &stream, "00", "name", "metadata");
  Decompresser d;
  d.setInput(&stream);
  for (int i = 0; i < 2; ++i) {
    StringBuffer name, comment, out;
    CHECK(d.findBlock() && d.findFilename(&name));
    d.readComment(&comment);
    CHECK(bytes(name) == (i ? "" : "name"));
    CHECK(bytes(comment) == (i ? "1" : "1044480 metadata"));
    d.setOutput(&out);
    CHECK(!d.decompress());
    CHECK(bytes(out) == string(i ? 1 : block, 'z'));
    char end[21];
    d.readSegmentEnd(end);
    CHECK(end[0] == 1 && !d.findFilename());
  }
  CHECK(!d.findBlock());
  Input empty("");
  Output nothing;
  compress(&empty, &nothing, "0");
  CHECK(nothing.data.empty());
}

string execute(string program, U32 value) {
  ZPAQL machine, post;
  string source = "comp 4 4 0 0 0 hcomp " + program + " halt end";
  Compiler compiler(source.c_str(), 0, machine, post, 0);
  Output out;
  machine.inith();
  machine.output = &out;
  machine.run(value);
  machine.flush();
  // Run the same program through the independent tracing interface.
  machine.output = nullptr;
  machine.inith();
  Output trace;
  machine.output = &trace;
  int steps = 0;
  while (machine.step(value, steps == 0)) CHECK(++steps < 1000);
  machine.flush();
  CHECK(trace.data == out.data);
  return out.data;
}

void language() {
  ZPAQL machine, post;
  Compiler compiler("comp 0 0 0 0 0 hcomp a++ out halt end", 0, machine, post, 0);
  machine.inith();
  Output trace;
  machine.output = &trace;
  CHECK(machine.step('A', 1) == 1);
  machine.flush();
  CHECK(trace.data.empty());
  CHECK(machine.step(0, 0) == 1);
  machine.flush();
  CHECK(trace.data == "B" && machine.step(0, 0) == 0);
  CHECK(execute("a+= 128 out a>>= 8 out", 5) == string("\x85\x00", 2));
  CHECK(execute("*b= 65 *b<>a out a=*b out", 66) == "AB");
  CHECK(execute("do out a-- a> 0 while", 3) == string("\3\2\1", 3));
  CHECK(execute("a== 1 ifl a= 65 elsel a= 66 endif out", 1) == "A");
  CHECK(execute("a== 1 ifnot a= 65 else a= 66 endif out", 1) == "B");
  CHECK(execute("a/= 0 out a%= 0 out", 42) == string(2, '\0'));
  // All register, memory and immediate operands use the same arithmetic.
  const char* operands[] = {"a","b","c","d","*b","*c","*d"," 3"};
  const char* ops[] = {"+=", "-=", "*=", "/=", "%=", "&=", "&~", "|=", "^=", "<<=", ">>=", "==", "<", ">"};
  const int answers[] = {6,0,9,1,0,3,0,3,0,24,0,1,0,0};
  for (int i = 0; i < 14; ++i) {
    for (const char* operand: operands) {
      string code = "b=a c=a d=a *b=a *c=a *d=a a" + string(ops[i]) + operand;
      if (i >= 11) code += " if a= 1 else a=0 endif";
      CHECK(execute(code + " out", 3) == string(1, char(answers[i])));
    }
  }
  const char* invalid[][2] = {{"unknown", "unexpected"}, {"a= 256", "number too high"},
      {"a= -1", "number too low"}, {"a= b", "expected a number"},
      {"endif", "unmatched IF or DO"}, {"while", "unmatched IF or DO"}};
  for (const auto& test: invalid)
    expectError([&] { execute(test[0], 0); }, test[1]);
#ifdef NOJIT
  expectError([] { execute("error", 0); }, "ZPAQL execution error");
#else
  // The x86 JIT reports the opcode error directly from its return code.
  expectError([] { execute("error", 0); }, "Bad ZPAQL opcode");
#endif
  for (const string& bad: {string("zPQ\3\1"), string("zPQ\2\2")}) {
    Input invalid(bad);
    Output out;
    expectError([&] { decompress(&invalid, &out); }, "unsupported");
  }
}

int main(int argc, char** argv) {
  try {
    if (argc == 2 && string(argv[1]) == "--unnamed") {
      Input in("unnamed stream");
      Output out;
      compress(&in, &out, "0");
      std::cout << out.data;
      return 0;
    }
    if (argc == 2 && string(argv[1]) == "--crypto-trace") {
      cryptoSlices(&std::cout);
      return std::cout ? 0 : 1;
    }
    buffers();
    crypto();
    postProcessor();
    builtinModels();
    segments();
#ifndef ZPAQ_HISTORICAL
    independentBlocks();
    explicitPostprocessor();
    blockInputRange();
    independentChecksums();
#endif
    postprocessedSegments(true);
    postprocessedSegments(false);
    unmodeledFrames();
    codecCallbacks();
    cryptoSlices();
    transformBoundaries();
    methods();
    language();
    std::cout << "libzpaq contracts passed\n";
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
