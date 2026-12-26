// Checks client/recording_limit.h. See tools/test-boxes.sh
#include "recording_limit.h"
#include <cstdio>

int main()
{
	int failures = 0, shown = 0, first = -1;
	const int64_t s = 1'000'000'000, end = 5'000 * s;
	if (recording_limit::seconds() != 30 * 60)
		++failures;
	// ten steps a second
	for (int64_t t = end - recording_limit::seconds() * s; t < end; t += s / 10)
		if (recording_limit::warn(t, end))
		{
			++shown;
			if (first < 0)
				first = (end - t) / s;
		}
	if (first != 60 or shown < 59 or shown > 61)
		++failures;
	printf("%d failures\n", failures);
	return failures != 0;
}
