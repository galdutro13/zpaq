// Integer A64 instructions used by the ZPAQL backend. No VM semantics here.
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace libzpaq::a64 {
using Word = std::uint32_t;
using Byte = unsigned char;
using Words = std::vector<Word>;
static_assert(sizeof(Word) == 4 && std::endian::native == std::endian::little);

enum class Rejection { operand, alignment, capacity, branch, label, unsupported, program };

constexpr void check(bool ok, Rejection why = Rejection::operand) {
  if (!ok) throw why;
}

// The expression is checked before it can affect any neighboring opcode bits.
// Values start at 1 for the imms field of a low-order UBFM mask.
template <Word Low, Word High, unsigned Shift>
constexpr Word field(std::uint64_t value) {
  static_assert(Low <= High && Shift < 32 && (High - Low) <= (~Word(0) >> Shift));
  check(value >= Low && value <= High);
  return Word(value - Low) << Shift;
}

template <unsigned Bits>
class Immediate {
  static_assert(Bits >= 1 && Bits <= 32);
  const Word value;

 public:
  explicit constexpr Immediate(std::uint64_t v) : value(Word(v)) {
    check(v < (std::uint64_t(1) << Bits));
  }
  constexpr Word get() const { return value; }
};
using Imm5 = Immediate<5>;
using Imm12 = Immediate<12>;
using Imm16 = Immediate<16>;

// x18 is reserved on this platform. Never infer SP or ZR from a register number.
template <unsigned Bits>
class Register {
  static_assert(Bits == 32 || Bits == 64);
  Word number;
  struct Zero {};
  explicit constexpr Register(Zero) : number(31) {}

 public:
  explicit constexpr Register(std::uint64_t n) : number(Word(n)) { check(n <= 30 && n != 18); }
  static constexpr Register zero()
    requires(Bits == 32)
  {
    return Register(Zero{});
  }
  constexpr Word id() const { return number; }
  friend constexpr bool operator==(Register, Register) = default;
};
using WReg = Register<32>;
using XReg = Register<64>;
inline constexpr WReg wzr = WReg::zero();

struct Address {
  XReg base;
  std::int64_t bytes;
  template <unsigned Scale>
  constexpr Word scaled() const {
    check(bytes % Scale == 0, Rejection::alignment);
    return field<0, 4095, 10>(bytes / Scale) | base.id() << 5;
  }
  constexpr Word pair() const {
    check(bytes % 4 == 0, Rejection::alignment);
    check(bytes >= -256 && bytes <= 252);
    return ((Word(bytes / 4) & 127) << 15) | base.id() << 5;
  }
};

struct Indexed {
  XReg base;
  WReg index;  // UXTW, scaled by the element size
  constexpr Word encode() const { return index.id() << 16 | base.id() << 5; }
};

enum class Cond : Word { eq = 0, ne = 1, hs = 2, lo = 3, hi = 8, ls = 9 };
constexpr Word condition(Cond c) {
  check(Word(c) <= 3 || c == Cond::hi || c == Cond::ls);
  return Word(c);
}
constexpr Cond inverse(Cond c) {
  return Cond(condition(c) ^ 1);
}

template <unsigned Bits>
constexpr Word branchField(std::int64_t byteDelta) {
  static_assert(Bits == 19 || Bits == 26);
  check(byteDelta % 4 == 0, Rejection::alignment);
  constexpr std::int64_t limit = std::int64_t(1) << (Bits + 1);
  check(byteDelta >= -limit && byteDelta < limit, Rejection::branch);
  return (Word(byteDelta / 4) & ((1u << Bits) - 1)) << (Bits == 19 ? 5 : 0);
}

class Assembler {
 public:
  class Label {
    friend class Assembler;
    const Assembler* owner;
    Word id;
    Label(const Assembler* o, size_t i) : owner(o), id(Word(i)) {}
  };

 private:
  enum class Fix { b26, b19, index16 };
  struct Fixup {
    Word at, id;
    Fix kind;
  };
  static constexpr Word missing = std::numeric_limits<Word>::max();
  const size_t capacity;
  Words words;
  std::vector<Word> labels;
  std::vector<Fixup> fixups;
  bool sealed = false;

  static constexpr Word rr(Word base, WReg dst, WReg lhs, WReg rhs) {
    return base | rhs.id() << 16 | lhs.id() << 5 | dst.id();
  }
  static constexpr Word immediate(Word base, WReg dst, WReg src, Imm12 value) {
    check(src != wzr);  // Rn==31 means SP with this encoding.
    return base | value.get() << 10 | src.id() << 5 | dst.id();
  }
  void reference(Label label, Fix kind, Word opcode) {
    check(label.owner == this && label.id < labels.size(), Rejection::label);
    check(!sealed && size() < capacity, Rejection::capacity);
    fixups.push_back({Word(size()), label.id, kind});
    emit(opcode);
  }

 protected:
  // Only known instruction encodings and build-time assembled fragments use this.
  void emit(Word instruction) {
    check(!sealed && size() < capacity, Rejection::capacity);
    words.push_back(instruction);
  }
  void append(const Words& body) {
    check(!sealed && body.size() <= capacity - size(), Rejection::capacity);
    words.insert(words.end(), body.begin(), body.end());
  }

 public:
  explicit Assembler(size_t limit = 65536) : capacity(limit) {
    check(limit > 0 && limit <= 1u << 24, Rejection::capacity);
  }
  Assembler(const Assembler&) = delete;
  Assembler& operator=(const Assembler&) = delete;
  size_t size() const { return words.size(); }
  size_t scratchBytes() const {
    return words.capacity() * sizeof(Word) + labels.capacity() * sizeof(Word) +
           fixups.capacity() * sizeof(Fixup);
  }
  size_t branches() const { return fixups.size(); }
  void reserve(size_t count, size_t targets = 0, size_t branches = 0) {
    check(!sealed && count <= capacity && targets <= capacity && branches <= capacity,
          Rejection::capacity);
    words.reserve(count);
    labels.reserve(targets);
    fixups.reserve(branches);
  }

  Label label() {
    check(!sealed && labels.size() < capacity, Rejection::capacity);
    labels.push_back(missing);
    return Label(this, labels.size() - 1);
  }
  void bind(Label l) {
    check(!sealed && l.owner == this && l.id < labels.size() && labels[l.id] == missing,
          Rejection::label);
    labels[l.id] = Word(size());
  }
  Words finish() {
    check(!sealed && !words.empty(), Rejection::capacity);
    sealed = true;
    for (const auto& f : fixups) {
      const auto target = labels[f.id];
      check(target < size() && f.at < size(), Rejection::label);
      auto delta = (std::int64_t(target) - std::int64_t(f.at)) * 4;
      switch (f.kind) {
        case Fix::b26:
          words[f.at] |= branchField<26>(delta);
          break;
        case Fix::b19:
          words[f.at] |= branchField<19>(delta);
          break;
        case Fix::index16:
          words[f.at] |= field<0, 65535, 5>(target);
          break;
      }
    }
    return std::move(words);
  }
  void b(Label l) { reference(l, Fix::b26, 0x14000000); }
  void b(Cond c, Label l) { reference(l, Fix::b19, 0x54000000 | condition(c)); }
  void cbz(WReg r, Label l) { reference(l, Fix::b19, 0x34000000 | r.id()); }
  void cbnz(WReg r, Label l) { reference(l, Fix::b19, 0x35000000 | r.id()); }
  void wordIndex(WReg r, Label l) { reference(l, Fix::index16, 0x52800000 | r.id()); }
  void ret() { emit(0xd65f03c0); }
  void stackPointer(XReg d) { emit(0x910003e0 | d.id()); }
  void mov(WReg d, WReg n) { emit(rr(0x2a000000, d, wzr, n)); }
  void movz(WReg d, Imm16 v) { emit(0x52800000 | v.get() << 5 | d.id()); }
  // Five 32-bit spill slots. The stack stays 16-byte aligned at all times.
  void openSpills() { emit(0xd10083ff); }
  void closeSpills() { emit(0x910083ff); }
  void storeSpill(WReg x, Word slot) { emit(0xb90003e0 | field<0, 4, 10>(slot) | x.id()); }
  void loadSpill(WReg x, Word slot) { emit(0xb94003e0 | field<0, 4, 10>(slot) | x.id()); }
  void movkHigh(WReg d, Imm16 v) { emit(0x72a00000 | v.get() << 5 | d.id()); }
  void add(WReg d, WReg n, Imm12 v) {
    check(d != wzr);
    emit(immediate(0x11000000, d, n, v));
  }
  void sub(WReg d, WReg n, Imm12 v) {
    check(d != wzr);
    emit(immediate(0x51000000, d, n, v));
  }
  void cmp(WReg n, Imm12 v) { emit(immediate(0x71000000, wzr, n, v)); }
  void cmp(WReg n, WReg m) { emit(rr(0x6b000000, wzr, n, m)); }
  void add(WReg d, WReg n, WReg m) { emit(rr(0x0b000000, d, n, m)); }
  void sub(WReg d, WReg n, WReg m) { emit(rr(0x4b000000, d, n, m)); }
  void mul(WReg d, WReg n, WReg m) { emit(rr(0x1b007c00, d, n, m)); }
  void udiv(WReg d, WReg n, WReg m) { emit(rr(0x1ac00800, d, n, m)); }
  void msub(WReg d, WReg n, WReg m, WReg a) { emit(rr(0x1b008000, d, n, m) | a.id() << 10); }
  void bitAnd(WReg d, WReg n, WReg m) { emit(rr(0x0a000000, d, n, m)); }
  void bic(WReg d, WReg n, WReg m) { emit(rr(0x0a200000, d, n, m)); }
  void orr(WReg d, WReg n, WReg m) { emit(rr(0x2a000000, d, n, m)); }
  void eor(WReg d, WReg n, WReg m) { emit(rr(0x4a000000, d, n, m)); }
  void mvn(WReg d, WReg n) { emit(rr(0x2a200000, d, wzr, n)); }
  void lsl(WReg d, WReg n, WReg m) { emit(rr(0x1ac02000, d, n, m)); }
  void lsr(WReg d, WReg n, WReg m) { emit(rr(0x1ac02400, d, n, m)); }
  void lsl(WReg d, WReg n, Imm5 k) {
    emit(0x53000000 | ((32 - k.get()) & 31) << 16 | (31 - k.get()) << 10 | n.id() << 5 | d.id());
  }
  void lsr(WReg d, WReg n, Imm5 k) { emit(0x53007c00 | k.get() << 16 | n.id() << 5 | d.id()); }
  void lowBits(WReg d, WReg n, unsigned width) {
    if (!width)
      mov(d, wzr);
    else
      emit(0x53000000 | field<1, 32, 10>(width) | n.id() << 5 | d.id());
  }
  void bfxil(WReg d, WReg n, unsigned width) {
    emit(0x33000000 | field<1, 32, 10>(width) | n.id() << 5 | d.id());
  }
  void csel(WReg d, WReg n, WReg m, Cond c) { emit(rr(0x1a800000, d, n, m) | condition(c) << 12); }
  void cset(WReg d, Cond c) { emit(rr(0x1a800400, d, wzr, wzr) | condition(inverse(c)) << 12); }
  void ldp(WReg d, WReg e, Address p) {
    check(d != e);
    emit(0x29400000 | p.pair() | e.id() << 10 | d.id());
  }
  void stp(WReg d, WReg e, Address p) { emit(0x29000000 | p.pair() | e.id() << 10 | d.id()); }
  void ldr(WReg d, Address p) { emit(0xb9400000 | p.scaled<4>() | d.id()); }
  void str(WReg d, Address p) { emit(0xb9000000 | p.scaled<4>() | d.id()); }
  void ldr(XReg d, Address p) { emit(0xf9400000 | p.scaled<8>() | d.id()); }
  void str(XReg d, Address p) { emit(0xf9000000 | p.scaled<8>() | d.id()); }
  void ldrb(WReg d, Indexed p) { emit(0x38604800 | p.encode() | d.id()); }
  void strb(WReg d, Indexed p) { emit(0x38204800 | p.encode() | d.id()); }
  void ldr(WReg d, Indexed p) { emit(0xb8605800 | p.encode() | d.id()); }
  void str(WReg d, Indexed p) { emit(0xb8205800 | p.encode() | d.id()); }
  void nextByte(WReg d, XReg base) {
    check(d.id() != base.id());
    emit(0x38401400 | base.id() << 5 | d.id());
  }
};
}  // namespace libzpaq::a64
