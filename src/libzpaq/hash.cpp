// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "libzpaq.h"
#include "common/byte_order.h"
#include "arm_features.h"
#include <bit>

namespace libzpaq {

//////////////////////////// SHA1 ////////////////////////////

// SHA1 code, see http://en.wikipedia.org/wiki/SHA-1

// Start a new hash
void SHA1::init() {
  len=0;
  h[0]=0x67452301;
  h[1]=0xEFCDAB89;
  h[2]=0x98BADCFE;
  h[3]=0x10325476;
  h[4]=0xC3D2E1F0;
  memset(w, 0, sizeof(w));
}

// Return old result and start a new hash
const char* SHA1::result() {

  // pad and append length
  const U64 s=len;
  put(0x80);
  while ((len&511)!=448)
    put(0);
  put(s>>56);
  put(s>>48);
  put(s>>40);
  put(s>>32);
  put(s>>24);
  put(s>>16);
  put(s>>8);
  put(s);

  for (int i=0; i<5; ++i) zpaq_detail::storeBE32(h[i], hbuf+4*i);

  // return hash prior to clearing state
  init();
  return hbuf;
}

static constexpr U32 sha1Constants[4]={0x5A827999, 0x6ED9EBA1, 0x8F1BBCDC, 0xCA62C1D6};

#ifdef ZPAQ_APPLE_ARM_CRYPTO
static bool sha1Accelerated() {
  static const bool accelerated=zpaq_detail::armFeature("hw.optional.arm.FEAT_SHA1");
  return accelerated;
}

// Process four rounds at a time. Input words are already in host order.
// After each group E is the previous A rotated right by two bits.
__attribute__((target("sha2,neon")))
static inline void sha1Arm(U32* h, const U32* w, const U32* k) {
  auto abcd=vld1q_u32(h);
  U32 e=h[4];
  uint32x4_t schedule[4]={vld1q_u32(w), vld1q_u32(w+4),
                          vld1q_u32(w+8), vld1q_u32(w+12)};
  #pragma clang loop unroll(full)
  for (int i=0; i<20; ++i) {
    auto& words=schedule[i%4];
    const auto wk=vaddq_u32(words, vdupq_n_u32(k[i/5]));
    if (i<16) {
      const auto next=vsha1su0q_u32(words, schedule[(i+1)%4], schedule[(i+2)%4]);
      words=vsha1su1q_u32(next, schedule[(i+3)%4]);
    }
    const U32 nextE=vsha1h_u32(vgetq_lane_u32(abcd, 0));
    if (i<5) abcd=vsha1cq_u32(abcd, e, wk);
    else if (i>=10 && i<15) abcd=vsha1mq_u32(abcd, e, wk);
    else abcd=vsha1pq_u32(abcd, e, wk);
    e=nextE;
  }
  vst1q_u32(h, vaddq_u32(vld1q_u32(h), abcd));
  h[4]+=e;
}
#endif

#if defined(ZPAQ_APPLE_ARM_CRYPTO) && defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_DIGEST_BATCH)
// Host feature check and intermediate state outside the complete-block loop.
// Each trailing byte still passes through put(), including the final padding.
__attribute__((target("sha2,neon")))
static void sha1Blocks(U32* h, const unsigned char* p, size_t bytes) {
  U32 state[5];
  memcpy(state,h,sizeof(state));
  do {
    U32 words[16];
    for (int i=0; i<4; ++i)
      vst1q_u32(words+4*i, vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p+16*i))));
    sha1Arm(state, words, sha1Constants);
    p+=64;
    bytes-=64;
  } while (bytes);
  memcpy(h,state,sizeof(state));
}
#endif

// Hash buf[0..n-1]
void SHA1::write(const char* buf, int64_t n) {
  const unsigned char* p=(const unsigned char*) buf;
  for (; n>0 && (U32(len)&511)!=0; --n) put(*p++);
#if defined(ZPAQ_APPLE_ARM_CRYPTO) && defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_DIGEST_BATCH)
  if (n>=128 && sha1Accelerated()) {
    const size_t bytes=size_t(n)&~size_t(63);
    sha1Blocks(h,p,bytes);
    len+=U64(bytes)*8;
    n-=bytes;
    p+=bytes;
  }
#endif
  for (; n>=64; n-=64) {
    for (int i=0; i<16; ++i, p+=4) w[i]=zpaq_detail::loadBE32(p);
    len+=512;
    process();
  }
  for (; n>0; --n) put(*p++);
}

// Hash 1 block of 64 bytes
void SHA1::process() {
  const auto& k=sha1Constants;
#ifdef ZPAQ_APPLE_ARM_CRYPTO
  if (sha1Accelerated()) return sha1Arm(h, w, k);
#endif
  U32 a=h[0], b=h[1], c=h[2], d=h[3], e=h[4];
  #define f(a,b,c,d,e,i) \
    if (i>=16) \
      w[(i)&15]^=w[(i-3)&15]^w[(i-8)&15]^w[(i-14)&15], \
      w[(i)&15]=std::rotl(w[(i)&15], 1); \
    e+=std::rotl(a, 5)+k[(i)/20]+w[(i)&15] \
      +((i)%40>=20 ? b^c^d : i>=40 ? (b&c)|(d&(b|c)) : d^(b&(c^d))); \
    b=std::rotl(b, 30);
  #define r(i) f(a,b,c,d,e,i) f(e,a,b,c,d,i+1) f(d,e,a,b,c,i+2) \
               f(c,d,e,a,b,i+3) f(b,c,d,e,a,i+4)
  r(0)  r(5)  r(10) r(15) r(20) r(25) r(30) r(35)
  r(40) r(45) r(50) r(55) r(60) r(65) r(70) r(75)
  #undef f
  #undef r
  h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e;
}

//////////////////////////// SHA256 //////////////////////////

void SHA256::init() {
  len0=len1=0;
  s[0]=0x6a09e667;
  s[1]=0xbb67ae85;
  s[2]=0x3c6ef372;
  s[3]=0xa54ff53a;
  s[4]=0x510e527f;
  s[5]=0x9b05688c;
  s[6]=0x1f83d9ab;
  s[7]=0x5be0cd19;
  memset(w, 0, sizeof(w));
}

void SHA256::process() {

  #define m(i) \
     w[(i)&15]+=w[(i-7)&15] \
       +(std::rotr(w[(i-15)&15],7)^std::rotr(w[(i-15)&15],18)^(w[(i-15)&15]>>3)) \
       +(std::rotr(w[(i-2)&15],17)^std::rotr(w[(i-2)&15],19)^(w[(i-2)&15]>>10))

  #define r(a,b,c,d,e,f,g,h,i) { \
    unsigned t1=std::rotr(e,14)^e; \
    t1=std::rotr(t1,5)^e; \
    h+=std::rotr(t1,6)+((e&f)^(~e&g))+k[i]+w[(i)&15]; } \
    d+=h; \
    {unsigned t1=std::rotr(a,9)^a; \
    t1=std::rotr(t1,11)^a; \
    h+=std::rotr(t1,2)+((a&b)^(c&(a^b))); }

  #define mr(a,b,c,d,e,f,g,h,i) m(i); r(a,b,c,d,e,f,g,h,i);

  #define r8(i) \
    r(a,b,c,d,e,f,g,h,i);   \
    r(h,a,b,c,d,e,f,g,i+1); \
    r(g,h,a,b,c,d,e,f,i+2); \
    r(f,g,h,a,b,c,d,e,i+3); \
    r(e,f,g,h,a,b,c,d,i+4); \
    r(d,e,f,g,h,a,b,c,i+5); \
    r(c,d,e,f,g,h,a,b,i+6); \
    r(b,c,d,e,f,g,h,a,i+7);

  #define mr8(i) \
    mr(a,b,c,d,e,f,g,h,i);   \
    mr(h,a,b,c,d,e,f,g,i+1); \
    mr(g,h,a,b,c,d,e,f,i+2); \
    mr(f,g,h,a,b,c,d,e,i+3); \
    mr(e,f,g,h,a,b,c,d,i+4); \
    mr(d,e,f,g,h,a,b,c,i+5); \
    mr(c,d,e,f,g,h,a,b,i+6); \
    mr(b,c,d,e,f,g,h,a,i+7);

  static const unsigned k[64]={
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5,
    0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
    0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
    0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
    0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
    0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5,
    0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

  unsigned a=s[0];
  unsigned b=s[1];
  unsigned c=s[2];
  unsigned d=s[3];
  unsigned e=s[4];
  unsigned f=s[5];
  unsigned g=s[6];
  unsigned h=s[7];

  r8(0);
  r8(8);
  mr8(16);
  mr8(24);
  mr8(32);
  mr8(40);
  mr8(48);
  mr8(56);

  s[0]+=a;
  s[1]+=b;
  s[2]+=c;
  s[3]+=d;
  s[4]+=e;
  s[5]+=f;
  s[6]+=g;
  s[7]+=h;

  #undef mr8
  #undef r8
  #undef mr
  #undef r
  #undef m
};

// Return old result and start a new hash
const char* SHA256::result() {

  // pad and append length
  const unsigned s1=len1, s0=len0;
  put(0x80);
  while ((len0&511)!=448) put(0);
  put(s1>>24);
  put(s1>>16);
  put(s1>>8);
  put(s1);
  put(s0>>24);
  put(s0>>16);
  put(s0>>8);
  put(s0);

  for (int i=0; i<8; ++i) zpaq_detail::storeBE32(s[i], hbuf+4*i);

  // return hash prior to clearing state
  init();
  return hbuf;
}

}  // namespace libzpaq
