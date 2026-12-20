// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "cli/commands.h"
#include "cli/arguments.h"
#include "archive/reader.h"
#include "archive/operations.h"
#include "archive/io.h"
#include "platform/filesystem.h"

namespace zpaq {

int runCommand(int argc, const char** argv) {
  Options options;
  parseArguments(options, argc, argv);
  if (options.index && options.version!=DEFAULT_VERSION)
    error("cannot use -index with -until");
  if (options.repack && options.all &&
      (!options.files.empty() || !options.tofiles.empty() || !options.onlyfiles.empty() ||
       !options.notfiles.empty() || !options.nottype.empty() || options.noattributes ||
       options.version!=DEFAULT_VERSION || !options.method.empty()))
    error("-repack -all does not allow partial copy");

  // Lock the authoritative history before resolving even a relative version.
  // If it does not exist, add must use exclusive creation instead.
  FileHandle updateLock;
  if (options.command=='a' && !options.files.empty()) {
    const string history=options.index ? options.index : subpart(options.archive, 1);
    if (exists(history)) {
      updateLock.open(history.c_str(), RB);
      if (!updateLock) ioerr(history.c_str());
      updateLock.lockForUpdate();
    }
  }

  // Resolve a negative version against a complete, independent history.
  if (options.version<0) {
    const int64_t relative=options.version;
    options.version=DEFAULT_VERSION;
    ArchiveState history;
    int readErrors=0;
    readArchive(options, history, options.archive.c_str(), &readErrors);
    if (readErrors) error("cannot resolve a relative version from an incomplete index");
    options.version=relative+history.versions.size()-1;
    printf("Version %1.0f\n", options.version+.0);
  }
  initStreams();
  if (options.command=='a' && !options.files.empty()) return add(options, bool(updateLock));
  if (options.command=='x') return extract(options);
  if (options.command=='l') return list(options);
  usage(options.threads, options.date);
  return 0;
}

}  // namespace zpaq
