// Dates: seconds since the start of 1970 to a day on the calendar and back.
#include <stdio.h>
#include <string.h>
#include <time.h>

static const char *const monthNames[] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
static const char *const dayNames[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };

// Days from 1970-01-01 to a date, with years counted from March so leap days come last.
static long daysFromDate(int year, int month, int day) {
    year -= month <= 2;
    long era = (year >= 0 ? year : year - 399) / 400;
    long yearOfEra = year - era * 400, dayOfYear = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    return era * 146097 + yearOfEra * 365 + yearOfEra / 4 - yearOfEra / 100 + dayOfYear - 719468;
}

struct tm *gmtime(const time_t *moment) {
    static struct tm result;
    unsigned long seconds = (unsigned long)*moment;
    long days = (long)(seconds / 86400) + 719468;
    result.tm_sec = (int)(seconds % 60); result.tm_min = (int)(seconds / 60 % 60); result.tm_hour = (int)(seconds / 3600 % 24);
    result.tm_wday = (int)((seconds / 86400 + 4) % 7);
    long era = days / 146097, dayOfEra = days % 146097;
    long yearOfEra = (dayOfEra - dayOfEra / 1460 + dayOfEra / 36524 - dayOfEra / 146096) / 365;
    long dayOfYear = dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100);
    int shiftedMonth = (int)((5 * dayOfYear + 2) / 153);
    result.tm_mday = (int)(dayOfYear - (153 * shiftedMonth + 2) / 5 + 1);
    int month = shiftedMonth < 10 ? shiftedMonth + 3 : shiftedMonth - 9, year = (int)(yearOfEra + era * 400) + (month <= 2);
    result.tm_mon = month - 1;
    result.tm_year = year - 1900;
    result.tm_yday = (int)(daysFromDate(year, month, result.tm_mday) - daysFromDate(year, 1, 1));
    return &result;
}
struct tm *localtime(const time_t *moment) { return gmtime(moment); }
time_t mktime(struct tm *moment) {
    return daysFromDate(moment->tm_year + 1900, moment->tm_mon + 1, moment->tm_mday) * 86400 + moment->tm_hour * 3600 + moment->tm_min * 60 + moment->tm_sec;
}

size_t strftime(char *text, size_t capacity, const char *format, const struct tm *moment) {
    size_t length = 0;
    int hour = moment->tm_hour % 12 ? moment->tm_hour % 12 : 12;
    for (; *format; format++) {
        char piece[64];
        if (*format != '%') { piece[0] = *format; piece[1] = 0; }
        else switch (*++format) {
        case 'Y': snprintf(piece, sizeof piece, "%d", moment->tm_year + 1900); break;
        case 'm': snprintf(piece, sizeof piece, "%02d", moment->tm_mon + 1); break;
        case 'd': snprintf(piece, sizeof piece, "%02d", moment->tm_mday); break;
        case 'e': snprintf(piece, sizeof piece, "%2d", moment->tm_mday); break;
        case 'H': snprintf(piece, sizeof piece, "%02d", moment->tm_hour); break;
        case 'I': snprintf(piece, sizeof piece, "%d", hour); break;
        case 'M': snprintf(piece, sizeof piece, "%02d", moment->tm_min); break;
        case 'S': snprintf(piece, sizeof piece, "%02d", moment->tm_sec); break;
        case 'p': strcpy(piece, moment->tm_hour < 12 ? "AM" : "PM"); break;
        case 'B': strcpy(piece, monthNames[moment->tm_mon]); break;
        case 'b': snprintf(piece, sizeof piece, "%.3s", monthNames[moment->tm_mon]); break;
        case 'A': strcpy(piece, dayNames[moment->tm_wday]); break;
        case 'a': snprintf(piece, sizeof piece, "%.3s", dayNames[moment->tm_wday]); break;
        case 'j': snprintf(piece, sizeof piece, "%03d", moment->tm_yday + 1); break;
        case 'F': strftime(piece, sizeof piece, "%Y-%m-%d", moment); break;
        case 'T': strftime(piece, sizeof piece, "%H:%M:%S", moment); break;
        case 'n': strcpy(piece, "\n"); break;
        default: piece[0] = *format; piece[1] = 0; if (!*format) format--;
        }
        size_t pieceLength = strlen(piece);
        if (length + pieceLength >= capacity) return 0;
        memcpy(text + length, piece, pieceLength);
        length += pieceLength;
    }
    if (capacity) text[length] = 0;
    return length;
}
