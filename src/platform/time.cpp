// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "platform/time.h"
#include <chrono>

namespace zpaq {

int64_t global_start=0;  // set to mtime() at start of main()

// Return relative time in milliseconds
int64_t mtime() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// Convert 64 bit decimal YYYYMMDDHHMMSS to "YYYY-MM-DD HH:MM:SS"
// where -1 = unknown date, 0 = deleted.
string dateToString(int64_t date) {
  if (date<=0) return "                   ";
  string s="0000-00-00 00:00:00";
  static const int t[]={18,17,15,14,12,11,9,8,6,5,3,2,1,0};
  for (int i=0; i<14; ++i) s[t[i]]+=int(date%10), date/=10;
  return s;
}

// UTC calendar arithmetic is independent of the host timezone and time_t width.
static std::chrono::year_month_day calendarDay(int64_t date) {
  using namespace std::chrono;
  return year{int(date/10000000000LL)} / month{unsigned(date/100000000%100)}
         / day{unsigned(date/1000000%100)};
}

bool validDate(int64_t date) {
  return date>=19000101000000LL && date<=29991231235959LL &&
         calendarDay(date).ok() && date/10000%100<24 &&
         date/100%100<60 && date%100<60;
}

int64_t decimal_time(int64_t secondsSinceEpoch) {
  using namespace std::chrono;
  const sys_seconds t{seconds{secondsSinceEpoch}};
  const auto midnight=floor<days>(t);
  const year_month_day date{midnight};
  const hh_mm_ss clock{t-midnight};
  return int(date.year())*10000000000LL+unsigned(date.month())*100000000LL
      +unsigned(date.day())*1000000LL+clock.hours().count()*10000
      +clock.minutes().count()*100+clock.seconds().count();
}

int64_t unix_time(int64_t date) {
  using namespace std::chrono;
  if (date<=0) return -1;
  const auto t=sys_days{calendarDay(date)}+hours{date/10000%100}
      +minutes{date/100%100}+seconds{date%100};
  return t.time_since_epoch().count();
}

}  // namespace zpaq
