// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "libzpaq.h"
#include <algorithm>
#include <cstdlib>
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_FORWARD)
#include "aarch64/growth.hpp"
#ifndef ZPAQ_A64_NO_BLOCK
#include "aarch64/streaming.hpp"
#endif
#endif
#if defined(ZPAQ_JIT_A64) || defined(ZPAQ_NATIVE_A64)
#include <typeinfo>
#endif
#ifdef ZPAQ_A64_TRACE
#include "aarch64/trace.hpp"
#endif
#ifdef ZPAQ_JIT_A64
#include "aarch64/comp.hpp"
#include "aarch64/modeled.hpp"
#include "aarch64/flow.hpp"
#if defined(ZPAQ_JIT_A64) && defined(ZPAQ_NATIVE_A64) && ZPAQ_A64_POLICY == 3 && \
    !defined(ZPAQ_A64_NO_BATCH) && !defined(ZPAQ_A64_NO_LAZY) && !defined(ZPAQ_A64_NO_LITERALS)
#include "aarch64/deferred.hpp"
#endif
#include "aarch64/policy.hpp"
#ifndef ZPAQ_A64_FUSION
#define ZPAQ_A64_FUSION 3
#endif
#ifndef ZPAQ_A64_EARLY
#define ZPAQ_A64_EARLY 3
#endif
static_assert(ZPAQ_A64_FUSION>=0 && ZPAQ_A64_FUSION<=3);
static_assert(ZPAQ_A64_EARLY>=0 && ZPAQ_A64_EARLY<=3);
#endif

namespace libzpaq {

// The predictor alone is also a public entry point. Only the codec defers
// binding for short streams when both HCOMP and COMP have little work.
void Predictor::initForCodec([[maybe_unused]] unsigned direction) {
  init();
#if defined(ZPAQ_JIT_A64) && ZPAQ_A64_POLICY == 3
  if (direction && isModeled() && pcode_size==0) {
    // A raw Encoder or Decoder might not know the stream length. Observe a
    // complete prefix before inferring a comparable amount of future work.
    using namespace a64::policy;
    const auto unit=direction==a64::encodeByte ? Unit::encode : Unit::decode;
    if (!schedule(unit,z.header[6],z.hend-z.hbegin)) {
#ifdef ZPAQ_A64_TRACE
      std::fprintf(stderr,"@@fixed %c %u %d\n",direction==a64::encodeByte?'E':'D',
                   unsigned(z.header[6]),z.hend-z.hbegin);
#endif
      return;
    }
    auto cold=a64::Presence::cold;
    auto plan=choose(0,estimate(unit,z.header[6],z.hend-z.hbegin),cold,cold);
    auto wait=plan.threshold==never ? never : 2*plan.threshold;
    pcode_size=delay(wait,8);
    z.rcode_size=delay(wait);
    return;
  }
#endif
#if defined(ZPAQ_JIT_A64) && !defined(ZPAQ_A64_IMMEDIATE)
  if (pcode_size==0 && z.rcode_size < -1 && z.header[6]<=2)
    pcode_size=-1-(1<<17);  // 16 KiB of complete input symbols.
#endif
}

#ifdef ZPAQ_JIT_A64
// Availability checks and actual binding must request the same image.
// The dword at H[input+255] cannot alias H[0] or H[1] at this size.
static a64::ModelOptions byteOptions(unsigned direction,ZPAQL& z,size_t words,a64::ModelBytes model) {
  a64::ModelOptions options;
#ifdef ZPAQ_A64_EAGER
  options.fusion=a64::encodeByte|a64::decodeByte;
#else
  options.fusion=direction;
#endif
  if (options.fusion&a64::encodeByte) options.early=ZPAQ_A64_EARLY;
#if !defined(ZPAQ_A64_NO_PAIR_HASH)
  if (options.pair && words>=512 && a64::hasCssc() && a64::pairShape(model)) {
    options.program=a64::pairProgram(z);
#if defined(ZPAQ_A64_NO_ORDER)
    if (options.program==a64::PairProgram::order) options.program=a64::PairProgram::none;
#endif
#if defined(ZPAQ_A64_NO_LZ_HASH)
    if (options.program==a64::PairProgram::lz) options.program=a64::PairProgram::none;
#endif
  }
#endif
  return options;
}

// Only at a byte boundary. Larger images are optional. A rejected extension
// leaves the existing bit loop available, including after cache saturation.
bool Predictor::bindByte(unsigned direction) {
  if (pcode_size<0 || (pcode_size&(a64::noExtension|a64::compact))) return false;
  if (pcode && (pcode_size&direction)) return true;
  a64::CacheReport* report=nullptr;
#ifdef ZPAQ_A64_TRACE
  a64::CacheReport lookup;
  report=&lookup;
  const auto started=a64::trace::Clock::now();
#endif
  const auto model=a64::ModelBytes{&z.header[6],size_t(z.cend-6)};
  const auto options=byteOptions(direction,z,z.h.size(),model);
  const auto image=a64::compileModel(model,options,report);
#ifdef ZPAQ_A64_TRACE
  std::fprintf(stderr,"@@extension %u %u %u %s %d %d %d %lld\n",direction,
               options.fusion,options.early,a64::describe(lookup.reason),image.bytes,
               image.update,int(image.hit),a64::trace::elapsed(started));
  if (image) {
    std::fprintf(stderr,"@@bind C %d %lld\n@@comp %u %d %d %d\n",int(image.hit),
                 a64::trace::elapsed(started),unsigned(z.header[6]),image.bytes,image.update,
                 int(image.hit));
  }
#endif
  if (image) {
    pcode=image.start;
    pcode_size=image.update|options.fusion|a64::pairBits(options.program);
    return true;
  }
  if (!pcode) {
    const auto small=a64::compileModel(model);
    pcode=small.start;
    pcode_size=small ? small.update : -1;
  }
  if (pcode) pcode_size|=a64::noExtension;
  return false;
}

#if ZPAQ_A64_POLICY == 3
// This is called once per available span, never from predict() or update().
void Predictor::offer(unsigned direction, size_t symbols, bool eligible) {
  using namespace a64::policy;
  if (!symbols || !isModeled() || c8!=1 || hmap4!=1 || pcode_size==0 || pcode_size==-1 ||
      pcode_size==stay || (pcode && !(pcode_size&a64::compact))) return;
  const auto unit=direction==a64::encodeByte ? Unit::encode : Unit::decode;
  const auto model=a64::ModelBytes{&z.header[6],size_t(z.cend-6)};
  const auto left=forecast(unit,{&z.header[6],size_t(z.hend-6)},symbols);
  const auto plain=availability({a64::modelTarget({}),{},model});
  const auto opt=byteOptions(direction,z,z.h.size(),model);
  const auto tuned=eligible && (direction&ZPAQ_A64_FUSION)
      ? availability({a64::modelTarget(opt),{},model}) : a64::Presence::full;
  auto price=estimate(unit,z.header[6],z.hend-z.hbegin);
  if (pcode) { // Compare an upgrade against the existing compact image.
    price.optimized.saving-=price.direct.saving;
    price.direct.saving=0;
  }
  const auto choice=choose(left,price,plain,tuned);
#ifdef ZPAQ_A64_TRACE
  a64::policy::trace(unit,symbols,left,plain,tuned,choice);
#endif
  if (choice.tier==Tier::interpreted) {
    if (!pcode && plain==a64::Presence::full && tuned==a64::Presence::full)
      pcode_size=stay;
    return;
  }
  if (choice.tier==Tier::direct) {
    bindPredictor();
    if (pcode) pcode_size|=a64::compact;
  }
  else if (pcode) pcode_size&=~a64::compact;
  else pcode_size=0;  // bindByte checks the exact live buffer on first use.
  if (pcode_size>=0 && z.rcode_size < -1)
    z.scheduleVm(left,true);
}

void Decoder::offerPost(ZPAQL& output, size_t left, size_t suggested) {
  if (left>=128 && output.rcode_size < -1 && output.rcode_size!=a64::policy::stay)
    output.scheduleVm(left,pr.isModeled() && pr.pcode_size>=0,suggested);
}

// Lookahead is a scheduling estimate, never a decoding or read limit.
size_t Decoder::originalSizeHint() {
  // An archive comment can begin with the original length. Use it only
  // when the terminated comment is still inside this refill. An untrusted
  // hint controls neither the decoder nor the number of bytes read.
  if (rpos>=4 && !buf[rpos-1] && !buf[rpos-2]) {
    U32 i=rpos-2;
    while (i && rpos-i<128 && buf[i-1]) --i;
    if (i && !buf[i-1]) {
      size_t suggested=0;
      while (i<rpos-2 && buf[i]>='0' && buf[i]<='9' && suggested<a64::policy::limit)
        suggested=suggested*10+unsigned(buf[i++]-'0');
      if (suggested && (i==rpos-2 || buf[i]==' '))
        return std::min<size_t>(suggested,a64::policy::limit);
    }
  }
  return 0;
}

size_t Decoder::estimateSymbols(int n, bool atHeader) {
  size_t nbytes=wpos-rpos;
  if (in && typeid(*in)==typeid(StringBuffer))
    nbytes+=static_cast<StringBuffer*>(in)->remaining();
  if (atHeader) {
    if (const auto suggested=originalSizeHint()) {
      const bool possibleLz=pr.z.header[6]==2 && pr.z.hend-pr.z.hbegin>24;
      const size_t bound=std::min<size_t>(nbytes,a64::policy::limit)*(possibleLz?4:24);
      nbytes=std::min(suggested,bound);
    }
  }
  return n<0 ? nbytes : std::min(nbytes,size_t(n));
}
#endif

// Recreate the state visible during the final HCOMP callback, including
// the prefix before the eighth bit. Exceptions leave the same partial state.
void Predictor::finishByte(int c) {
  // A successful paired byte has already updated M, H, R and both
  // context words. No intermediate state was visible outside the call.
  if (pcode_size>0 && (pcode_size&a64::pairMask)) {
    z.d=1;
    z.a=h[1];
    if ((pcode_size&a64::pairMask)==a64::pairBits(a64::PairProgram::order)) {
      z.b=--z.c;
      z.pc=z.hbegin+int(sizeof a64::orderOne)-1;
    }
    else {
      z.b=z.c--;
      z.f=z.r[1]>1 && z.r[2]<64;
      z.pc=z.hbegin+int(sizeof a64::lzParse)-1;
    }
#ifdef ZPAQ_A64_TRACE
    ++a64::trace::counts.h;
    ++a64::trace::counts.one;
#endif
    return;
  }
  c8=256+c;
  hmap4=0x108|(c&0xf0)|((c>>1)&7);
  z.run(c);
  hmap4=c8=1;
  for (int i=0; i<z.header[6]; ++i) h[i]=z.H(i);
}
#endif

/////////////////////// Decoder ///////////////////////

Decoder::Decoder(ZPAQL& z):
    in(0), low(1), high(0xFFFFFFFF), curr(0), rpos(0), wpos(0),
    pr(z), buf(BUFSIZE) {
}

void Decoder::init() {
  pr.initForCodec(2);  // decoder
  if (pr.isModeled()) low=1, high=0xFFFFFFFF, curr=0;
  else low=high=curr=0;
}

// Return next bit of decoded input, which has 16 bit probability p of being 1
int Decoder::decode(int p) {
  assert(pr.isModeled());
  assert(p>=0 && p<65536);
  assert(high>low && low>0);
  if (curr<low || curr>high) error("archive corrupted");
  assert(curr>=low && curr<=high);
  U32 mid=low+U32(((high-low)*U64(U32(p)))>>16);  // split range
  assert(high>mid && mid>=low);
  int y;
  if (curr<=mid) y=1, high=mid;  // pick half
  else y=0, low=mid+1;
  while ((high^low)<0x1000000) { // shift out identical leading bytes
    high=high<<8|255;
    low=low<<8;
    low+=(low==0);
    int c=get();
    if (c<0) error("unexpected end of file");
    curr=curr<<8|c;
  }
  return y;
}

// Decompress 1 byte or -1 at end of input
int Decoder::decompress() {
  if (pr.isModeled()) {  // n>0 components?
    if (curr==0) {  // segment initialization
      for (int i=0; i<4; ++i)
        curr=curr<<8|get();
    }
    if (decode(0)) {
      if (curr!=0) error("decoding end of stream");
      return -1;
    }
    else {
#if defined(ZPAQ_JIT_A64) && ((ZPAQ_A64_FUSION & 2) || defined(ZPAQ_A64_EAGER))
#ifdef ZPAQ_A64_EAGER
      if (pr.pcode_size==0) pr.bindByte(a64::decodeByte);
#endif
#if ZPAQ_A64_FUSION & 2
      // The decoder can consume at most four bytes per renormalization.
      // No speculative reads across a callback or a short refill.
      if (wpos>=rpos && wpos-rpos>=32 && pr.c8==1 && pr.hmap4==1 &&
          typeid(*this)==typeid(Decoder) && pr.bindByte(a64::decodeByte)) {
        U8* bytes=reinterpret_cast<U8*>(&buf[rpos]);
        a64::RangeFrame frame{pr.st.ns,pr.dt,low,high,curr,nullptr};
        if (pr.pcode_size&a64::pairMask)
          frame.hash={&pr.z.m[0],&pr.z.h[0],pr.z.c,U32(pr.z.m.size()-1),&pr.z.r[0]};
        const int c=a64::invoke<a64::ByteFunction>(pr.pcode+a64::decodeOffset,
            pr.comp,pr.p,pr.h,&frame,bytes,pr.squasht+2048,pr.stretcht,pr.dt2k);
        assert(c<=255 && frame.next>=bytes && frame.next<=bytes+32);
        low=frame.low;
        high=frame.high;
        curr=frame.current;
        rpos+=U32(frame.next-bytes);
        if (c<0) {
          pr.c8=frame.prefix;
          // The two-component loop uses w4 for the probability. Rebuild
          // hmap4 from the prefix if the byte ended in an error.
          const auto prefix=frame.prefix;
          const unsigned n=prefix<16 ? 0 : std::bit_width(prefix)-5;
          pr.hmap4=prefix<16 ? prefix : ((prefix>>n)<<4)|(1u<<n)|(prefix&((1u<<n)-1));
          error("archive corrupted");
        }
#ifdef ZPAQ_A64_TRACE
        a64::trace::counts.bits+=8;
        a64::trace::counts.fused+=8;
#endif
        pr.finishByte(c);
        return c;
      }
#endif
#endif
      int c=1;
      while (c<256) {  // get 8 bits
        int p=pr.predict()*2+1;
        c+=c+decode(p);
        pr.update(c&1);
      }
      return c-256;
    }
  }
  else {
    if (curr==0) {
      for (int i=0; i<4; ++i) curr=curr<<8|get();
      if (curr==0) return -1;
    }
    --curr;
    return get();
  }
}

// The loaded program stays active until the next block. EOS is an
// input to PCOMP, and its output belongs to the segment being closed.
static void runProgram(ZPAQL& z, int c) {
  z.run(c);
  if (c<0) z.flush();
}

#if defined(ZPAQ_JIT_A64) && !defined(ZPAQ_A64_IMMEDIATE_P)
static constexpr int pcompThreshold=a64::postWarmup;
#endif

#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_FORWARD)
bool Decoder::reserveOutput(StringBuffer& dst, size_t needed, size_t chunk) {
  if (needed>dst.al-dst.wpos) {
    // Model destination growth in flush order. An unsuccessful attempt
    // leaves both cursors and allocations intact for the ordinary path.
    a64::Growth plan{dst.al,dst.init};
    if (!chunk) return false;
    for (size_t i=0; i<needed;) {
      i+=std::min(chunk,needed-i);
      if (!plan.through(dst.wpos+i)) return false;
    }
    void* memory=std::realloc(dst.p,plan.capacity);
    if (!memory) return false;
    dst.p=static_cast<U8*>(memory);
    dst.al=plan.capacity;
  }
  return true;
}

// The decoder may already have prefetched part of this segment. Keep the
// buffered span independent of the current input, which can have changed
// since the refill. The first scan checks all lengths and the zero trailer.
// No user data is written or consumed until the entire transfer can finish.
bool Decoder::forwardStored(ZPAQL& output) {
  if (!in || !output.output || output.bufptr || output.sha1 || curr<16384 ||
      rpos>wpos || wpos>BUFSIZE || typeid(*in)!=typeid(StringBuffer) ||
      typeid(*output.output)!=typeid(StringBuffer)) return false;
  auto& src=*static_cast<StringBuffer*>(in);
  auto& dst=*static_cast<StringBuffer*>(output.output);
  if (&src==&dst || src.rpos>src.wpos || src.wpos>src.al || dst.wpos>dst.al ||
      dst.wpos>dst.limit || src.remaining()>0x7fffffff-BUFSIZE) return false;
  const size_t first=wpos-rpos, total=first+src.remaining();
  const auto* a=&buf[0]+rpos;
  const auto* b=src.p ? src.p+src.rpos : nullptr;
  const auto at=[&](size_t i) { return i<first ? U8(a[i]) : b[i-first]; };
  size_t needed=0;
  auto visit=[&]<bool copy>() -> size_t {
    U32 n=curr;
    size_t i=0;
    while (n) {
      if constexpr (!copy) {
        if (n>total-i || total-i-n<4) return 0;
      }
      const size_t end=i+n;
      if constexpr (copy) {
        if (i<first) {
          const size_t length=std::min(end,first)-i;
          dst.write(a+i,int(length));
          i+=length;
        }
        if (i<end) dst.write(reinterpret_cast<const char*>(b+(i-first)),int(end-i));
      }
      else needed+=n;
      i=end;
      n=U32(at(i))<<24 | U32(at(i+1))<<16 | U32(at(i+2))<<8 | at(i+3);
      i+=4;
    }
    return i;
  };
  const size_t used=visit.template operator()<false>();
  if (!used || needed>dst.limit-dst.wpos) return false;
  if (!reserveOutput(dst,needed,output.outbuf.size())) return false;
  const auto consumed=visit.template operator()<true>();
  assert(consumed==used);
  (void)consumed;
  if (used<=first) rpos+=U32(used);
  else {
    // Reproduce the exact last refill, including bytes after the trailer.
    const size_t bytes=used-first;
    const size_t prior=(bytes-1)/BUFSIZE*BUFSIZE;
    src.rpos+=prior;
    wpos=src.read(&buf[0],BUFSIZE);
    rpos=U32(bytes-prior);
    assert(rpos<=wpos);
  }
  curr=0;
#ifdef ZPAQ_A64_TRACE
  a64::trace::counts.writeDirect+=needed;
  a64::trace::counts.readDirect+=used>first ? used-first : 0;
#endif
  return true;
}
#endif

// Consume only the buffered part of this frame. The scalar path handles
// frame headers, refills, and the exact EOF protocol.
bool Decoder::copyUnmodeled(ZPAQL& output, int n, bool program, [[maybe_unused]] bool discountLiterals) {
  assert(!pr.isModeled());
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_FORWARD)
  if (n<0 && !program && forwardStored(output)) return false;
#endif
#if defined(ZPAQ_JIT_A64) && !defined(ZPAQ_A64_IMMEDIATE_P) && ZPAQ_A64_POLICY != 3
  // A frame already supplies a lower bound on work if completely consumed.
  // The size is only a dispatch hint. It never authorizes a read or write.
  if (program && output.rcode_size < -1 && curr>=pcompThreshold)
    output.rcode_size=0;
#endif
  while (n) {
    if (!curr || rpos==wpos) {
      const int c=decompress();
      if (program) runProgram(output, c);
      else output.outc(c);
      if (c<0) return false;
      if (n>0) --n;
      continue;
    }
    int count=std::min(curr, wpos-rpos);
    if (n>0) count=std::min(count, n);
    if (program) {
      // The first symbol may still need to bind the program. Continue
      // from the next byte, never past the buffered part or the caller's n.
      for (int i=0; i<count; ++i) {
#if defined(ZPAQ_JIT_A64) && !defined(ZPAQ_A64_NO_BATCH)
        if (output.rcode && count-i>1) {
          runBatch(output,U32(count-i));
          break;
        }
#endif
#if defined(ZPAQ_JIT_A64) && defined(ZPAQ_NATIVE_A64) && ZPAQ_A64_POLICY == 3 && \
    !defined(ZPAQ_A64_NO_BATCH) && !defined(ZPAQ_A64_NO_LAZY) && !defined(ZPAQ_A64_NO_LITERALS)
#if !defined(ZPAQ_A64_NO_REPEAT) && !defined(ZPAQ_A64_NO_OFFSET)
        if (output.r.size()>=2 && output.r[1]==2 &&
            DeferredLiterals::offset(output,U8(buf[rpos]))) {
          --curr;
          ++rpos;
#ifdef ZPAQ_A64_TRACE
          ++a64::trace::counts.p;
          ++a64::trace::counts.offsets;
#endif
          continue;
        }
#endif
        if (const int used=DeferredLiterals::take(output,
              reinterpret_cast<const U8*>(&buf[rpos]),count-i,discountLiterals)) {
          curr-=used;
          rpos+=used;
          i+=used-1;
#ifdef ZPAQ_A64_TRACE
          a64::trace::counts.p+=used;
          a64::trace::counts.literals+=used;
#endif
          continue;
        }
#endif
        --curr;
        output.run(U8(buf[rpos++]));
      }
    }
    else {
      count=std::min(count, output.outbuf.isize()-output.bufptr);
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_STORE)
      // Only a complete flush from an empty buffer can bypass the copy.
      // A growing StringBuffer can still throw on allocation or at its limit.
      // Commit the usual cursor first, restore pending bytes on failure.
      if (!output.bufptr && count==output.outbuf.isize() && output.output && in &&
          typeid(*output.output)==typeid(StringBuffer) && typeid(*in)==typeid(StringBuffer)) {
        auto& dest=*static_cast<StringBuffer*>(output.output);
        if (static_cast<StringBuffer*>(in)!=&dest) {
          const char* bytes=&buf[rpos];
          rpos+=count;
          curr-=count;
          output.bufptr=count;
          try {
            dest.write(bytes,count);
          }
          catch (...) {
            memcpy(&output.outbuf[0],bytes,count);
            throw;
          }
          if (output.sha1) output.sha1->write(bytes,count);
          output.bufptr=0;
#ifdef ZPAQ_A64_TRACE
          a64::trace::counts.writeDirect+=count;
#endif
          if (n>0) n-=count;
          continue;
        }
      }
#endif
#ifdef ZPAQ_A64_TRACE
      a64::trace::counts.outputBuffers+=count;
#endif
      memcpy(&output.outbuf[output.bufptr], &buf[rpos], count);
      rpos+=count;
      curr-=count;
      output.bufptr+=count;
      if (output.bufptr==output.outbuf.isize()) output.flush();
    }
    if (n>0) n-=count;
  }
  return true;
}

// Find end of compressed data and return next byte
int Decoder::skip() {
  int c=-1;
  if (pr.isModeled()) {
    while (curr==0)  // at start?
      curr=get();
    while (curr && (c=get())>=0)  // find 4 zeros
      curr=curr<<8|c;
    while ((c=get())==0) ;  // might be more than 4
    return c;
  }
  else {
    if (curr==0)  // at start?
      for (int i=0; i<4 && (c=get())>=0; ++i) curr=curr<<8|c;
    while (curr>0) {
      while (curr>0) {
        --curr;
        if (get()<0) return error("skipped to EOF"), -1;
      }
      for (int i=0; i<4 && (c=get())>=0; ++i) curr=curr<<8|c;
    }
    if (c>=0) c=get();
    return c;
  }
}

////////////////////// PostProcessor //////////////////////

constexpr int PASS_THROUGH=1;  // no postprocessing program

// Copy ph, pm from block header
void PostProcessor::init(int h, int m) {
  state=hsize=0;
  ph=h;
  pm=m;
  z.clear();
}

// (PASS=0 | PROG=1 psize[0..1] pcomp[0..psize-1]) data... EOB=-1
// Return state: 1=PASS, 2..4=loading PROG, 5=PROG loaded
int PostProcessor::write(int c) {
  assert(c>=-1 && c<=255);
  switch (state) {
    case 0:  // initial state
      if (c<0) error("Unexpected EOS");
      state=c+1;  // 1=PASS, 2=PROG
      if (state>2) error("unknown post processing type");
      if (state==PASS_THROUGH) z.clear();
      break;
    case PASS_THROUGH:
      z.outc(c);
      break;
    case 2: // PROG
      if (c<0) error("Unexpected EOS");
      hsize=c;  // low byte of size
      state=3;
      break;
    case 3:  // PROG psize[0]
      if (c<0) error("Unexpected EOS");
      hsize+=c*256;  // high byte of psize
      if (hsize<1) error("Empty PCOMP");
      z.header.resize(hsize+300);
      z.cend=8;
      z.hbegin=z.hend=z.cend+128;
      z.header[4]=ph;
      z.header[5]=pm;
      state=4;
      break;
    case 4:  // PROG psize[0..1] pcomp[0...]
      if (c<0) error("Unexpected EOS");
      assert(z.hend<z.header.isize());
      z.header[z.hend++]=c;  // one byte of pcomp
      if (z.hend-z.hbegin==hsize) {  // last byte of pcomp?
        hsize=z.cend-2+z.hend-z.hbegin;
        z.header[0]=hsize&255;  // header size with empty COMP
        z.header[1]=hsize>>8;
        z.initp();
#if defined(ZPAQ_JIT_A64) && !defined(ZPAQ_A64_IMMEDIATE_P)
        // A tiny index segment can be the only PCOMP in a whole archive.
        // Delay the cold publication cost until there is enough actual work.
        z.rcode_size=-1-pcompThreshold;
#endif
        state=5;
      }
      break;
    case 5:  // PROG ... data
      runProgram(z, c);
      break;
  }
  return state;
}

/////////////////////// Decompresser /////////////////////

// Find the start of a block and return true if found. Set memptr
// to memory used.
bool Decompresser::findBlock(double* memptr) {
  assert(state==BLOCK);

  // Find start of block
  U32 h1=0x3D49B113, h2=0x29EB7F93, h3=0x2614BE13, h4=0x3828EB13;
  // Rolling hashes initialized to hash of first 13 bytes
  int c;
  while ((c=dec.get())!=-1) {
    h1=h1*12+c;
    h2=h2*20+c;
    h3=h3*28+c;
    h4=h4*44+c;
    if (h1==0xB16B88F1 && h2==0xFF5376F1 && h3==0x72AC5BF1 && h4==0x2F909AF1)
      break;  // hash of 16 byte string
  }
  if (c==-1) return false;

  // Read header
  if ((c=dec.get())!=1 && c!=2) error("unsupported ZPAQ level");
  if (dec.get()!=1) error("unsupported ZPAQL type");
  z.read(&dec);
  if (c==1 && z.header.isize()>6 && z.header[6]==0)
    error("ZPAQ level 1 requires at least 1 component");
  if (memptr) *memptr=z.memory();
  state=FILENAME;
  decode_state=FIRSTSEG;
  return true;
}

// Read the start of a segment (1) or end of block code (255).
// If a segment is found, write the filename and return true, else false.
bool Decompresser::findFilename(Writer* filename) {
  assert(state==FILENAME);
  int c=dec.get();
  if (c==1) {  // segment found
    while (true) {
      c=dec.get();
      if (c==-1) error("unexpected EOF");
      if (c==0) {
        state=COMMENT;
        return true;
      }
      if (filename) filename->put(c);
    }
  }
  else if (c==255) {  // end of block found
    state=BLOCK;
    return false;
  }
  else
    error("missing segment or end of block");
  return false;
}

// Read the comment from the segment header
void Decompresser::readComment(Writer* comment) {
  assert(state==COMMENT);
  state=DATA;
  while (true) {
    int c=dec.get();
    if (c==-1) error("unexpected EOF");
    if (c==0) break;
    if (comment) comment->put(c);
  }
  if (dec.get()!=0) error("missing reserved byte");
}

// Decompress n bytes, or all if n < 0. Return false if done
bool Decompresser::decompress(int n) {
  assert(state==DATA);
  if (decode_state==SKIP) error("decompression after skipped segment");
  assert(decode_state!=SKIP);

  // Initialize models to start decompressing block
  const bool first=decode_state==FIRSTSEG;
  if (first) {
    dec.init();
    assert(z.header.size()>5);
    pp.init(z.header[4], z.header[5]);
    decode_state=SEG;
  }

#if defined(ZPAQ_JIT_A64) && ZPAQ_A64_POLICY == 3
  // Loading PCOMP can overwrite the header refill. Save only a bounded
  // cost hint beforehand. Stored frames beginning with zero have no PCOMP.
  size_t suggested=0;
#if !defined(ZPAQ_A64_NO_BATCH) && !defined(ZPAQ_A64_NO_LAZY)
  if (first && !dec.pr.isModeled() && (n<0 || n>=128) &&
      (dec.wpos-dec.rpos<5 || dec.buf[dec.rpos+4]!=0))
    suggested=dec.originalSizeHint();
#endif
  if ((dec.pr.pcode_size < -1 || (dec.pr.pcode && (dec.pr.pcode_size&a64::compact))) &&
      dec.pr.isModeled() && (n<0 || n>=128))
    dec.pr.offer(a64::decodeByte,dec.estimateSymbols(n,first),true);
#endif

  bool discountLiterals=false;
  // Decompress and load PCOMP into postprocessor
  // The two ready states are 1 (pass through) and 5 (PCOMP loaded).
  while ((pp.getState()&3)!=1)
    pp.write(dec.decompress());

#if defined(ZPAQ_JIT_A64) && ZPAQ_A64_POLICY == 3
  if (pp.getState()!=PASS_THROUGH && (n<0 || n>=128)) {
    size_t left=dec.pr.isModeled() ? dec.estimateSymbols(n,false)
        : n<0 ? dec.curr : std::min(dec.curr,U32(n));
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_BATCH) && \
    !defined(ZPAQ_A64_NO_LAZY) && !defined(ZPAQ_A64_NO_LITERALS) && \
    !defined(ZPAQ_A64_NO_REPEAT) && !defined(ZPAQ_A64_NO_PARTIAL_HINT)
    if (n>0 && !dec.pr.isModeled()) {
      // This changes only the cost estimate. The decoder still consumes
      // at most n symbols, even for a much larger advertised frame.
      left=DeferredLiterals::partialWork(pp.z,dec.curr,U32(n),first);
#ifdef ZPAQ_A64_TRACE
      if (left!=std::min(dec.curr,U32(n)))
        std::fprintf(stderr,"@@partial %zu %u %d\n",left,dec.curr,n);
#endif
    }
#endif
    // Discount an optional output-size hint for the projected span.
    // Both multiplicands fit 32 bits and curr is positive in this branch.
    if (suggested && left<dec.curr)
      suggested=suggested*left/dec.curr;
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_BATCH) && \
    !defined(ZPAQ_A64_NO_LAZY) && !defined(ZPAQ_A64_NO_LITERALS) && \
    !defined(ZPAQ_A64_NO_REPEAT) && !defined(ZPAQ_A64_NO_COLD_LITERALS)
    if (first && n<0 && !dec.pr.isModeled() && left>=4096 && dec.wpos>=dec.rpos+4 &&
        DeferredLiterals::opening(pp.z,reinterpret_cast<const U8*>(&dec.buf[dec.rpos]),dec.wpos-dec.rpos)) {
      // Discount only completed literal batches. Charge other symbols,
      // including offsets and output flushes, to the remaining budget.
      discountLiterals=true;
      DeferredLiterals::start(pp.z);
#ifdef ZPAQ_A64_TRACE
      std::fprintf(stderr,"@@openlit %zu 2048\n",left);
#endif
    }
#endif
    if (!discountLiterals) dec.offerPost(pp.z,left,suggested);
  }
#endif
  if (!dec.pr.isModeled()) {
    if (dec.copyUnmodeled(pp.z, n, pp.getState()!=PASS_THROUGH,discountLiterals)) return true;
    state=SEGEND;
    return false;
  }

  // The output mode stays fixed after loading PCOMP. Select a sink once
  // per call and keep the partial-read and end-of-segment rules together.
  const auto decode = [this, &n](auto emit) {
    while (n) {
      const int c=dec.decompress();
      emit(c);
      if (c==-1) {
        state=SEGEND;
        return false;
      }
      if (n>0) --n;
    }
    return true;
  };
  if (pp.getState()==PASS_THROUGH)
    return decode([this](int c) { pp.z.outc(c); });
  assert(pp.getState()==5);
#if defined(ZPAQ_JIT_A64) && defined(ZPAQ_NATIVE_A64) && \
    !defined(ZPAQ_A64_NO_SINK) && ZPAQ_A64_POLICY == 3
  // This is a C++ shortcut for already bound PCOMP programs. Keep
  // it out of both the interpreter and the JIT-only configuration.
  auto coupled = [&](auto step) {
    return decode([&](int c) {
      if (!step(pp.z, c))
        runProgram(pp.z, c);
#ifdef ZPAQ_A64_TRACE
      else {
        ++a64::trace::counts.p;
        ++a64::trace::counts.coupled;
      }
#endif
    });
  };
  const auto kind = ModeledSink::select(pp.z);
  if (kind == ModeledSink::inverse)
    return coupled(ModeledSink::buffer);
  if (kind == ModeledSink::length)
    return coupled(ModeledSink::expand);
#endif
  return decode([this](int c) { runProgram(pp.z, c); });
}

// Read end of block. If a SHA1 checksum is present, write 1 and the
// 20 byte checksum into sha1string, else write 0 in first byte.
// If sha1string is 0 then discard it.
void Decompresser::readSegmentEnd(char* sha1string) {
  assert(state==DATA || state==SEGEND);

  // Skip remaining data if any and get next byte
  int c=0;
  if (state==DATA) {
    c=dec.skip();
    decode_state=SKIP;
  }
  else if (state==SEGEND)
    c=dec.get();
  state=FILENAME;

  // Read checksum
  if (c==254) {
    if (sha1string) sha1string[0]=0;  // no checksum
  }
  else if (c==253) {
    if (sha1string) sha1string[0]=1;
    for (int i=1; i<=20; ++i) {
      c=dec.get();
      if (sha1string) sha1string[i]=c;
    }
  }
  else
    error("missing end of segment marker");
}

/////////////////////////// decompress() //////////////////////

#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_FORWARD) && !defined(ZPAQ_A64_NO_BLOCK)
// Model the output flushes of a fresh ZPAQL. A failed preflight makes
// no externally visible changes, including on an allocation failure.
bool Decoder::forwardBlock(Reader* in, Writer* out) {
  if (!in || !out || typeid(*in)!=typeid(StringBuffer) ||
      typeid(*out)!=typeid(StringBuffer)) return false;
  auto& src=*static_cast<StringBuffer*>(in);
  auto& dst=*static_cast<StringBuffer*>(out);
  if (&src==&dst || !src.p || src.rpos>src.wpos || src.wpos>src.al ||
      dst.wpos>dst.al || dst.wpos>dst.limit) return false;
  a64::StoredBlock block;
  if (!block.parse(src.p+src.rpos,src.remaining()) ||
      block.bytes>dst.limit-dst.wpos || !block.bytes) return false;
  if (!reserveOutput(dst,block.bytes,ZPAQL::outputChunk)) return false;
  [[maybe_unused]] const bool streamed=a64::transfer(block,dst.p+dst.wpos);
#ifdef ZPAQ_A64_TRACE
  if (streamed) a64::trace::counts.stream+=block.bytes;
  a64::trace::counts.readDirect+=src.remaining();
  a64::trace::counts.writeDirect+=block.bytes;
#endif
  dst.wpos+=block.bytes;
  src.rpos=src.wpos;
  return true;
}
#endif

void decompress(Reader* in, Writer* out) {
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_FORWARD) && !defined(ZPAQ_A64_NO_BLOCK)
  if (Decoder::forwardBlock(in,out)) return;
#endif
  Decompresser d;
  d.setInput(in);
  d.setOutput(out);
  while (d.findBlock()) {       // don't calculate memory
    while (d.findFilename()) {  // discard filename
      d.readComment();          // discard comment
      d.decompress();           // to end of segment
      d.readSegmentEnd();       // discard sha1string
    }
  }
}

/////////////////////////// Encoder ///////////////////////////

// Initialize for start of block
void Encoder::init() {
  low=1;
  high=0xFFFFFFFF;
  pr.initForCodec(1);  // encoder
  if (!pr.isModeled()) low=0, buf.resize(1<<16);
}

// compress bit y having probability p/64K
void Encoder::encode(int y, int p) {
  assert(out);
  assert(p>=0 && p<65536);
  assert(y==0 || y==1);
  assert(high>low && low>0);
  U32 mid=low+U32(((high-low)*U64(U32(p)))>>16);  // split range
  assert(high>mid && mid>=low);
  if (y) high=mid; else low=mid+1; // pick half
  while ((high^low)<0x1000000) { // write identical leading bytes
    out->put(high>>24);  // same as low>>24
    high=high<<8|255;
    low=low<<8;
    low+=(low==0); // so we don't code 4 0 bytes in a row
  }
}


#if defined(ZPAQ_JIT_A64) && !defined(ZPAQ_A64_NO_ADVANCE) && (ZPAQ_A64_FUSION&1)
// Ahead of the entropy coder, HCOMP can neither fail nor call user code.
// The current predictor reads h[] only, never z.H(i) before the eighth bit.
bool Predictor::canAdvance() const {
  if (!z.rcode || z.rcode_size <= 0 || !pcode || pcode_size <= 0 ||
      !(pcode_size & a64::encodeByte) || c8 != 1 || hmap4 != 1 || z.hend <= z.hbegin ||
      z.hend - z.hbegin > 4096)
    return false;
  try {
    a64::FlowGraph graph({&z.header[z.hbegin], size_t(z.hend - z.hbegin)});
    if (graph.outputs)
      return false;
    for (auto i : graph.order) {
      const auto& n = graph.nodes[i];
      if (n.kind == a64::Instruction::Kind::trap || n.target <= i || n.next <= i)
        return false;
    }
    return true;
  } catch (const a64::FlowFailure&) {
  } catch (const std::bad_alloc&) {
  }
  return false;
}
bool Encoder::advance(const char* data, int n) {
  const int count = pr.z.header[6];
  if (n < 256 || count < 12 || count > 32 || !out || typeid(*out) != typeid(StringBuffer) ||
      !pr.canAdvance())
    return false;
  auto& dest = *static_cast<StringBuffer*>(out);
  U32 narrow[32];
  const bool wraps = pr.z.h.size() < size_t(count);
  U32* future = wraps ? narrow : &pr.z.h[0];
#ifdef ZPAQ_A64_TRACE
  int advanced = 0;
#endif
  for (int index = 0; index < n; ++index) {
    const int c = U8(data[index]);
    // A segment marker and eight bits have room for four renormalizations each.
    if (dest.limit < dest.wpos || dest.limit - dest.wpos < 36 || dest.al < dest.wpos ||
        dest.al - dest.wpos < 36) {
      compress(c);
      continue;
    }
    encode(0, 0);
    pr.z.run(c);
    if (wraps)
      for (int i = 0; i < count; ++i)
        future[i] = pr.z.H(i);
#ifdef ZPAQ_A64_TRACE
    ++advanced;
#endif
    U8* bytes = dest.p + dest.wpos;
    a64::RangeFrame frame{pr.st.ns, pr.dt, low, high, U32(c), nullptr};
    // Optional hint input. The predictor still consumes the current
    // hashes from pr.h. No pointer into future survives this invocation.
    if (index + 1 < n) {
      frame.hash.h = future;
      frame.hash.c = U8(data[index + 1]);
    }
    const int result =
        a64::invoke<a64::ByteFunction>(pr.pcode + a64::encodeOffset, pr.comp, pr.p, pr.h,
                                       &frame, bytes, pr.squasht + 2048, pr.stretcht, pr.dt2k);
    assert(result == c && frame.next >= bytes && frame.next <= bytes + 32);
    (void)result;
    low = frame.low;
    high = frame.high;
    dest.wpos += size_t(frame.next - bytes);
    std::memcpy(pr.h, future, size_t(count) * sizeof(U32));
#ifdef ZPAQ_A64_TRACE
    a64::trace::counts.bits += 8;
    a64::trace::counts.fused += 8;
#endif
  }
#ifdef ZPAQ_A64_TRACE
  std::fprintf(stderr, "@@ahead %d %d\n", count, advanced);
#endif
  return true;
}
#endif

// compress byte c (0..255 or -1=EOS)
void Encoder::compress(int c) {
  assert(out);
  if (pr.isModeled()) {
    if (c==-1)
      encode(1, 0);
    else {
      assert(c>=0 && c<=255);
      encode(0, 0);
#if defined(ZPAQ_JIT_A64) && ((ZPAQ_A64_FUSION & 1) || defined(ZPAQ_A64_EAGER))
#ifdef ZPAQ_A64_EAGER
      if (pr.pcode_size==0) pr.bindByte(a64::encodeByte);
#endif
#if ZPAQ_A64_FUSION & 1
      if (pr.c8==1 && pr.hmap4==1 && typeid(*out)==typeid(StringBuffer)) {
        auto& dest=*static_cast<StringBuffer*>(out);
        // Direct writes are legal only when no allocation, output limit or
        // application callback can intervene at any of the eight bits.
        if (dest.limit>=dest.wpos && dest.limit-dest.wpos>=32 &&
            pr.bindByte(a64::encodeByte) && dest.al>=dest.wpos && dest.al-dest.wpos>=32) {
          U8* bytes=dest.p+dest.wpos;
          a64::RangeFrame frame{pr.st.ns,pr.dt,low,high,U32(c),nullptr};
          if (pr.pcode_size&a64::pairMask)
            frame.hash={&pr.z.m[0],&pr.z.h[0],pr.z.c,U32(pr.z.m.size()-1),&pr.z.r[0]};
          const int result=a64::invoke<a64::ByteFunction>(pr.pcode+a64::encodeOffset,
              pr.comp,pr.p,pr.h,&frame,bytes,pr.squasht+2048,pr.stretcht,pr.dt2k);
          assert(result==c && frame.next>=bytes && frame.next<=bytes+32);
          low=frame.low;
          high=frame.high;
          dest.wpos+=size_t(frame.next-bytes);
#ifdef ZPAQ_A64_TRACE
          a64::trace::counts.bits+=8;
          a64::trace::counts.fused+=8;
#endif
          pr.finishByte(result);
          return;
        }
      }
#endif
#endif
      for (int i=7; i>=0; --i) {
        int p=pr.predict()*2+1;
        assert(p>0 && p<65536);
        int y=c>>i&1;
        encode(y, p);
        pr.update(y);
      }
    }
  }
  else {
    if (low && (c<0 || low==buf.size())) {
      out->put((low>>24)&255);
      out->put((low>>16)&255);
      out->put((low>>8)&255);
      out->put(low&255);
      out->write(&buf[0], low);
      low=0;
    }
    if (c>=0) buf[low++]=c;
  }
}

// Fill only the current frame. compress(c) still handles crossing the
// boundary, including the writer callback before the next byte or EOS.
int Encoder::fillUnmodeled(const char* data, int size) {
  if (pr.isModeled() || low==buf.size()) return 0;
  const int count=std::min(size, buf.isize()-int(low));
  memcpy(&buf[low], data, count);
  low+=count;
  return count;
}

}  // namespace libzpaq
