// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "cli/commands.h"
#include "cli/arguments.h"
#include "archive/reader.h"
#include "archive/operations.h"
#include "platform/filesystem.h"

namespace zpaq {

int runCommand(int argc, const char** argv) {
  Options options;
  parseArguments(options, argc, argv);

  // Resolve a negative version against a complete, independent history.
  if (options.version<0) {
    const int64_t relative=options.version;
    options.version=DEFAULT_VERSION;
    ArchiveState history;
    readArchive(options, history, options.archive.c_str());
    options.version=relative+history.versions.size()-1;
    printf("Version %1.0f\n", options.version+.0);
  }
  initStreams();
  if (options.command=='a' && !options.files.empty()) return add(options);
  if (options.command=='x') return extract(options);
  if (options.command=='l') return list(options);
  usage(options.threads, options.date);
  return 0;
}

}  // namespace zpaq
