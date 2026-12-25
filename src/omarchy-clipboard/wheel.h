// SPDX-License-Identifier: MIT
#ifndef DESKSKIM_WHEEL_H
#define DESKSKIM_WHEEL_H

enum { wheel_delta = 120 };

/* Initialize each axis's remainder to zero. */
static inline int wheel_steps(int *remainder, int delta)
{
	if ((delta < 0 && *remainder > 0) || (delta > 0 && *remainder < 0))
		*remainder = 0;

	/* Split delta before adding so even INT_MIN and INT_MAX are safe. */
	const int partial = *remainder + delta % wheel_delta;
	*remainder = partial % wheel_delta;
	return delta / wheel_delta + partial / wheel_delta;
}

#endif
