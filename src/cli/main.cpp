// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "cli/commands.h"
#include "platform/time.h"

// Handle errors in libzpaq and elsewhere
void libzpaq::error(const char* msg) {
  if (strstr(msg, "ut of memory")) throw std::bad_alloc();
  throw std::runtime_error(msg);
}

using namespace zpaq;

int main(int argc, const char** argv) {
  global_start=mtime();  // get start time
  int errorcode=0;
  try {
    errorcode=runCommand(argc, argv);
  }
  catch (std::exception& e) {
    fflush(stdout);
    fprintf(stderr, "zpaq error: %s\n", e.what());
    errorcode=2;
  }
  fflush(stdout);
  fprintf(stderr, "%1.3f seconds %s\n", (mtime()-global_start)/1000.0,
      errorcode>1 ? "(with errors)" :
      errorcode>0 ? "(with warnings)" : "(all OK)");
  return errorcode;
}
