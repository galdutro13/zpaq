// Differential tests and in-memory ZPAQ block timings on synthetic inputs.
#include "libzpaq/config.h"
#include <chrono>
#include <fstream>
#include <random>
#include <stdexcept>
#include <string>
#include <cstdio>
#include <cstring>

void libzpaq::error(const char* msg) { throw std::runtime_error(msg); }
using namespace libzpaq;
using Clock=std::chrono::steady_clock;
void check(bool ok,const char* msg) { if (!ok) throw std::runtime_error(msg); }
int main(int argc,char** argv) {
  check(argc==4,"arguments: method corpus bytes");
  std::mt19937 gen(715);
  std::string data;
  const size_t goal=std::stoul(argv[3]);
  if (std::string(argv[2])=="records") {
    while (data.size()<goal)
      data+="id="+std::to_string(data.size())+" value="+std::to_string(gen()%10000)+" field=ZPAQ\n";
  } else {
    while (data.size()<goal) data+=char(gen()&255);
  }
  data.resize(goal);
  StringBuffer in, archive, decoded;
  in.write(data.data(),int(data.size()));
  const auto a=Clock::now();
  compressBlock(&in,&archive,argv[1],"data",nullptr,false);
  const auto b=Clock::now();
  decompress(&archive,&decoded);
  const auto c=Clock::now();
  check(decoded.size()==goal && !std::memcmp(data.data(),decoded.c_str(),goal),"round-trip failed");
  std::ofstream out("archive.zpaq", std::ios::binary);
  out.write(archive.c_str(),archive.size());
  out.close();
  check(out.good(),"cannot save test archive");
  std::printf("%lld %lld\n",
      (long long)std::chrono::duration_cast<std::chrono::nanoseconds>(b-a).count(),
      (long long)std::chrono::duration_cast<std::chrono::nanoseconds>(c-b).count());
}
