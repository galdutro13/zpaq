// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "libzpaq.h"

namespace libzpaq {

// Both the decoder and the compressor's verifier load a PCOMP program
// with an empty COMP section and the memory sizes supplied by HCOMP.
inline void preparePostprocessor(ZPAQL& z, int size, int ph, int pm) {
  z.header.resize(size+300);
  z.cend=8;
  z.hbegin=z.hend=z.cend+128;
  z.header[4]=ph;
  z.header[5]=pm;
  const int headerSize=z.cend-2+size;
  z.header[0]=headerSize&255;
  z.header[1]=headerSize>>8;
}

}  // namespace libzpaq
