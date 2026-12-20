// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include <string>

namespace zpaq {

// Windows paths use 16-bit wchar_t. Use the same code units for contract
// tests on platforms where wchar_t has a different representation.
#ifdef _WIN32
using Utf16Char = wchar_t;
#else
using Utf16Char = char16_t;
#endif
static_assert(sizeof(Utf16Char)==2 && Utf16Char(-1)==65535);

// Convert a native path to the archive's UTF-8 representation.
inline std::string wtou(const Utf16Char* s, bool combinePairs=true) {
  std::string r;
  if (!s) return r;
  for (; *s; ++s) {
    unsigned c=*s;
    if (c=='\\') r+='/';
    else if (c<128) r+=char(c);
    else if (c<2048) {
      r+=char(0xc0 | (c>>6));
      r+=char(0x80 | (c&63));
    }
    else {
      if (combinePairs && c>=0xd800 && c<=0xdbff && s[1]>=0xdc00 && s[1]<=0xdfff) {
        c=0x10000+((c-0xd800)<<10)+(*++s-0xdc00);
        r+=char(0xf0 | (c>>18));
        r+=char(0x80 | ((c>>12)&63));
      }
      else r+=char(0xe0 | (c>>12));
      r+=char(0x80 | ((c>>6)&63));
      r+=char(0x80 | (c&63));
    }
  }
  return r;
}

// Keep accepting the separate three-byte surrogate encodings written by
// older Windows versions. Only paths, not console output, need backslashes.
inline std::basic_string<Utf16Char> utow(const char* ss, char slash='\\') {
  std::basic_string<Utf16Char> r;
  if (!ss) return r;
  auto continuation=[](unsigned char c) { return (c&0xc0)==0x80; };
  for (auto s=reinterpret_cast<const unsigned char*>(ss); *s; ++s) {
    if (*s=='/') r+=slash;
    else if (*s<128) r+=*s;
    else if (*s>=0xc0 && *s<0xe0 && continuation(s[1])) {
      r+=Utf16Char(((*s&31)<<6) | (s[1]&63));
      ++s;
    }
    else if (*s>=0xe0 && *s<0xf0 && continuation(s[1]) && continuation(s[2])) {
      r+=Utf16Char(((*s&15)<<12) | ((s[1]&63)<<6) | (s[2]&63));
      s+=2;
    }
    else if (*s>=0xf0 && *s<=0xf4 && continuation(s[1])
             && continuation(s[2]) && continuation(s[3])) {
      const unsigned c=((*s&7)<<18) | ((s[1]&63)<<12) | ((s[2]&63)<<6) | (s[3]&63);
      if (c>=0x10000 && c<=0x10ffff) {
        r+=Utf16Char(0xd800+((c-0x10000)>>10));
        r+=Utf16Char(0xdc00+(c&1023));
      }
      s+=3;
    }
  }
  return r;
}

// The original Windows CLI encoded each UTF-16 unit independently, including
// in non-path arguments. Preserve those exact bytes for existing passwords.
inline std::string windowsPasswordBytes(const char* text) {
  return wtou(utow(text).c_str(), false);
}

// Old Windows paths must match current CLI filters and updates. Rewrite
// only complete pairs, leaving unrelated bytes and separators untouched.
inline void normalizeWindowsName(std::string& name) {
  std::string normalized;
  std::size_t pos=0, start=0;
  while ((pos=name.find('\xed', pos))!=std::string::npos && name.size()-pos>=6) {
    const auto* p=reinterpret_cast<const unsigned char*>(name.data()+pos);
    if ((p[1]&0xf0)==0xa0 && (p[2]&0xc0)==0x80 && p[3]==0xed
        && (p[4]&0xf0)==0xb0 && (p[5]&0xc0)==0x80) {
      const Utf16Char pair[]={Utf16Char(0xd800 | ((p[1]&15)<<6) | (p[2]&63)),
                              Utf16Char(0xdc00 | ((p[4]&15)<<6) | (p[5]&63)), 0};
      normalized.append(name, start, pos-start);
      normalized+=wtou(pair);
      pos+=6;
      start=pos;
    }
    else ++pos;
  }
  if (start) {
    normalized.append(name, start);
    name.swap(normalized);
  }
}

}  // namespace zpaq
