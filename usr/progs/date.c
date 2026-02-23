#include "syscall.h"
#include "string.h"
#include "error.h"

#define STDOUT 1
#define STDERR 2

#define SECONDS_PER_MINUTE 60
#define SECONDS_PER_HOUR 3600
#define SECONDS_PER_DAY 86400
#define DAYS_PER_YEAR 365
#define DAYS_PER_LEAP_YEAR 366

// Days in each month (non-leap year)
static const int days_in_month[] = {
    31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
};

// Month names
static const char* month_names[] = {
    "Jan", "Feb", "Mar", "Apr", "May", "Jun",
    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
};

// Check if a year is a leap year
static int is_leap_year(int year) {
    if (year % 4 != 0) return 0;
    if (year % 100 != 0) return 1;
    if (year % 400 != 0) return 0;
    return 1;
}

// Convert nanoseconds since 1970-01-01 to human-readable date
static void format_date(unsigned long long nanoseconds, char* buf, size_t bufsz) {
    unsigned long long seconds = nanoseconds / 1000000000ULL;
    
    int year = 1970;
    unsigned long long days = seconds / SECONDS_PER_DAY;
    
    while (days > 0) {
        int year_days = is_leap_year(year) ? DAYS_PER_LEAP_YEAR : DAYS_PER_YEAR;
        if (days >= year_days) {
            days -= year_days;
            year++;
        } else {
            break;
        }
    }
    
    int month = 0;
    int day = 1;
    int is_leap = is_leap_year(year);
    
    while (month < 12 && days > 0) {
        int month_days = days_in_month[month];
        if (month == 1 && is_leap) {
            month_days = 29;
        }
        if (days < month_days) {
            day = (int)days + 1;
            break;
        }
        days -= month_days;
        month++;
    }
    
    unsigned long long seconds_in_day = seconds % SECONDS_PER_DAY;
    int hour = (int)(seconds_in_day / SECONDS_PER_HOUR);
    int minute = (int)((seconds_in_day % SECONDS_PER_HOUR) / SECONDS_PER_MINUTE);
    int second = (int)(seconds_in_day % SECONDS_PER_MINUTE);
    
    snprintf(buf, bufsz, "%02d %s %04d %02d:%02d:%02d\n",
             day, month_names[month], year, hour, minute, second);
}

void main(int argc, char* argv[]) {
    int fd = _open(-1, "dev/rtc0");
    if (fd < 0) {
        dprintf(STDERR, "date: cannot open rtc device\n");
        _exit();
    }
    unsigned long long time_ns;
    long n = _read(fd, &time_ns, sizeof(unsigned long long));
    _close(fd);
    
    if (n != sizeof(unsigned long long)) {
        dprintf(STDERR, "date: failed to read time\n");
        _exit();
    }
    
    char date_buf[64];
    format_date(time_ns, date_buf, sizeof(date_buf));
    _write(STDOUT, date_buf, strlen(date_buf));
}
