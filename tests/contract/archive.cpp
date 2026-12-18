#include "archive/deduplication.h"
#include "archive/io.h"
#include "archive/journal.h"
#include "archive/reader.h"
#include "archive/selection.h"
#include "platform/time.h"

using namespace zpaq;

void libzpaq::error(const char* message) { throw std::runtime_error(message); }

#define CHECK(condition) do { if (!(condition)) throw std::runtime_error(#condition); } while (0)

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

int main() {
  try {
    selection();
    fragments();
    journal();
    puts("archive contracts passed");
  } catch (const std::exception& e) {
    fprintf(stderr, "%s\n", e.what());
    return 1;
  }
}
