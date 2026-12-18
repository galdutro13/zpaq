// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "platform/system.h"

namespace zpaq {

#ifndef unix
string wtou(const wchar_t* s);
std::wstring utow(const char* s, char slash='\\');
#endif
void printUTF8(const char* s, FILE* f=stdout);

}  // namespace zpaq
