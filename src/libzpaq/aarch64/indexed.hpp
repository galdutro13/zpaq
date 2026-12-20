// Internal fast paths for complete indexed CLI blocks. Public streaming
// clients, custom Writers and users of the incremental API do not enter here.
#pragma once
#include "libzpaq.h"
#include "indexed_bwt.hpp"
#include "indexed_lz.hpp"
#include "lazy_program.hpp"
#include "modeled.hpp"
#include "stored.hpp"
#include <algorithm>
#include <cstdio>
#include <memory>
#include <new>

namespace libzpaq {
struct IndexedBlock {
  static_assert(ZPAQL::outputChunk == indexed::slice);

  static bool lazy(Decompresser& d, size_t extent, size_t size, size_t minimum, StringBuffer& out) {
    // The normal parser has already selected the first unmodeled
    // segment. Only the exact single-frame PCOMP prefix is eligible.
    using Frame = a64::StoredBlock;
    static constexpr U8 hcomp[] = {18, 104, 135, 255, 88, 114, 56, 0};
    if (d.z.header[2] != 9 || d.z.header[3] != 16 ||
        d.z.hend - d.z.hbegin != int(sizeof(hcomp)) ||
        std::memcmp(&d.z.header[d.z.hbegin], hcomp, sizeof(hcomp))) return false;
    const unsigned pm = d.z.header[5];
    if (extent < 512 || extent > indexed::limit || pm < 20 || pm > 24 ||
        size > (size_t(1) << pm) || d.z.header[4]) return false;
    const size_t have = std::min(extent, size_t(d.buffered()));
    if (have < 7) return false;
    const auto* p = reinterpret_cast<const U8*>(&d.dec.buf[d.dec.rpos]);
    const size_t program = p[5] + 256u * p[6];
    if (p[4] != 1 || program > have - 7 || Frame::length(p) < 3 + program ||
        !a64::isLazy2({p + 7, program})) return false;
    std::unique_ptr<U8[]> flat(new (std::nothrow) U8[extent + 8]);
    if (!flat) return false;
    if (have < extent) {
      // Compact the wire image in place. The initial refill stays
      // intact until the last length and the output are validated.
      std::memcpy(flat.get(), p, have);
      const int rest = int(extent - have);
      if (d.dec.in->read(reinterpret_cast<char*>(flat.get() + have), rest) != rest)
        return false;
      p = flat.get();
    }
    size_t skip = 3 + program, bytes = 0, i = 0;
    for (;;) {
      if (extent - i < 4) return false;
      const size_t n = Frame::length(p + i);
      i += 4;
      if (!n) break;
      if (n > extent - i || n < skip) return false;
      std::memmove(flat.get() + bytes, p + i + skip, n - skip);
      bytes += n - skip;
      i += n;
      skip = 0;
    }
    if (extent - i != 22 || p[i] != 253 || p[extent - 1] != 255) return false;
    std::memset(flat.get() + bytes, 0, 8);
    out.write(nullptr, int(size));
    size_t visible = indexed::expand({flat.get(), bytes + 8}, {out.data(), size}, minimum);
    out.resize(visible);
#ifdef ZPAQ_A64_TRACE
    if (visible) std::fprintf(stderr, "@@indexed %zu %zu %zu\n", bytes, size, visible);
#endif
    return visible != 0;
  }

  // Called after the first ordinary slice. All symbols are still
  // decoded by the normal arithmetic codec. Specialize only the final
  // EOS of the known BWT, after proving its window cannot wrap.
  static bool bwt(Decompresser& d, size_t size, StringBuffer& out) {
    auto& z = d.pp.z;
    if (d.pp.getState() != 5 || z.b != indexed::slice || z.bufptr ||
        size + 5 > z.m.size() || size + 257 > z.h.size() ||
        ModeledSink::select(z) != ModeledSink::inverse) return false;
    if (!d.decompress(int(size + 5 - indexed::slice))) return true;
    const int c = d.dec.decompress();
    if (c != -1) {
      d.pp.write(c);
      return false;
    }
    // The matching program only wrote M before EOS, so H is pristine.
    out.write(nullptr, int(size));
    if (!indexed::inverse({&z.m[0], size + 5}, {&z.h[0], size + 1}, {out.data(), size})) {
      out.resize(0);
      std::memset(&z.h[0], 0, (size + 1) * sizeof(U32));
      d.pp.write(-1);
    }
#ifdef ZPAQ_A64_TRACE
    else std::fprintf(stderr, "@@indexed-bwt %zu\n", size);
#endif
    d.state = Decompresser::SEGEND;
    return true;
  }

  // The caller discards the decoder as soon as minimum bytes have
  // been delivered. Never alter an externally resumable segment.
  template<class Seekable>
  static void extract(Decompresser& d, Seekable& source, size_t extent, size_t size,
                      size_t minimum, StringBuffer& out) {
    if (d.decode_state == Decompresser::FIRSTSEG && !out.size() && minimum &&
        minimum <= size && size <= indexed::limit && d.pp.z.output == &out &&
        !d.pp.z.sha1 && d.dec.in == &source) {
      if (!d.z.header[6]) {
#ifndef ZPAQ_A64_NO_INDEXED_LZ
        // The CLI already seeks to every indexed block. Leave the
        // decoder and its refill untouched on a miss and restore only
        // the underlying archive if we read past that refill.
        const auto position = source.tell();
        if (lazy(d, extent, size, minimum, out)) return;
        if (source.tell() != position) source.seek(position, SEEK_SET);
#endif
      }
#if defined(ZPAQ_JIT_A64) && !defined(ZPAQ_A64_NO_INDEXED_BWT)
      else if (size >= indexed::slice && d.z.header[4] >= 20 &&
               d.z.header[4] <= 24 && d.z.header[4] == d.z.header[5]) {
        if (!d.decompress(indexed::slice) || bwt(d, size, out)) return;
      }
#endif
    }
    while (out.size() < minimum && d.decompress(indexed::slice)) {}
  }
};
}  // namespace libzpaq
