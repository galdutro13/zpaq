// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "libzpaq.h"
#include "common/byte_order.h"

namespace libzpaq {

// Read 16 bit little-endian number
int toU16(const char* p) {
  return zpaq_detail::loadWord<U16, std::endian::little>(p);
}

// Default read() and write()
int Reader::read(char* buf, int n) {
  int i=0, c;
  while (i<n && (c=get())>=0)
    buf[i++]=c;
  return i;
}

void Writer::write(const char* buf, int n) {
  for (int i=0; i<n; ++i)
    put(U8(buf[i]));
}

}  // namespace libzpaq
