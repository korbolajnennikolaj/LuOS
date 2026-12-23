#include <math.h>

double remainder(double x, double y)
{
	int q;
	return remquo(x, y, &q);
}

extern __typeof(remainder) drem __attribute__((weak,alias("remainder")));
