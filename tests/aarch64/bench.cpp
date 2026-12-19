// One invocation measures *one* library operation, with no warm code cache by default.
#include "libzpaq.h"
#ifdef J5_STAGE
#include "stage.hpp"
#endif
#include <cstdlib>
#include <cstdio>
#include <chrono>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>
#include <cstring>
#include <sys/resource.h>

using namespace libzpaq;
using Clock=std::chrono::steady_clock;
void libzpaq::error(const char* msg) {throw std::runtime_error(msg);}
static std::string readFile(const char* path) {
  std::ifstream f(path,std::ios::binary|std::ios::ate);
  if (!f) throw std::runtime_error("open");
  std::string s(size_t(f.tellg()),'\0');
  f.seekg(0);
  if (!f.read(s.data(),s.size())) throw std::runtime_error("read");
  return s;
}
static long long usec(const rusage& r) {
  return 1000000ll*(r.ru_utime.tv_sec+r.ru_stime.tv_sec)+r.ru_utime.tv_usec+r.ru_stime.tv_usec;
}
int main(int argc,char** argv) try {
  if (argc<6 || argc>7) throw std::runtime_error("make|c|d method input archive loops [chunks]");
  std::string action=argv[1];
  const bool make=action=="make", enc=make || action=="c";
  if (!enc && action!="d") throw std::runtime_error("action");
  const auto data=readFile(argv[3]), golden=make ? std::string() : readFile(argv[4]);
  const int loops=std::stoi(argv[5]);
  const int chunks=argc==7 ? std::stoi(argv[6]):0;
  if (loops<1 || (make && loops!=1)) throw std::runtime_error("loops");
  long long total=0, cpu=0, size=0;
  for (int i=0;i<loops;++i) {
    StringBuffer input,output;
    const auto& source=enc?data:golden;
    input.write(source.data(),int(source.size()));
    rusage x{},y{};
    getrusage(RUSAGE_SELF,&x);
#ifdef J5_STAGE
    j5stage::counters={};
#endif
    const auto t0=Clock::now();
    if (enc) compressBlock(&input,&output,argv[2],"payload",nullptr,true);
    else if (!chunks) decompress(&input,&output);
    else {
      Decompresser d;
      d.setInput(&input); d.setOutput(&output);
      while (d.findBlock()) while (d.findFilename()) {
        d.readComment();
        while(d.decompress(chunks)) {}
        d.readSegmentEnd();
      }
    }
    const auto t1=Clock::now();
    getrusage(RUSAGE_SELF,&y);
#ifdef J5_STAGE
    j5stage::counters.save();
#endif
    total+=std::chrono::duration_cast<std::chrono::nanoseconds>(t1-t0).count();
    cpu+=usec(y)-usec(x);
    size=output.size();
    if (make) {
      std::ofstream out(argv[4],std::ios::binary);
      out.write(output.c_str(),output.size()); out.close();
      if (!out) throw std::runtime_error("save");
    } else {
      const auto& check=enc?golden:data;
      if (output.size()!=check.size() || std::memcmp(output.c_str(),check.data(),check.size()))
        throw std::runtime_error("different bytes");
    }
  }
  std::printf("%lld %lld %lld\n",total,cpu*1000,size);
  return 0;
} catch (const std::exception& ex) {
  std::fprintf(stderr,"lab: %s\n",ex.what());return 2;
}
