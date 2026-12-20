// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "cli/arguments.h"
#include "platform/encoding.h"
#include "platform/threads.h"
#include "platform/time.h"
#include <charconv>

namespace zpaq {

#define ZPAQ_VERSION "7.15"

static const char* hashPassword(const char* text, PasswordHash& digest) {
#ifndef unix
  const auto original=windowsPasswordBytes(text);
  text=original.c_str();
#endif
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
  bool any=false;
  if (argv[i+1][0]=='-') {  // negative version
    const char* arg=argv[i+1];
    const auto [p,ec]=std::from_chars(arg, arg+strlen(arg), options.version);
    if (ec!=std::errc{} || *p || options.version>-1) usage(options.threads, options.date);
    ++i;
  }
  else {  // positive version or date
    while (++i<argc && argv[i][0]!='-') {
      for (int j=0; ; ++j) {
        const unsigned char c=argv[i][j];
        if (isdigit(c)) {
          if (options.version>9999999999999LL) usage(options.threads, options.date);
          any=true;
          options.version=options.version*10+argv[i][j]-'0';
          ++digits;
        }
        else {
          if (c && !isspace(c) && !ispunct(c) && c!='T') usage(options.threads, options.date);
          if (digits==1) options.version=options.version/10*100+options.version%10;
          digits=0;
          if (argv[i][j]==0) break;
        }
      }
    }
    --i;
    if (!any) usage(options.threads, options.date);
  }

  // Append default time
  if (options.version>=19000000LL     && options.version<=29991231LL)
    options.version=options.version*100+23;
  if (options.version>=1900000000LL   && options.version<=2999123123LL)
    options.version=options.version*100+59;
  if (options.version>=190000000000LL && options.version<=299912312359LL)
    options.version=options.version*100+59;
  if (options.version>9999999) {
    if (!validDate(options.version)) {
      fflush(stdout);
      fprintf(stderr,
        "Version date %1.0f must be a valid UTC date from 19000101000000 to 29991231235959\n",
         double(options.version));
      exit(1);
    }
    options.date=options.version;
  }
}

static void readMethod(Options& options, const char* value, bool longForm) {
  options.method=value;
  const string& method=options.method;
  if (method.empty() || method.front()=='-') usage(options.threads, options.date);
  const bool custom=method[0]=='s' || method[0]=='x';
  if (!custom && !isdigit(static_cast<unsigned char>(method[0]))) {
    if (longForm) error("-method must begin with 0..5, x, s");
    usage(options.threads, options.date);
  }
  if (method.find_first_not_of(custom ? "0123456789.,ciawmst" : "0123456789", 1)
      !=string::npos) usage(options.threads, options.date);
  options.blockExponent=(!custom && method[0]>='2') ? 6 : 4;
  if (method.size()>1) {
    options.blockExponent=0;
    if (isdigit(static_cast<unsigned char>(method[1]))) {
      const auto parsed=std::from_chars(method.data()+1, method.data()+method.size(),
                                        options.blockExponent);
      if (parsed.ec!=std::errc{} || options.blockExponent>11)
        error("blocksize must be 0..11");
    }
  }
}

void parseArguments(Options& options, int argc, const char** argv) {
  printf("zpaq v" ZPAQ_VERSION " journaling archiver, compiled "
         __DATE__ "\n");

  // Get date
  time_t now=time(NULL);
  options.date=decimal_time(now);

  const auto number=[&](const char* text) {
    int value=0;
    const auto [end, ec]=std::from_chars(text, text+strlen(text), value);
    if (ec!=std::errc{} || *end) usage(options.threads, options.date);
    return value;
  };

  // Get optional options
  for (int i=1; i<argc; ++i) {
    const string opt=argv[i];  // read command
    const auto operand=[&](const char* full) {
      if (opt!=full) return argv[i]+2;
      if (++i>=argc) usage(options.threads, options.date);
      return argv[i];
    };
    const auto outputName=[&] {
      if (++i>=argc || !argv[i][0] || argv[i][0]=='-') usage(options.threads, options.date);
      return argv[i];
    };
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
      if (i<argc-1 && isdigit(argv[i+1][0])) options.all=number(argv[++i]);
    }
    else if (opt=="-force" || opt=="-f") options.force=true;
    else if (opt=="-fragment" && i<argc-1) options.fragment=number(argv[++i]);
    else if (opt=="-index") options.index=outputName();
    else if (opt=="-key" && i<argc-1) {
      options.password=hashPassword(argv[++i], options.password_string);
    }
    else if (opt[1]=='m') readMethod(options, operand("-method"), opt=="-method");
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
    else if (opt=="-repack") {
      options.repack=outputName();
      if (i<argc-1 && argv[i+1][0]!='-') {
        options.new_password=hashPassword(argv[++i], options.new_password_string);
      }
    }
    else if (opt[1]=='s') options.summary=number(operand("-summary"));
    else if (opt=="-test") options.dotest=true;
    else if (opt=="-to") {  // read tofiles
      while (++i<argc && argv[i][0]!='-')
        options.tofiles.push_back(argv[i]);
      if (options.tofiles.size()==0) options.tofiles.push_back("");
      --i;
    }
    else if (opt[1]=='t') {
      options.threads=number(operand("-threads"));
      if (options.threads<0) usage(options.threads, options.date);
    }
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
