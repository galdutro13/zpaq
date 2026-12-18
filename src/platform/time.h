// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "platform/system.h"

namespace zpaq {

extern int64_t global_start;
int64_t mtime();
string dateToString(int64_t date);
int64_t decimal_time(time_t tt);
time_t unix_time(int64_t date);

}  // namespace zpaq
