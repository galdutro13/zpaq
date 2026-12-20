// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "libzpaq/transforms.h"
#include "third_party/divsufsort/divsufsort.h"
#include <bit>
#ifdef ZPAQ_JIT_A64
#include "aarch64/options.hpp"
#include <typeinfo>
#endif

#ifdef ZPAQ_NATIVE_A64
#include "aarch64/lz.hpp"
#if !defined(ZPAQ_A64_NO_SHORT_INDEX) && !defined(ZPAQ_A64_NO_LZ_SPEC) && !defined(ZPAQ_A64_NO_FIXED_HASH)
#define ZPAQ_A64_SHORT_INDEX
#endif
#ifndef ZPAQ_A64_NO_SUFFIX
#include "aarch64/ranks.hpp"
#include "aarch64/prefix.hpp"
#endif
#endif

namespace libzpaq {

// E8E9 transform of buf[0..n-1] to improve compression of x86 machine code.
// Patterns (E8|E9 xx xx xx 00|FF) at offset i replace the 3 middle
// bytes with x+i mod 2^24, LSB first, reading backward.
void e8e9(unsigned char* buf, int n) {
  const auto change=[&](int pos) {
    if (((buf[pos+4]+1)&254)!=0) return;
    const unsigned a=(buf[pos+1]|buf[pos+2]<<8|buf[pos+3]<<16)+pos;
    buf[pos+1]=a;
    buf[pos+2]=a>>8;
    buf[pos+3]=a>>16;
  };
  int i=n-5;
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_E8E9)
  while (i>=15) {
    // Later replacements can modify the high byte at pos+4. Collect
    // opcode positions only, then test each high byte in reverse order.
    const int base=i-15;
    const auto bytes=vld1q_u8(buf+base);
    const auto tags=vceqq_u8(vshrq_n_u8(bytes,1),vdupq_n_u8(0x74));
    const auto nibbles=vshrn_n_u16(vreinterpretq_u16_u8(tags),4);
    auto hits=vget_lane_u64(vreinterpret_u64_u8(nibbles),0);
    while (hits) {
      const int bit=(63-std::countl_zero(hits))&~3;
      change(base+bit/4);
      hits&=(std::uint64_t(1)<<bit)-1;
    }
    i-=16;
  }
#endif
  for (; i>=0; --i) {
    if ((buf[i]&254)==0xe8) change(i);
  }
}

// Encode inbuf to buf using LZ77. args are as follows:
// args[0] is log2 buffer size in MB.
// args[1] is level (1=var. length, 2=byte aligned lz77, 3=bwt) + 4 if E8E9.
// args[2] is the lz77 minimum match length and context order.
// args[3] is the lz77 higher context order to search first, or else 0.
// args[4] is the log2 hash bucket size (number of searches).
// args[5] is the log2 hash table size. If 21+args[0] then use a suffix array.
// args[6] is the secondary context look ahead
// sap is pointer to external suffix array of inbuf or 0. If supplied and
//   args[1]=5..7 then it is assumed that E8E9 was already applied to
//   both the input and sap and the input buffer is not modified.

class LZBuffer final: public libzpaq::Reader {
  libzpaq::Array<unsigned> ht;// hash table, confirm in low bits, or SA+ISA
  const unsigned char* in;    // input pointer
  const int checkbits;        // hash confirmation size or lg(ISA size)
  const int level;            // 1=var length LZ77, 2=byte aligned LZ77, 3=BWT
  const unsigned htsize;      // size of hash table
  const unsigned n;           // input length
  unsigned i;                 // current location in in (0 <= i < n)
  const unsigned minMatch;    // minimum match length
  const unsigned minMatch2;   // second context order or 0 if not used
  const unsigned maxMatch;    // longest match length allowed
  const unsigned maxLiteral;  // longest literal length allowed
  const unsigned lookahead;   // second context look ahead
  unsigned h1, h2;            // low, high order context hashes of in[i..]
  const unsigned bucket;      // number of matches to search per hash - 1
  const unsigned shift1, shift2;  // how far to shift h1, h2 per hash
  const int minMatchBoth;     // max(minMatch, minMatch2)
  const unsigned rb;          // number of level 1 r bits in match code
  unsigned bits;              // pending output bits (level 1)
  unsigned nbits;             // number of bits in bits
  unsigned rpos, wpos;        // read, write pointers
#ifdef ZPAQ_A64_SHORT_INDEX
  bool shortIndex=false;
#endif
  unsigned idx;               // BWT index
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_DIVBWT)
  const unsigned char* bwt=nullptr;
  static constexpr unsigned bwtExtra=2;
#else
  static constexpr unsigned bwtExtra=1;
#endif
  const unsigned* sa;         // suffix array for BWT or LZ77-SA
  unsigned* isa;              // inverse suffix array for LZ77-SA
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_SUFFIX)
  a64::lz::RankMap ranks;
  bool chains=false;
#endif
  enum {BUFSIZE=1<<14};       // output buffer size
  unsigned char buf[BUFSIZE]; // output buffer

  void write_literal(unsigned i, unsigned& lit);
  void write_match(unsigned len, unsigned off);
  void fill();  // encode to buf
  template<bool UseSuffixArray, unsigned Mode=0, unsigned Match=0,
           unsigned Bucket=0, unsigned Ahead=0, bool Fixed=false, bool Short=false> void fillLz();

  // write k bits of x
  void putb(unsigned x, int k) {
    x&=(1<<k)-1;
    bits|=x<<nbits;
    nbits+=k;
    while (nbits>7) {
      assert(wpos<BUFSIZE);
      buf[wpos++]=bits, bits>>=8, nbits-=8;
    }
  }

  // write last byte
  void flush() {
    assert(wpos<BUFSIZE);
    if (nbits>0) buf[wpos++]=bits;
    bits=nbits=0;
  }

  // write 1 byte
  void put(int c) {
    assert(wpos<BUFSIZE);
    buf[wpos++]=c;
  }

public:
  LZBuffer(StringBuffer& inbuf, int args[], const unsigned* sap=0);

  // return 1 byte of compressed output (overrides Reader)
  int get() override {
    int c=-1;
    if (rpos==wpos) fill();
    if (rpos<wpos) c=buf[rpos++];
    if (rpos==wpos) rpos=wpos=0;
    return c;
  }

#if defined(ZPAQ_JIT_A64) && ZPAQ_A64_POLICY == 3
  size_t projected(size_t ready) const {
    const size_t buffered=wpos-rpos;
    if (level==3) return ready+buffered+(n+5-i);
    // Extrapolate the observed LZ output rate. No extra call to fill().
    return ready+buffered+(i && i<n ? ready*(n-i)/i : 0);
  }
#endif
  // Read up to p[0..n-1] and return bytes read.
  int read(char* p, int n) override;
};

#if defined(ZPAQ_JIT_A64) && ZPAQ_A64_POLICY == 3
size_t projectedSymbols(const Reader& in, size_t ready) {
  if (typeid(in)==typeid(LZBuffer))
    return static_cast<const LZBuffer&>(in).projected(ready);
  return ready;
}
#endif

// LZ/BWT preprocessor for levels 1..3 compression and e8e9 filter.
// Level 1 uses variable length LZ77 codes like in the lazy compressor:
//
//   00,n,L[n] = n literal bytes
//   mm,mmm,n,ll,r,q (mm > 00) = match 4*n+ll at offset (q<<rb)+r-1
//
// where q is written in 8mm+mmm-8 (0..23) bits with an implied leading 1 bit
// and n is written using interleaved Elias Gamma coding, i.e. the leading
// 1 bit is implied, remaining bits are preceded by a 1 and terminated by
// a 0. e.g. abc is written 1,b,1,c,0. Codes are packed LSB first and
// padded with leading 0 bits in the last byte. r is a number with rb bits,
// where rb = log2(blocksize) - 24.
//
// Level 2 is byte oriented LZ77 with minimum match length m = $4 = args[3]
// with m in 1..64. Lengths and offsets are MSB first:
// 00xxxxxx   x+1 (1..64) literals follow
// yyxxxxxx   y+1 (2..4) offset bytes follow, match length x+m (m..m+63)
//
// Level 3 is BWT with the end of string byte coded as 255 and the
// last 4 bytes giving its position LSB first.

// Read n bytes of compressed output into p and return number of
// bytes read in 0..n. 0 signals EOF (overrides Reader).
int LZBuffer::read(char* p, int n) {
  if (rpos==wpos) fill();
  int nr=n;
  if (nr>int(wpos-rpos)) nr=wpos-rpos;
  if (nr) memcpy(p, buf+rpos, nr);
  rpos+=nr;
  assert(rpos<=wpos);
  if (rpos==wpos) rpos=wpos=0;
  return nr;
}

LZBuffer::LZBuffer(StringBuffer& inbuf, int args[], const unsigned* sap):
    ht((args[1]&3)==3 ? (inbuf.size()+bwtExtra)*!sap // BWT scratch
#ifdef ZPAQ_A64_SHORT_INDEX
        : a64::lz::ShortIndex::eligible(inbuf.size(),args) ? 9*inbuf.size()
#endif
        : args[5]-args[0]<21 ? 1u<<args[5]         // for LZ77 hash table
        : (inbuf.size()*!sap)+(1u<<17<<args[0])),  // for LZ77 SA and ISA
    in(inbuf.data()),
    checkbits(args[5]-args[0]<21 ? 12-args[0] : 17+args[0]),
    level(args[1]&3),
    htsize(ht.size()),
    n(inbuf.size()),
    i(0),
    minMatch(args[2]),
    minMatch2(args[3]),
    maxMatch(BUFSIZE*3),
    maxLiteral(BUFSIZE/4),
    lookahead(args[6]),
    h1(0), h2(0),
    bucket((1<<args[4])-1),
    shift1(minMatch>0 ? (args[5]-1)/minMatch+1 : 1),
    shift2(minMatch2>0 ? (args[5]-1)/minMatch2+1 : 0),
    minMatchBoth(std::max(minMatch, minMatch2+lookahead)+4),
    rb(args[0]>4 ? args[0]-4 : 0),
    bits(0), nbits(0), rpos(0), wpos(0),
    idx(0), sa(0), isa(0) {
  assert(args[0]>=0);
  assert(n<=(1u<<20<<args[0]));
  assert(args[1]>=1 && args[1]<=7 && args[1]!=4);
  assert(level>=1 && level<=3);
  if ((minMatch<4 && level==1) || (minMatch<1 && level==2))
    error("match length $3 too small");

#ifdef ZPAQ_A64_SHORT_INDEX
  shortIndex=a64::lz::ShortIndex::eligible(n,args);
  if (shortIndex)
    a64::lz::ShortIndex::prepare(in,n,&ht[8*n]);
#endif

  // e8e9 transform
  if (args[1]>4 && !sap) e8e9(inbuf.data(), n);

  // build suffix array if not supplied
  if (args[5]-args[0]>=21 || level==3) {  // LZ77-SA or BWT
    if (sap)
      sa=sap;
    else {
      assert(ht.size()>=n);
      assert(ht.size()>0);
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_DIVBWT)
      if (level==3 && n>0) {
        // divbwt copies its result forward. Source word k starts at
        // byte 4+4*k, past every destination byte through k+1. Keep
        // room for n+1 work words without modifying the caller's data.
        auto* bytes=reinterpret_cast<unsigned char*>(&ht[0]);
        const int primary=divbwt(in,bytes,reinterpret_cast<int*>(&ht[1]),n);
        if (primary>0 && unsigned(primary)<=n) {
          std::memmove(bytes+primary+1,bytes+primary,n-primary);
          bytes[primary]=255;
          for (int j=0; j<4; ++j) bytes[n+1+j]=unsigned(primary)>>(8*j);
          bwt=bytes;
          return;
        }
      }
#endif
      sa=&ht[0];
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_SUFFIX)
#ifndef ZPAQ_A64_NO_PREFIX
      if (level<3 && bucket==127 && lookahead<=1 && minMatch>=4 &&
          a64::lz::PrefixChains::prepare(in,n,&ht[0])) {
        isa=&ht[n];
        chains=true;
        return;
      }
#endif
      if (n>0 && divsufsort(in, (int*)sa, n)==0 && level<3 && lookahead<=1)
        ranks.init(sa,n,&ht[n],1u<<checkbits);
#else
      if (n>0) divsufsort((const unsigned char*)in, (int*)sa, n);
#endif
    }
    if (level<3) {
      assert(ht.size()>=(n*(sap==0))+(1u<<17<<args[0]));
      isa=&ht[n*(sap==0)];
    }
  }
}

// Encode from in to buf until end of input or buf is not empty
void LZBuffer::fill() {

  // BWT
  if (level==3) {
    assert(in || n==0);
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_DIVBWT)
    if (bwt) {
      const auto used=std::min(unsigned(BUFSIZE)-wpos,n+5-i);
      std::memcpy(buf+wpos,bwt+i,used);
      wpos+=used;
      i+=used;
      return;
    }
#endif
    assert(sa);
    for (; wpos<BUFSIZE && i<n+5; ++i) {
      if (i==0) put(n>0 ? in[n-1] : 255);
      else if (i>n) put(idx&255), idx>>=8;
      else if (sa[i-1]==0) idx=i, put(255);
      else put(in[sa[i-1]-1]);
    }
    return;
  }

#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_LZ_SPEC)
#ifdef ZPAQ_A64_SHORT_INDEX
  if (shortIndex) return fillLz<false,1,5,7,0,true,true>();
#endif
  if (!minMatch2) {
    if (!isa && level==1 && !lookahead) {
#ifndef ZPAQ_A64_NO_FIXED_HASH
      // These hash tables have exactly 2^20 or 2^21 slots. A caller
      // can request the same match length with other dimensions.
      if (bucket==7 && shift1==4) {
        if (minMatch==5 && checkbits==12 && htsize==(1u<<20))
          return fillLz<false,1,5,7,0,true>();
        if (minMatch==6 && checkbits==11 && htsize==(1u<<21))
          return fillLz<false,1,6,7,0,true>();
      }
#endif
      if (bucket==7 && minMatch==5) return fillLz<false,1,5,7>();
      if (bucket==7 && minMatch==6) return fillLz<false,1,6,7>();
      if (bucket==3 && minMatch==4) return fillLz<false,1,4,3>();
      if (bucket==1 && minMatch==4) return fillLz<false,1,4,1>();
    }
    if (isa && bucket==127 && lookahead==1) {
      if (level==1 && minMatch==4) return fillLz<true,1,4,127,1>();
      if (level==2 && minMatch==12) return fillLz<true,2,12,127,1>();
    }
  }
#endif
  if (isa) fillLz<true>();
  else fillLz<false>();
}

// Only the search and index updates depend on the strategy. Both paths
// use the same decision to emit a match or keep accumulating literals.
template<bool UseSuffixArray, unsigned Mode, unsigned Match, unsigned Bucket, unsigned Ahead,
         bool Fixed, bool Short>
void LZBuffer::fillLz() {
  // The generic instantiations always read their parameters from the header.
  const int level=Mode ? int(Mode) : this->level;
  const unsigned minMatch=Mode ? Match : this->minMatch;
  const unsigned minMatch2=Mode ? 0u : this->minMatch2;
  const unsigned lookahead=Mode ? Ahead : this->lookahead;
  const unsigned bucket=Mode ? Bucket : this->bucket;
  static_assert(!Fixed || (!UseSuffixArray && Mode==1 && Bucket==7 && Ahead==0 &&
                           (Match==5 || Match==6)), "unsupported hash dimensions");
  const unsigned shift1=Fixed ? 4u : this->shift1;
  const int minMatchBoth=Fixed ? int(Match)+4 : this->minMatchBoth;
  const int checkbits=Fixed ? (Match==5 ? 12 : 11) : this->checkbits;
  const unsigned htsize=Fixed ? (Match==5 ? 1u<<20 : 1u<<21) : this->htsize;
  unsigned lit=0;  // number of output literals pending
  const unsigned mask=(1<<checkbits)-1;
  const auto matchAt=[&](unsigned p, unsigned length) {
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_LZ_WORDS)
    return a64::lz::match(in,p,i,n,maxMatch,length);
#else
    while (i+length<n && length<maxMatch && in[p+length]==in[i+length]) ++length;
    return length;
#endif
  };
  static_assert(!Short || (Fixed && Match==5));
  const auto nextKey=[&](unsigned key, unsigned pos) {
    if constexpr (Short) return ht[8*n+pos];
    return (((key*5)<<shift1)+(in[pos+minMatch]+1)*123456791u)&(htsize-1);
  };

#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_LZ_PREFETCH)
  // All bytes enter the index regardless of the final match. Compute
  // future addresses only. Each entry is still read and updated in order.
  constexpr bool prefetch=Mode==1 && Bucket==7 && !UseSuffixArray && !Short;
  constexpr unsigned span=16;
  unsigned future[span], look=0, step=0;
  const auto restart=[&] {
    look=h1;
    step=0;
    for (unsigned j=0; j<span && n-i>j+minMatchBoth; ++j) {
      future[j]=look=nextKey(look,i+j);
      __builtin_prefetch(&ht[look],1,3);
    }
  };
  if constexpr (prefetch) restart();
#endif
  while (i<n && wpos*2<BUFSIZE) {

    // Search for longest match, or pick closest in case of tie
    unsigned blen=minMatch-1;  // best match length
    unsigned bp=0;  // pointer to best match
    unsigned blit=0;  // literals before best match
    int bscore=0;  // best cost

    // Look up contexts in suffix array
    if constexpr (UseSuffixArray) {
      const auto consider=[&](unsigned p, unsigned h) {
        assert(p<n);
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_SUFFIX) && !defined(ZPAQ_A64_NO_CUTOFF)
        // Only the internal rank map guarantees the order and h<=1.
        // A match that beats bscore must include the byte at limit.
        // Since p<i, proving i+limit is in bounds also proves p+limit is.
        if (ranks && h) {
          const unsigned limit=a64::lz::lastTie(bscore);
          if (limit>=n-i || (limit>h && in[p+limit]!=in[i+limit])) return true;
        }
#endif
        const unsigned l=matchAt(p,h);
        unsigned l1;  // leading literals
        for (l1=h; l1>0 && in[p+l1-1]==in[i+l1-1]; --l1);
        int score=int(l-l1)*8-std::bit_width(i-p)-4*(lit==0 && l1>0)-11;
        for (unsigned a=0; a<h; ++a) score=score*5/8;
        if (score>bscore) blen=l, bp=p, blit=l1, bscore=score;
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_SUFFIX) && !defined(ZPAQ_A64_NO_CUTOFF)
        // For fixed h the matching prefix cannot grow farther along
        // this direction. Keep the earlier match when scores tie.
        if (ranks && h && bscore>=a64::lz::lookaheadScore(l)) return true;
#endif
        return l<blen || l<minMatch || l>255;
      };
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_SUFFIX)
      if (chains) {
        using Chain=a64::lz::PrefixChains;
        if (sa[i]&Chain::mark) {
          for (unsigned h=0; h<=lookahead; ++h) {
            if (n-i<h+2 || ((i+h)^i)>mask) continue;
            Chain::Order order;
            Chain::sort(in,n,sa,i,h,order);
            for (int j=-1; j<=1; j+=2) {
              const unsigned end=j<0 ? order.rank : order.size-1-order.rank;
              for (unsigned k=1; k<=end; ++k)
                if (consider(order.entries[order.rank+j*k]-h,h)) break;
            }
            if (bscore<=0 || blen<minMatch) break;
          }
        }
      }
      else if (ranks)
        ranks.search(sa,n,i,mask,bucket,lookahead,minMatch,blen,bscore,consider);
      else
#endif
      {
        if (sa[isa[i&mask]]!=i) // rebuild ISA
          for (unsigned j=0; j<n; ++j)
            if ((sa[j]&~mask)==(i&~mask))
              isa[sa[j]&mask]=j;
        for (unsigned h=0; h<=lookahead; ++h) {
          unsigned q=isa[(h+i)&mask];  // location of h+i in SA
          assert(q<n);
          if (sa[q]!=h+i) continue;
          for (int j=-1; j<=1; j+=2) {  // search backward and forward
            for (unsigned k=1; k<=bucket; ++k) {
              unsigned p;  // match to be tested
              if (q+j*k<n && (p=sa[q+j*k]-h)<i && consider(p,h)) break;
            }
          }
          if (bscore<=0 || blen<minMatch) break;
        }
      }
    }

    // Look up contexts in a hash table.
    // Try the longest context orders first. If a match is found, then
    // skip the lower order as a speed optimization.
    else if (level==1 || minMatch<=64) {
      if (minMatch2>0) {
        for (unsigned k=0; k<=bucket; ++k) {
          unsigned p=ht[h2^k];
          if (p && (p&mask)==(in[i+3]&mask)) {
            p>>=checkbits;
            if (p<i && i+blen<=n && in[p+blen-1]==in[i+blen-1]) {
              const unsigned l=matchAt(p,lookahead);
              if (l>=minMatch2+lookahead) {
                int l1;  // length back from lookahead
                for (l1=lookahead; l1>0 && in[p+l1-1]==in[i+l1-1]; --l1);
                assert(l1>=0 && l1<=int(lookahead));
                int score=int(l-l1)*8-std::bit_width(i-p)-8*(lit==0 && l1>0)-11;
                if (score>bscore) blen=l, bp=p, blit=l1, bscore=score;
              }
            }
          }
          if (blen>=128) break;
        }
      }

      // Search the lower order context
      if ((!minMatch2 || blen<minMatch2) && n-i>=4) {
        const auto consider=[&](unsigned p) {
          p>>=checkbits;
          if (p<i && i+blen<=n && in[p+blen-1]==in[i+blen-1]) {
            const unsigned l=matchAt(p,0);
            int score=l*8-std::bit_width(i-p)-2*(lit>0)-11;
            if (score>bscore) blen=l, bp=p, blit=0, bscore=score;
          }
        };
        const unsigned tag=in[i+3]&mask;
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_LZ_PROBE)
        if constexpr (Mode==1 && Bucket==7 && !UseSuffixArray) {
          if (htsize>=8) {
            unsigned candidates=a64::lz::candidates(&ht[h1&~7u],h1,tag,mask);
#ifndef ZPAQ_A64_NO_FULL_ROW
            // The six-byte preset often reuses a full row. If all
            // eight tags match, visit it directly in the same XOR order.
            if constexpr (Fixed && Match==6) {
              if (candidates==255 && n-i>=8) {
#ifdef __clang__
#pragma clang loop unroll(full)
#endif
                for (unsigned k=0; k<8; ++k) {
                  if (const auto p=ht[h1^k]) consider(p);
                  if (blen>=128) break;
                }
                candidates=0;
              }
            }
#endif
            while (candidates) {
              const unsigned k=std::countr_zero(candidates);
              candidates&=candidates-1;
              if (const auto p=ht[h1^k]) consider(p);
              if (blen>=128) break;
            }
          }
        }
        else
#endif
        for (unsigned k=0; k<=bucket; ++k) {
          const unsigned p=ht[h1^k];
          if (p && (p&mask)==tag) consider(p);
          if (blen>=128) break;
        }
      }
    }

    // If match is long enough, then output any pending literals first,
    // and then the match. blen is the length of the match.
    assert(i>=bp);
    const unsigned off=i-bp;  // offset
    if (off>0 && bscore>0
        && blen-blit>=minMatch+(level==2)*((off>=(1<<16))+(off>=(1<<24)))) {
      lit+=blit;
      write_literal(i+blit, lit);
      write_match(blen-blit, off);
    }

    // Otherwise add to literal length
    else {
      blen=1;
      ++lit;
    }

    // Update index, advance blen bytes
    if constexpr (UseSuffixArray)
      i+=blen;
    else {
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_LZ_PREFETCH)
#ifndef ZPAQ_A64_NO_MATCH_INSERT
      if constexpr (prefetch && Fixed) {
        if (blen>=4 && n-i>blen+span+minMatchBoth) {
          // A match resets the pending literal count. All intervening
          // positions have both an insertion and a valid lookahead.
          const unsigned end=i+blen;
#ifdef __clang__
#pragma clang loop unroll_count(4)
#endif
          for (; i<end; ++i) {
            const unsigned ih=((i*1234547)>>19)&bucket;
            ht[h1^ih]=(i<<checkbits)|in[i+3];
            h1=future[step];
            future[step]=look=nextKey(look,i+span);
            __builtin_prefetch(&ht[look],1,3);
            step=(step+1)&(span-1);
          }
          continue;
        }
      }
#endif
      // For a long match without a full lookahead, insert every byte
      // normally and refill the lookahead window at the new cursor.
      if constexpr (prefetch) {
        if (blen>=64) {
          const unsigned end=i+blen;
          assert(end<=n && !lit);
          const unsigned stop=std::min(end,n-std::min(n,unsigned(minMatchBoth)));
          for (; i<stop; ++i) {
            const unsigned ih=((i*1234547)>>19)&bucket;
            ht[h1^ih]=(i<<checkbits)|(in[i+3]&mask);
            h1=nextKey(h1,i);
          }
          i=end;
          restart();
          continue;
        }
      }
#endif
      while (blen--) {
        if (i+minMatchBoth<n) {
          unsigned ih=((i*1234547)>>19)&bucket;
          const unsigned p=(i<<checkbits)|(in[i+3]&mask);
          assert(ih<=bucket);
          if (minMatch2) {
            ht[h2^ih]=p;
            h2=(((h2*9)<<shift2)
                +(in[i+minMatch2+lookahead]+1)*23456789u)&(htsize-1);
          }
          ht[h1^ih]=p;
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_LZ_PREFETCH)
          if constexpr (prefetch) {
            h1=future[step];
            if (n-i>span+minMatchBoth) {
              future[step]=look=nextKey(look,i+span);
              __builtin_prefetch(&ht[look],1,3);
            }
            step=(step+1)&(span-1);
          }
          else
#endif
            h1=nextKey(h1,i);
        }
        ++i;
      }
    }

#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_LZ_PREFETCH) && !defined(ZPAQ_A64_NO_LZ_RUN)
    // Continue only while the eight tags prove a literal. Each
    // position is inserted before testing the next one, as above.
    if constexpr (prefetch) {
      if (lit>=8 && htsize>=8) {
        // No candidate means bp=0, bscore=0 and blen=minMatch-1.
        while (lit<maxLiteral && n-i>span+minMatchBoth) {
          const auto tag=in[i+3]&mask;
          const auto* row=&ht[h1&~7u];
          if (!a64::lz::noCandidate(row, tag, mask)) break;
          // An empty search still updates the index.
          const unsigned ih=((i*1234547)>>19)&bucket;
          ht[h1^ih]=(i<<checkbits)|tag;
          h1=future[step];
          future[step]=look=nextKey(look,i+span);
          __builtin_prefetch(&ht[look],1,3);
          step=(step+1)&(span-1);
          ++i;
          ++lit;
        }
      }
    }
#endif

#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_SUFFIX)
    if constexpr (UseSuffixArray) {
      // A match can end this call to fill(). Never start a run
      // that would be lost when the local literal count expires.
      if (chains && wpos*2<BUFSIZE) {
        while (lit<maxLiteral && i<n && !(sa[i]&a64::lz::PrefixChains::mark)) {
          // A skipped position has no candidate with a positive score.
          ++lit;
          ++i;
        }
      }
    }
#endif

    // Write long literals to keep buf from filling up
    if (lit>=maxLiteral)
      write_literal(i, lit);
  }

  // Write pending literals at end of input
  assert(i<=n);
  if (i==n) {
    write_literal(n, lit);
    flush();
  }
}

// Write literal sequence in[i-lit..i-1], set lit=0
void LZBuffer::write_literal(unsigned i, unsigned& lit) {
  assert(lit>=0);
  assert(i>=0 && i<=n);
  assert(i>=lit);
  if (level==1) {
    if (lit<1) return;
    int ll=std::bit_width(lit);
    assert(ll>=1 && ll<=24);
    putb(0, 2);
    --ll;
    while (--ll>=0) {
      putb(1, 1);
      putb((lit>>ll)&1, 1);
    }
    putb(0, 1);
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_LZ_BULK)
    // Eight literal bytes retain the pending bit count. The carry is
    // exactly the high nbits bits of the input word.
    if (lit>=8) {
      assert(wpos+lit<=BUFSIZE);
      if (!nbits) {
        std::memcpy(buf+wpos,in+i-lit,lit);
        wpos+=lit;
        lit=0;
        return;
      }
      do {
        std::uint64_t value;
        std::memcpy(&value,in+i-lit,8);
        const auto output=(value<<nbits)|bits;
        bits=unsigned(value>>(64-nbits));
        std::memcpy(buf+wpos,&output,8);
        wpos+=8;
        lit-=8;
      } while (lit>=8);
    }
#endif
    while (lit) putb(in[i-lit--], 8);
  }
  else {
    assert(level==2);
    while (lit>0) {
      unsigned lit1=lit;
      if (lit1>64) lit1=64;
      put(lit1-1);
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_LZ_BULK)
      assert(wpos+lit1<=BUFSIZE);
      std::memcpy(buf+wpos,in+i-lit,lit1);
      wpos+=lit1;
#else
      for (unsigned j=i-lit; j<i-lit+lit1; ++j) put(in[j]);
#endif
      lit-=lit1;
    }
  }
}

// Write match sequence of given length and offset
void LZBuffer::write_match(unsigned len, unsigned off) {

  // mm,mmm,n,ll,r,q[mmmmm-8] = match n*4+ll, offset ((q-1)<<rb)+r+1
  if (level==1) {
    assert(len>=minMatch && len<=maxMatch);
    assert(off>0);
    assert(len>=4);
    assert(rb>=0 && rb<=8);
    int ll=std::bit_width(len)-1;
    assert(ll>=2);
    off+=(1<<rb)-1;
    int lo=std::bit_width(off)-1-rb;
    assert(lo>=0 && lo<=23);
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_LZ_PACK)
    if (len<a64::lz::lengths.size() && wpos+8<=BUFSIZE) {
      const auto r=a64::lz::lengths[len];
      const unsigned payload=off^(1u<<(lo+rb));
      const unsigned low=((lo+8)>>3)|((lo&7)<<2);
      // At most 18 length bits, 31 offset bits and 7 pending bits.
      const auto code=r.code|low|(std::uint64_t(payload)<<r.width);
      const auto word=(code<<nbits)|bits;
      const auto width=r.width+lo+rb+nbits;
      assert(width<=56);
      std::memcpy(buf+wpos,&word,8);
      wpos+=width/8;
      nbits=width&7;
      bits=unsigned(word>>(width&~7u));
      return;
    }
#endif
    putb((lo+8)>>3, 2);// mm
    putb(lo&7, 3);     // mmm
    while (--ll>=2) {  // n
      putb(1, 1);
      putb((len>>ll)&1, 1);
    }
    putb(0, 1);
    putb(len&3, 2);    // ll
    putb(off, rb);     // r
    putb(off>>rb, lo); // q
  }

  // x[2]:len[6] off[x-1]
  else {
    assert(level==2);
    assert(minMatch>=1 && minMatch<=64);
    --off;
    while (len>0) {  // Split long matches to len1=minMatch..minMatch+63
      const unsigned len1=len>minMatch*2+63 ? minMatch+63 :
          len>minMatch+63 ? len-minMatch : len;
      assert(wpos<BUFSIZE-5);
      assert(len1>=minMatch && len1<minMatch+64);
      if (off<(1<<16)) {
        put(64+len1-minMatch);
        put(off>>8);
        put(off);
      }
      else if (off<(1<<24)) {
        put(128+len1-minMatch);
        put(off>>16);
        put(off>>8);
        put(off);
      }
      else {
        put(192+len1-minMatch);
        put(off>>24);
        put(off>>16);
        put(off>>8);
        put(off);
      }
      len-=len1;
    }
  }
}


void encodeSegment(Compressor& co, StringBuffer* in, int args[]) {
  if (args[1]>=1 && args[1]<=7 && args[1]!=4) {  // LZ77 or BWT
    LZBuffer lz(*in, args);
    co.setInput(&lz);
    co.compress();
  }
  else {  // compress with e8e9 or no preprocessing
    if (args[1]>=4 && args[1]<=7)
      e8e9(in->data(), in->size());
    co.setInput(in);
    co.compress();
  }
}

}  // namespace libzpaq
