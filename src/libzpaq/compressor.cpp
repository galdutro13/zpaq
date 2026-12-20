// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "libzpaq.h"
#include "postprocessor.h"
#include <span>
#ifdef ZPAQ_JIT_A64
#include "aarch64/options.hpp"
#include "libzpaq/transforms.h"
#endif
#if defined(ZPAQ_NATIVE_A64) || (defined(ZPAQ_JIT_A64) && ZPAQ_A64_POLICY == 3)
#include <algorithm>
#include <typeinfo>
#endif
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_FRAME_RESERVE)
#include "aarch64/growth.hpp"
#include <cstdlib>
#endif
#ifdef ZPAQ_A64_TRACE
#include "aarch64/trace.hpp"
#endif

namespace libzpaq {

///////////////////// Compressor //////////////////////

// Write 13 byte start tag
// "\x37\x6B\x53\x74\xA0\x31\x83\xD3\x8C\xB2\x28\xB0\xD3"
void Compressor::writeTag() {
  assert(state==INIT);
  enc.out->put(0x37);
  enc.out->put(0x6b);
  enc.out->put(0x53);
  enc.out->put(0x74);
  enc.out->put(0xa0);
  enc.out->put(0x31);
  enc.out->put(0x83);
  enc.out->put(0xd3);
  enc.out->put(0x8c);
  enc.out->put(0xb2);
  enc.out->put(0x28);
  enc.out->put(0xb0);
  enc.out->put(0xd3);
}

// Three length-prefixed records followed by a zero-length sentinel.
// Check their boundaries at compile time without changing the packed layout.
static consteval bool validModelLengths(std::span<const char> data) {
  for (int level=1; level<=3; ++level) {
    if (data.size()<3) return false;
    const unsigned length=U8(data[0])+256u*U8(data[1]);
    if (!length || length+2>data.size() || data[length+1]!=0) return false;
    data=data.subspan(length+2);
  }
  return data.size()==2 && data[0]==0 && data[1]==0;
}

void Compressor::startBlock(int level) {

  // Model 1 - min.cfg
  static constexpr char models[]={
  26,0,1,2,0,0,2,3,16,8,19,0,0,96,4,28,
  59,10,59,112,25,10,59,10,59,112,56,0,

  // Model 2 - mid.cfg
  69,0,3,3,0,0,8,3,5,8,13,0,8,17,1,8,
  18,2,8,18,3,8,19,4,4,22,24,7,16,0,7,24,
  (char)-1,0,17,104,74,4,95,1,59,112,10,25,59,112,10,25,
  59,112,10,25,59,112,10,25,59,112,10,25,59,10,59,112,
  25,69,(char)-49,8,112,56,0,

  // Model 3 - max.cfg
  (char)-60,0,5,9,0,0,22,1,(char)-96,3,5,8,13,1,8,16,
  2,8,18,3,8,19,4,8,19,5,8,20,6,4,22,24,
  3,17,8,19,9,3,13,3,13,3,13,3,14,7,16,0,
  15,24,(char)-1,7,8,0,16,10,(char)-1,6,0,15,16,24,0,9,
  8,17,32,(char)-1,6,8,17,18,16,(char)-1,9,16,19,32,(char)-1,6,
  0,19,20,16,0,0,17,104,74,4,95,2,59,112,10,25,
  59,112,10,25,59,112,10,25,59,112,10,25,59,112,10,25,
  59,10,59,112,10,25,59,112,10,25,69,(char)-73,32,(char)-17,64,47,
  14,(char)-25,91,47,10,25,60,26,48,(char)-122,(char)-105,20,112,63,9,70,
  (char)-33,0,39,3,25,112,26,52,25,25,74,10,4,59,112,25,
  10,4,59,112,25,10,4,59,112,25,65,(char)-113,(char)-44,72,4,59,
  112,8,(char)-113,(char)-40,8,68,(char)-81,60,60,25,69,(char)-49,9,112,25,25,
  25,25,25,112,56,0,

  0,0}; // 0,0 = end of list
  static_assert(validModelLengths(models));

  if (level<1) error("compression level must be at least 1");
  const char* p=models;
  int i;
  for (i=1; i<level && toU16(p); ++i)
    p+=toU16(p)+2;
  if (toU16(p)<1) error("compression level too high");
  startBlock(p);
}

// Memory reader
class MemoryReader final: public Reader {
  const char* p;
public:
  MemoryReader(const char* p_): p(p_) {}
  int get() override {return *p++&255;}
};

void Compressor::startBlock(const char* hcomp) {
  assert(state==INIT);
  MemoryReader m(hcomp);
  z.read(&m);
  pz.clear();  // A compiled HCOMP carries no PCOMP from the previous block.
  pz.sha1=&sha1;
  assert(z.header.isize()>6);
  enc.out->put('z');
  enc.out->put('P');
  enc.out->put('Q');
  enc.out->put(1+(z.header[6]==0));  // level 1 or 2
  enc.out->put(1);
  z.write(enc.out, false);
  state=BLOCK1;
}

void Compressor::startBlock(const char* config, int* args, Writer* pcomp_cmd) {
  assert(state==INIT);
  Compiler(config, args, z, pz, pcomp_cmd);
  pz.sha1=&sha1;
  assert(z.header.isize()>6);
  enc.out->put('z');
  enc.out->put('P');
  enc.out->put('Q');
  enc.out->put(1+(z.header[6]==0));  // level 1 or 2
  enc.out->put(1);
  z.write(enc.out, false);
  state=BLOCK1;
}

// Write a segment header
void Compressor::startSegment(const char* filename, const char* comment) {
  assert(state==BLOCK1 || state==BLOCK2);
  // endSegment leaves its result available through getChecksum until now.
  if (sha1.usize()) sha1.result();
  enc.out->put(1);
  while (filename && *filename)
    enc.out->put(*filename++);
  enc.out->put(0);
  while (comment && *comment)
    enc.out->put(*comment++);
  enc.out->put(0);
  enc.out->put(0);
  if (state==BLOCK1) state=SEG1;
  if (state==BLOCK2) state=SEG2;
}

// Initialize encoding and write pcomp to first segment
// If len is 0 then length is encoded in pcomp[0..1]
// if pcomp is 0 then get pcomp from pz.header
void Compressor::postProcess(const char* pcomp, int len) {
  if (state==SEG2) return;
  assert(state==SEG1);
  enc.init();
  if (!pcomp) {
    len=pz.hend-pz.hbegin;
    if (len>0) {
      assert(pz.header.isize()>pz.hend);
      assert(pz.hbegin>=0);
      pcomp=(const char*)&pz.header[pz.hbegin];
    }
    assert(len>=0);
  }
  else {
    if (len==0) {
      len=toU16(pcomp);
      pcomp+=2;
    }
    if (len<0 || len>65535) error("invalid PCOMP length");
    pz.clear();
    if (len) {
      preparePostprocessor(pz, len, z.header[4], z.header[5]);
      memcpy(&pz.header[pz.hbegin], pcomp, len);
      pz.hend+=len;
    }
  }
  if (len>0) {
    enc.compress(1);
    enc.compress(len&255);
    enc.compress((len>>8)&255);
    for (int i=0; i<len; ++i)
      enc.compress(pcomp[i]&255);
    if (verify)
      pz.initp();
  }
  else
    enc.compress(0);
  state=SEG2;
}

#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_STORE)
// The reader and writer have exact types and own distinct buffers. A read
// spans up to 16 KiB, a frame 64 KiB. A full frame is written only on the
// following byte, even when the caller supplies an exact multiple of 64 KiB.
bool Compressor::copyFrames(StringBuffer& src, StringBuffer& dst, int n) {
  constexpr size_t frame=1<<16, chunk=1<<14;
  assert(src.rpos<=src.wpos && src.wpos<=src.al);
  const size_t begin=src.rpos;
  const size_t count=n<0 ? src.remaining() : std::min(size_t(n),src.remaining());
#ifndef ZPAQ_A64_NO_FRAME_RESERVE
  // Reproduce StringBuffer growth for complete frames only. The final
  // frame remains pending, even for an exact multiple of frame bytes.
  if (count && count<=0x7fffffffu && dst.wpos<=dst.al && dst.wpos<=dst.limit) {
    const size_t frames=(count+enc.low-1)/frame;
    const size_t total=frames*(frame+4);
    if (total<=dst.limit-dst.wpos && dst.wpos+total>dst.al) {
      a64::Growth plan{dst.al,dst.init};
      size_t pos=dst.wpos;
      bool fits=true;
      for (size_t f=0; fits && f<frames; ++f) {
        for (int j=0; j<4 && fits; ++j) fits=plan.through(++pos);
        pos+=frame;
        fits=fits && plan.through(pos);
      }
      // Leave both cursors intact on failure. The ordinary writer
      // handles the first allocation that actually fails.
      if (fits) {
        if (void* ptr=std::realloc(dst.p,plan.capacity)) {
          dst.p=static_cast<U8*>(ptr);
          dst.al=plan.capacity;
        }
      }
    }
  }
#endif
  size_t i=0;
  while (i<count) {
    const size_t space=frame-enc.low;
    const char* bytes=src.c_str()+begin+i;
    if (count-i<=space) {
      src.rpos=begin+count;
      enc.fillUnmodeled(bytes,int(count-i));
      break;
    }
    // The next byte causes a flush. Commit the complete read containing
    // that byte before a possibly failing put() or allocation.
    const size_t at=i+space;
    src.rpos=begin+std::min(count,(at/chunk+1)*chunk);
    if (dst.fits(frame+4)) {
      dst.put(0); dst.put(1); dst.put(0); dst.put(0);
      if (enc.low) dst.write(&enc.buf[0],int(enc.low));
      if (space) dst.write(bytes,int(space));
      enc.low=0;
      i=at;
#ifdef ZPAQ_A64_TRACE
      a64::trace::counts.writeDirect+=space;
#endif
    }
    else {
      // Preserve the full pending buffer and the exact write on error.
      if (space) enc.fillUnmodeled(bytes,int(space));
      enc.compress(U8(bytes[space]));
      i=at+1;
    }
  }
#ifdef ZPAQ_A64_TRACE
  a64::trace::counts.readDirect+=count;
#endif
  return n>=0 && count==size_t(n);
}
#endif

// Compress n bytes, or to EOF if n < 0
bool Compressor::compress(int n) {
  if (state==SEG1)
    postProcess();
  assert(state==SEG2);

#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_STORE)
  if (n && !verify && !enc.pr.isModeled() && in && enc.out &&
      typeid(*in)==typeid(StringBuffer) && typeid(*enc.out)==typeid(StringBuffer)) {
    auto& src=*static_cast<StringBuffer*>(in);
    auto& dst=*static_cast<StringBuffer*>(enc.out);
    if (&src!=&dst && enc.buf.size()==65536 && enc.low<=65536 && src.wpos<=src.al)
      return copyFrames(src,dst,n);
  }
#endif
  const int BUFSIZE=1<<14;
  char buf[BUFSIZE];  // input buffer
  while (n) {
    int nbuf=BUFSIZE;  // bytes read into buf
    if (n>=0 && n<nbuf) nbuf=n;
    int nr=in->read(buf, nbuf);
    if (nr<0 || nr>BUFSIZE || nr>nbuf) error("invalid read size");
    if (nr<=0) return false;
    if (n>=0) n-=nr;
#if defined(ZPAQ_JIT_A64) && ZPAQ_A64_POLICY == 3
    if (nr>=128 && (enc.pr.pcode_size < -1 ||
        (enc.pr.pcode && (enc.pr.pcode_size&a64::compact))) && enc.pr.isModeled()) {
      size_t available=nr;
      if (typeid(*in)==typeid(StringBuffer)) {
        const auto more=static_cast<StringBuffer*>(in)->remaining();
        available+=n<0 ? more : std::min(more,size_t(n));
      }
      else if (n<0) available=projectedSymbols(*in,available);
      enc.pr.offer(a64::encodeByte,available,enc.out && typeid(*enc.out)==typeid(StringBuffer));
    }
#endif
#ifdef ZPAQ_A64_TRACE
    a64::trace::counts.inputBuffers+=nr;
#endif
    const int stored=verify ? 0 : enc.fillUnmodeled(buf, nr);
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_STORE)
    // The first overflow byte may invoke a writer. The rest still fits
    // into the new frame, including for a short read from an LZ stream.
    if (stored<nr && !verify && !enc.pr.isModeled()) {
      enc.compress(U8(buf[stored]));
      if (stored+1<nr) enc.fillUnmodeled(buf+stored+1,nr-stored-1);
      continue;
    }
#endif
#if defined(ZPAQ_JIT_A64) && !defined(ZPAQ_A64_NO_ADVANCE) && (!defined(ZPAQ_A64_FUSION) || (ZPAQ_A64_FUSION&1))
    if (!stored && !verify && enc.advance(buf,nr)) continue;
#endif
    for (int i=stored; i<nr; ++i) {
      int ch=U8(buf[i]);
      enc.compress(ch);
      if (verify) {
        if (pz.hend) pz.run(ch);
        else sha1.put(ch);
      }
    }
  }
  return true;
}

// End segment, write sha1string if present
void Compressor::endSegment(const char* sha1string) {
  if (state==SEG1)
    postProcess();
  assert(state==SEG2);
  enc.compress(-1);
  if (verify && pz.hend) {
    pz.run(-1);
    pz.flush();
  }
  enc.out->put(0);
  enc.out->put(0);
  enc.out->put(0);
  enc.out->put(0);
  if (sha1string) {
    enc.out->put(253);
    for (int i=0; i<20; ++i)
      enc.out->put(sha1string[i]);
  }
  else
    enc.out->put(254);
  state=BLOCK2;
}

// End segment, write checksum and size is verify is true
char* Compressor::endSegmentChecksum(int64_t* size, bool dosha1) {
  if (state==SEG1)
    postProcess();
  assert(state==SEG2);
  enc.compress(-1);
  if (verify && pz.hend) {
    pz.run(-1);
    pz.flush();
  }
  enc.out->put(0);
  enc.out->put(0);
  enc.out->put(0);
  enc.out->put(0);
  if (verify) {
    if (size) *size=sha1.usize();
    memcpy(sha1result, sha1.result(), 20);
  }
  if (verify && dosha1) {
    enc.out->put(253);
    for (int i=0; i<20; ++i)
      enc.out->put(sha1result[i]);
  }
  else
    enc.out->put(254);
  state=BLOCK2;
  return verify ? sha1result : 0;
}

// End block
void Compressor::endBlock() {
  assert(state==BLOCK2);
  enc.out->put(255);
  state=INIT;
}

}  // namespace libzpaq
