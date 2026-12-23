/*
 * The clock of the Goldfish virtual platform, which Linux reads with
 * rtc-goldfish: the wall time of the host in nanoseconds, as two words. A read
 * of the low word latches the high word. Alarms and writes are ignored.
 */
#ifndef GOLDFISH_RTC_H
#define GOLDFISH_RTC_H

#include <stdint.h>
#include <time.h>

#define GOLDFISH_RTC_SIZE	0x20u
#define GOLDFISH_RTC_TIME_LOW	0x00u
#define GOLDFISH_RTC_TIME_HIGH	0x04u

static inline uint32_t goldfish_rtc_read(uint32_t offset)
{
	static uint32_t high;

	if (offset == GOLDFISH_RTC_TIME_LOW) {
		struct timespec now;
		uint64_t ns;

		clock_gettime(CLOCK_REALTIME, &now);
		ns = (uint64_t)now.tv_sec * 1000000000u + (uint64_t)now.tv_nsec;
		high = (uint32_t)(ns >> 32);
		return (uint32_t)ns;
	}
	return offset == GOLDFISH_RTC_TIME_HIGH ? high : 0;
}

#endif
