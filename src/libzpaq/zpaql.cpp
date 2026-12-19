// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "libzpaq/jit.h"
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_LOCAL_PC)
#include <type_traits>
#endif
#ifdef ZPAQ_JIT_A64
#include "aarch64/options.hpp"
#endif

#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_REPEAT)
#include "aarch64/ring.hpp"
#endif

namespace libzpaq {

/////////////////////////// ZPAQL //////////////////////////

// Write header to out2, return true if HCOMP/PCOMP section is present.
// If pp is true, then write only the postprocessor code.
bool ZPAQL::write(Writer* out2, bool pp) {
  if (header.size()<=6) return false;
  assert(header[0]+256*header[1]==cend-2+hend-hbegin);
  assert(cend>=7);
  assert(hbegin>=cend);
  assert(hend>=hbegin);
  assert(out2);
  if (!pp) {  // if not a postprocessor then write COMP
    for (int i=0; i<cend; ++i)
      out2->put(header[i]);
  }
  else {  // write PCOMP size only
    out2->put((hend-hbegin)&255);
    out2->put((hend-hbegin)>>8);
  }
  for (int i=hbegin; i<hend; ++i)
    out2->put(header[i]);
  return true;
}

// Read header from in2
int ZPAQL::read(Reader* in2) {

  // Get header size and allocate
  int hsize=in2->get();
  hsize+=in2->get()*256;
  header.resize(hsize+300);
  cend=hbegin=hend=0;
  header[cend++]=hsize&255;
  header[cend++]=hsize>>8;
  while (cend<7) header[cend++]=in2->get(); // hh hm ph pm n

  // Read COMP
  int n=header[cend-1];
  for (int i=0; i<n; ++i) {
    int type=in2->get();  // component type
    if (type<0 || type>255) error("unexpected end of file");
    header[cend++]=type;  // component type
    int size=compsize[type];
    if (size<1) error("Invalid component type");
    if (cend+size>hsize) error("COMP overflows header");
    for (int j=1; j<size; ++j)
      header[cend++]=in2->get();
  }
  if ((header[cend++]=in2->get())!=0) error("missing COMP END");

  // Insert a guard gap and read HCOMP
  hbegin=hend=cend+128;
  if (hend>hsize+129) error("missing HCOMP");
  while (hend<hsize+129) {
    assert(hend<header.isize()-8);
    int op=in2->get();
    if (op==-1) error("unexpected end of file");
    header[hend++]=op;
  }
  if ((header[hend++]=in2->get())!=0) error("missing HCOMP END");
  assert(cend>=7 && cend<header.isize());
  assert(hbegin==cend+128 && hbegin<header.isize());
  assert(hend>hbegin && hend<header.isize());
  assert(hsize==header[0]+256*header[1]);
  assert(hsize==cend-2+hend-hbegin);
  allocx(rcode, rcode_size, 0);  // clear JIT code
  return cend+hend-hbegin;
}

// Free memory, but preserve output, sha1 pointers
void ZPAQL::clear() {
  cend=hbegin=hend=0;  // COMP and HCOMP locations
  a=b=c=d=f=pc=0;      // machine state
  header.resize(0);
  h.resize(0);
  m.resize(0);
  r.resize(0);
  allocx(rcode, rcode_size, 0);
}

// Constructor
ZPAQL::ZPAQL() {
  output=0;
  sha1=0;
  rcode=0;
  rcode_size=0;
  clear();
  outbuf.resize(outputChunk);
  bufptr=0;
}

ZPAQL::~ZPAQL() {
  allocx(rcode, rcode_size, 0);
}

// Initialize machine state as HCOMP
void ZPAQL::inith() {
  assert(header.isize()>6);
  assert(output==0);
  assert(sha1==0);
  init(header[2], header[3]); // hh, hm
}

// Initialize machine state as PCOMP
void ZPAQL::initp() {
  assert(header.isize()>6);
  init(header[4], header[5]); // ph, pm
}

// Flush pending output
void ZPAQL::flush() {
  if (output) output->write(&outbuf[0], bufptr);
  if (sha1) sha1->write(&outbuf[0], bufptr);
  bufptr=0;
}

// pow(2, x)
static double pow2(int x) {
  double r=1;
  for (; x>0; x--) r+=r;
  return r;
}

// Return memory requirement in bytes
double ZPAQL::memory() {
  double mem=pow2(header[2]+2)+pow2(header[3])  // hh hm
            +pow2(header[4]+2)+pow2(header[5])  // ph pm
            +header.size();
  int cp=7;  // start of comp list
  for (int i=0; i<header[6]; ++i) {  // n
    assert(cp<cend);
    double size=pow2(header[cp+1]); // sizebits
    switch(header[cp]) {
      case CM: mem+=4*size; break;
      case ICM: mem+=64*size+1024; break;
      case MATCH: mem+=4*size+pow2(header[cp+2]); break; // bufbits
      case MIX2: mem+=2*size; break;
      case MIX: mem+=4*size*header[cp+3]; break; // m
      case ISSE: mem+=64*size+2048; break;
      case SSE: mem+=128*size; break;
    }
    cp+=compsize[header[cp]];
  }
  return mem;
}

// Initialize machine state to run a program.
void ZPAQL::init(int hbits, int mbits) {
  assert(header.isize()>0);
  assert(cend>=7);
  assert(hbegin>=cend+128);
  assert(hend>=hbegin);
  assert(hend<header.isize()-130);
  assert(header[0]+256*header[1]==cend-2+hend-hbegin);
  assert(bufptr==0);
  assert(outbuf.isize()>0);
  if (hbits>32) error("H too big");
  if (mbits>32) error("M too big");
#ifdef ZPAQ_JIT_A64
  // A caller can replace the header and reinitialize with different array sizes.
  allocx(rcode, rcode_size, 0);
#if ZPAQ_A64_POLICY == 0
  rcode_size=-1;
#endif
#endif
  h.resize(1, hbits);
  m.resize(1, mbits);
  r.resize(256);
  a=b=c=d=pc=f=0;
}

// Run program on input by interpreting header
void ZPAQL::run0(U32 input) {
  assert(cend>6);
  assert(hbegin>=cend+128);
  assert(hend>=hbegin);
  assert(hend<header.isize()-130);
  assert(m.size()>0);
  assert(h.size()>0);
  assert(header[0]+256*header[1]==cend+hend-hbegin-2);
  pc=hbegin;
  a=input;
  interpret<RunMode::untilHalt>();
}

// Keep the single-instruction entry point for external ZPAQL::step tracers.
int ZPAQL::execute() {
  return interpret<RunMode::singleStep>();
}

// Both modes share the instruction set. Normal execution can dispatch the
// next instruction without a call and return for every opcode.
template<ZPAQL::RunMode mode>
int ZPAQL::interpret() {
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_LOCAL_PC)
  // The same opcode switch serves the single-step oracle and the loop.
  // A local cursor replaces the member only in the loop. Avoid
  // store-to-load dependencies on every instruction. Publish all state
  // before an observable exit, including a callback that can throw.
  using Cursor=std::conditional_t<mode==RunMode::singleStep, int&, int>;
  Cursor pc=this->pc;
  auto commit=[&]() {this->pc=pc;};
  auto reload=[&]() {pc=this->pc;};
#else
  auto commit=[]() {};
  auto reload=[]() {};
#endif
  auto fault=[&]() {commit(); err(); reload();};
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_JOIN)
  // Fold adjacent operations only on their fall-through path. Dispatch
  // from another entry (even an operand) must still start at the exact PC.
  // Never read beyond the declared program while looking ahead.
  auto compareAndJump=[&](U8 comparison) {
    if (pc+1>=hend || header[pc]!=comparison) return;
    const U32 n=header[pc+1];
    f=comparison==223 ? a==n : a>n;
    pc+=2;
    if (pc+1<hend && header[pc]==47) {  // JF N
      const int offset=static_cast<signed char>(header[pc+1]);
      pc+=2;
      if (!f) pc+=offset;
    }
  };
#endif
  for (;;) {
    switch(header[pc++]) {
      case 0: fault(); break; // ERROR
      case 1: ++a; break; // A++
      case 2: --a; break; // A--
      case 3: a = ~a; break; // A!
      case 4: a = 0; break; // A=0
      case 7: a = r[header[pc++]]; // A=R N
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_JOIN)
        if constexpr (mode!=RunMode::singleStep) compareAndJump(223);
#endif
        break;
      case 8: swap(b); break; // B<>A
      case 9: ++b; break; // B++
      case 10: --b; break; // B--
      case 11: b = ~b; break; // B!
      case 12: b = 0; break; // B=0
      case 15: b = r[header[pc++]]; break; // B=R N
      case 16: swap(c); break; // C<>A
      case 17: ++c; break; // C++
      case 18: --c; break; // C--
      case 19: c = ~c; break; // C!
      case 20: c = 0; break; // C=0
      case 23: c = r[header[pc++]]; break; // C=R N
      case 24: swap(d); break; // D<>A
      case 25: ++d; break; // D++
      case 26: --d; break; // D--
      case 27: d = ~d; break; // D!
      case 28: d = 0; break; // D=0
      case 31: d = r[header[pc++]]; break; // D=R N
      case 32: swap(m(b)); break; // *B<>A
      case 33: ++m(b); break; // *B++
      case 34: --m(b); break; // *B--
      case 35: m(b) = ~m(b); break; // *B!
      case 36: m(b) = 0; break; // *B=0
      case 39: if (f) pc+=((header[pc]+128)&255)-127; else ++pc; break; // JT N
      case 40: swap(m(c)); break; // *C<>A
      case 41: ++m(c); break; // *C++
      case 42: --m(c); break; // *C--
      case 43: m(c) = ~m(c); break; // *C!
      case 44: m(c) = 0; break; // *C=0
      case 47: if (!f) pc+=((header[pc]+128)&255)-127; else ++pc; break; // JF N
      case 48: swap(h(d)); break; // *D<>A
      case 49: ++h(d); break; // *D++
      case 50: --h(d); break; // *D--
      case 51: h(d) = ~h(d); break; // *D!
      case 52: h(d) = 0; break; // *D=0
      case 55: r[header[pc++]] = a; break; // R=A N
      case 56: commit(); return 0; // HALT
      case 57: commit(); outc(a&255); reload(); break; // OUT
      case 59: a = (a+m(b)+512)*773; break; // HASH
      case 60: h(d) = (h(d)+a+512)*773; break; // HASHD
      case 63:  // JMP N
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_REPEAT)
        if constexpr (mode==RunMode::untilHalt) {
          // A=D A>0 JF 8 D-- A=*C *B=A C++ B++ OUT JMP -13.
          // Leave the byte that could call Writer or SHA1 to the next OUT.
          // Check the exact loop again after a callback. Work may start
          // anywhere in the program, including an operand or the JMP.
          static constexpr U8 loop[]={67,239,0,47,8,26,69,96,17,9,57,63,243};
          if (header[pc]==243 && d>=8 && pc>=12 && pc-12>=hbegin &&
              pc<hend && hend<=header.isize() &&
              bufptr>=0 && bufptr<outbuf.isize()-1 && m.size() &&
              std::memcmp(&header[pc-12],loop,sizeof(loop))==0) {
            const size_t count=std::min<size_t>(d,outbuf.isize()-1-bufptr);
            a64::repeatRing(m,&outbuf[bufptr],count,b,c);
            bufptr+=int(count);
            a=U8(outbuf[bufptr-1]);
            b+=U32(count);
            c+=U32(count);
            d-=U32(count);
            f=1;
          }
        }
#endif
        pc+=((header[pc]+128)&255)-127;
        break;
      case 64: break; // A=A
      case 65: a = b; break; // A=B
      case 66: a = c; // A=C
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_JOIN)
        if constexpr (mode!=RunMode::singleStep) {
          if (pc+2<hend && header[pc]==215 && header[pc+2]==80) {  // A>>= N, C=A
            a>>=header[pc+1]&31;
            c=a;
            pc+=3;
          }
        }
#endif
        break;
      case 67: a = d; // A=D
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_JOIN)
        if constexpr (mode!=RunMode::singleStep) compareAndJump(239);
#endif
        break;
      case 68: a = m(b); break; // A=*B
      case 69: a = m(c); // A=*C
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_JOIN)
        if constexpr (mode!=RunMode::singleStep) {
          // *B=A, C++, B++. Preserve byte truncation and aliasing.
          if (pc+2<hend && header[pc]==96 && header[pc+1]==17 && header[pc+2]==9) {
            m(b)=U8(a);
            ++c;
            ++b;
            pc+=3;
          }
        }
#endif
        break;
      case 70: a = h(d); break; // A=*D
      case 71: a = header[pc++]; break; // A= N
      case 72: b = a; break; // B=A
      case 73: break; // B=B
      case 74: b = c; break; // B=C
      case 75: b = d; break; // B=D
      case 76: b = m(b); break; // B=*B
      case 77: b = m(c); break; // B=*C
      case 78: b = h(d); break; // B=*D
      case 79: b = header[pc++]; break; // B= N
      case 80: c = a; break; // C=A
      case 81: c = b; break; // C=B
      case 82: break; // C=C
      case 83: c = d; break; // C=D
      case 84: c = m(b); break; // C=*B
      case 85: c = m(c); break; // C=*C
      case 86: c = h(d); break; // C=*D
      case 87: c = header[pc++]; break; // C= N
      case 88: d = a; break; // D=A
      case 89: d = b; break; // D=B
      case 90: d = c; break; // D=C
      case 91: break; // D=D
      case 92: d = m(b); break; // D=*B
      case 93: d = m(c); break; // D=*C
      case 94: d = h(d); break; // D=*D
      case 95: d = header[pc++]; break; // D= N
      case 96: m(b) = a; break; // *B=A
      case 97: m(b) = b; break; // *B=B
      case 98: m(b) = c; break; // *B=C
      case 99: m(b) = d; break; // *B=D
      case 100: break; // *B=*B
      case 101: m(b) = m(c); break; // *B=*C
      case 102: m(b) = h(d); break; // *B=*D
      case 103: m(b) = header[pc++]; break; // *B= N
      case 104: m(c) = a; break; // *C=A
      case 105: m(c) = b; break; // *C=B
      case 106: m(c) = c; break; // *C=C
      case 107: m(c) = d; break; // *C=D
      case 108: m(c) = m(b); break; // *C=*B
      case 109: break; // *C=*C
      case 110: m(c) = h(d); break; // *C=*D
      case 111: m(c) = header[pc++]; break; // *C= N
      case 112: h(d) = a; break; // *D=A
      case 113: h(d) = b; break; // *D=B
      case 114: h(d) = c; break; // *D=C
      case 115: h(d) = d; break; // *D=D
      case 116: h(d) = m(b); break; // *D=*B
      case 117: h(d) = m(c); break; // *D=*C
      case 118: break; // *D=*D
      case 119: h(d) = header[pc++]; break; // *D= N
      case 128: a += a; break; // A+=A
      case 129: a += b; break; // A+=B
      case 130: a += c; break; // A+=C
      case 131: a += d; break; // A+=D
      case 132: a += m(b); break; // A+=*B
      case 133: a += m(c); break; // A+=*C
      case 134: a += h(d); break; // A+=*D
      case 135: a += header[pc++]; break; // A+= N
      case 136: a -= a; break; // A-=A
      case 137: a -= b; break; // A-=B
      case 138: a -= c; break; // A-=C
      case 139: a -= d; break; // A-=D
      case 140: a -= m(b); break; // A-=*B
      case 141: a -= m(c); break; // A-=*C
      case 142: a -= h(d); break; // A-=*D
      case 143: a -= header[pc++]; break; // A-= N
      case 144: a *= a; break; // A*=A
      case 145: a *= b; break; // A*=B
      case 146: a *= c; break; // A*=C
      case 147: a *= d; break; // A*=D
      case 148: a *= m(b); break; // A*=*B
      case 149: a *= m(c); break; // A*=*C
      case 150: a *= h(d); break; // A*=*D
      case 151: a *= header[pc++]; break; // A*= N
      case 152: div(a); break; // A/=A
      case 153: div(b); break; // A/=B
      case 154: div(c); break; // A/=C
      case 155: div(d); break; // A/=D
      case 156: div(m(b)); break; // A/=*B
      case 157: div(m(c)); break; // A/=*C
      case 158: div(h(d)); break; // A/=*D
      case 159: div(header[pc++]); break; // A/= N
      case 160: mod(a); break; // A%=A
      case 161: mod(b); break; // A%=B
      case 162: mod(c); break; // A%=C
      case 163: mod(d); break; // A%=D
      case 164: mod(m(b)); break; // A%=*B
      case 165: mod(m(c)); break; // A%=*C
      case 166: mod(h(d)); break; // A%=*D
      case 167: mod(header[pc++]); break; // A%= N
      case 168: a &= a; break; // A&=A
      case 169: a &= b; break; // A&=B
      case 170: a &= c; break; // A&=C
      case 171: a &= d; break; // A&=D
      case 172: a &= m(b); break; // A&=*B
      case 173: a &= m(c); break; // A&=*C
      case 174: a &= h(d); break; // A&=*D
      case 175: a &= header[pc++]; break; // A&= N
      case 176: a &= ~ a; break; // A&~A
      case 177: a &= ~ b; break; // A&~B
      case 178: a &= ~ c; break; // A&~C
      case 179: a &= ~ d; break; // A&~D
      case 180: a &= ~ m(b); break; // A&~*B
      case 181: a &= ~ m(c); break; // A&~*C
      case 182: a &= ~ h(d); break; // A&~*D
      case 183: a &= ~ header[pc++]; break; // A&~ N
      case 184: a |= a; break; // A|=A
      case 185: a |= b; break; // A|=B
      case 186: a |= c; break; // A|=C
      case 187: a |= d; break; // A|=D
      case 188: a |= m(b); break; // A|=*B
      case 189: a |= m(c); break; // A|=*C
      case 190: a |= h(d); break; // A|=*D
      case 191: a |= header[pc++]; break; // A|= N
      case 192: a ^= a; break; // A^=A
      case 193: a ^= b; break; // A^=B
      case 194: a ^= c; break; // A^=C
      case 195: a ^= d; break; // A^=D
      case 196: a ^= m(b); break; // A^=*B
      case 197: a ^= m(c); break; // A^=*C
      case 198: a ^= h(d); break; // A^=*D
      case 199: a ^= header[pc++]; break; // A^= N
      case 200: a <<= (a&31); break; // A<<=A
      case 201: a <<= (b&31); break; // A<<=B
      case 202: a <<= (c&31); break; // A<<=C
      case 203: a <<= (d&31); break; // A<<=D
      case 204: a <<= (m(b)&31); break; // A<<=*B
      case 205: a <<= (m(c)&31); break; // A<<=*C
      case 206: a <<= (h(d)&31); break; // A<<=*D
      case 207: a <<= (header[pc++]&31); break; // A<<= N
      case 208: a >>= (a&31); break; // A>>=A
      case 209: a >>= (b&31); break; // A>>=B
      case 210: a >>= (c&31); break; // A>>=C
      case 211: a >>= (d&31); break; // A>>=D
      case 212: a >>= (m(b)&31); break; // A>>=*B
      case 213: a >>= (m(c)&31); break; // A>>=*C
      case 214: a >>= (h(d)&31); break; // A>>=*D
      case 215: a >>= (header[pc++]&31); break; // A>>= N
      case 216: f = 1; break; // A==A
      case 217: f = (a == b); break; // A==B
      case 218: f = (a == c); break; // A==C
      case 219: f = (a == d); break; // A==D
      case 220: f = (a == U32(m(b))); break; // A==*B
      case 221: f = (a == U32(m(c))); break; // A==*C
      case 222: f = (a == h(d)); break; // A==*D
      case 223: f = (a == U32(header[pc++])); break; // A== N
      case 224: f = 0; break; // A<A
      case 225: f = (a < b); break; // A<B
      case 226: f = (a < c); break; // A<C
      case 227: f = (a < d); break; // A<D
      case 228: f = (a < U32(m(b))); break; // A<*B
      case 229: f = (a < U32(m(c))); break; // A<*C
      case 230: f = (a < h(d)); break; // A<*D
      case 231: f = (a < U32(header[pc++])); break; // A< N
      case 232: f = 0; break; // A>A
      case 233: f = (a > b); break; // A>B
      case 234: f = (a > c); break; // A>C
      case 235: f = (a > d); break; // A>D
      case 236: f = (a > U32(m(b))); break; // A>*B
      case 237: f = (a > U32(m(c))); break; // A>*C
      case 238: f = (a > h(d)); break; // A>*D
      case 239: f = (a > U32(header[pc++])); break; // A> N
      case 255: // LJ
        pc=hbegin+header[pc]+256*header[pc+1];
        if (pc>=hend) fault();
        break;
      default: fault();
    }
    if constexpr (mode==RunMode::singleStep) return 1;
  }
}

// Print illegal instruction error message and exit
void ZPAQL::err() {
  error("ZPAQL execution error");
}

}  // namespace libzpaq
