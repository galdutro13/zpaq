// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "cli/arguments.h"
#include "platform/threads.h"

namespace zpaq {

#define ZPAQ_VERSION "7.15"

static const char* hashPassword(const char* text, PasswordHash& digest) {
  libzpaq::SHA256 sha256;
  for (const char* p=text; *p; ++p) sha256.put(*p);
  memcpy(digest.data(), sha256.result(), digest.size());
  return digest.data();
}

// Consume the numeric version or the date and its optional time components.
static void readVersion(Options& options, int& i, int argc, const char** argv) {
  // Read digits from multiple args and fill in leading zeros
  options.version=0;
  int digits=0;
  if (argv[i+1][0]=='-') {  // negative version
    options.version=atol(argv[i+1]);
    if (options.version>-1) usage(options.threads, options.date);
    ++i;
  }
  else {  // positive version or date
    while (++i<argc && argv[i][0]!='-') {
      for (int j=0; ; ++j) {
        if (isdigit(argv[i][j])) {
          options.version=options.version*10+argv[i][j]-'0';
          ++digits;
        }
        else {
          if (digits==1) options.version=options.version/10*100+options.version%10;
          digits=0;
          if (argv[i][j]==0) break;
        }
      }
    }
    --i;
  }

  // Append default time
  if (options.version>=19000000LL     && options.version<=29991231LL)
    options.version=options.version*100+23;
  if (options.version>=1900000000LL   && options.version<=2999123123LL)
    options.version=options.version*100+59;
  if (options.version>=190000000000LL && options.version<=299912312359LL)
    options.version=options.version*100+59;
  if (options.version>9999999) {
    if (options.version<19000101000000LL || options.version>29991231235959LL) {
      fflush(stdout);
      fprintf(stderr,
        "Version date %1.0f must be 19000101000000 to 29991231235959\n",
         double(options.version));
      exit(1);
    }
    options.date=options.version;
  }
}

void parseArguments(Options& options, int argc, const char** argv) {
  printf("zpaq v" ZPAQ_VERSION " journaling archiver, compiled "
         __DATE__ "\n");

  // Get date
  time_t now=time(NULL);
  tm* t=gmtime(&now);
  options.date=(t->tm_year+1900)*10000000000LL+(t->tm_mon+1)*100000000LL
      +t->tm_mday*1000000+t->tm_hour*10000+t->tm_min*100+t->tm_sec;

  // Get optional options
  for (int i=1; i<argc; ++i) {
    const string opt=argv[i];  // read command
    if ((opt=="add" || opt=="extract" || opt=="list" || opt=="convert"
         || opt=="a" || opt=="x" || opt=="l" || opt=="c")
        && i<argc-1 && argv[i+1][0]!='-' && options.command==0) {
      options.command=opt[0];
      if (opt=="extract") options.command='x';
      options.archive=argv[++i];  // append ".zpaq" to archive if no extension
      const char* slash=strrchr(argv[i], '/');
      const char* dot=strrchr(slash ? slash : argv[i], '.');
      if (!dot && options.archive!="") options.archive+=".zpaq";
      while (++i<argc && argv[i][0]!='-')  // read filename args
        options.files.push_back(argv[i]);
      --i;
    }
    else if (opt.size()<2 || opt[0]!='-') usage(options.threads, options.date);
    else if (opt=="-all") {
      options.all=4;
      if (i<argc-1 && isdigit(argv[i+1][0])) options.all=atoi(argv[++i]);
    }
    else if (opt=="-force" || opt=="-f") options.force=true;
    else if (opt=="-fragment" && i<argc-1) options.fragment=atoi(argv[++i]);
    else if (opt=="-index" && i<argc-1) options.index=argv[++i];
    else if (opt=="-key" && i<argc-1) {
      options.password=hashPassword(argv[++i], options.password_string);
    }
    else if (opt=="-method" && i<argc-1) options.method=argv[++i];
    else if (opt[1]=='m') options.method=argv[i]+2;
    else if (opt=="-noattributes") options.noattributes=true;
    else if (opt=="-not") {  // read notfiles
      while (++i<argc && argv[i][0]!='-') {
        if (argv[i][0]=='=') options.nottype=argv[i];
        else options.notfiles.push_back(argv[i]);
      }
      --i;
    }
    else if (opt=="-only") {  // read onlyfiles
      while (++i<argc && argv[i][0]!='-')
        options.onlyfiles.push_back(argv[i]);
      --i;
    }
    else if (opt=="-repack" && i<argc-1) {
      options.repack=argv[++i];
      if (i<argc-1 && argv[i+1][0]!='-') {
        options.new_password=hashPassword(argv[++i], options.new_password_string);
      }
    }
    else if (opt=="-summary" && i<argc-1) options.summary=atoi(argv[++i]);
    else if (opt[1]=='s') options.summary=atoi(argv[i]+2);
    else if (opt=="-test") options.dotest=true;
    else if (opt=="-to") {  // read tofiles
      while (++i<argc && argv[i][0]!='-')
        options.tofiles.push_back(argv[i]);
      if (options.tofiles.size()==0) options.tofiles.push_back("");
      --i;
    }
    else if (opt=="-threads" && i<argc-1) options.threads=atoi(argv[++i]);
    else if (opt[1]=='t') options.threads=atoi(argv[i]+2);
    else if (opt=="-until" && i+1<argc)
      readVersion(options, i, argc, argv);
    else {
      printf("Unknown option ignored: %s\n", argv[i]);
      usage(options.threads, options.date);
    }
  }

  // Set threads
  if (options.threads<1) options.threads=numberOfProcessors();

  // Test date
  if (now==-1 || options.date<19000000000000LL || options.date>30000000000000LL)
    error("date is incorrect, use -until YYYY-MM-DD HH:MM:SS to set");
}

}  // namespace zpaq
