// What X51/Library/TimeZone.c needs, on the Mac.
#include <stdint.h>
#include <time.h>
#include "X51Errors.h"
#define X51_TIME_ZONE_FILE "/nowhere"
#define mktime timegm
