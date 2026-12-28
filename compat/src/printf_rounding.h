// How MSVC's printf rounds.
#pragma once

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>

namespace bw1
{
// MSVC takes the first 17 digits of a number and rounds up from a five, while libc rounds a number that lies
// exactly between two to the even one. Returns a number that libc prints like MSVC does the given one, with so
// many decimals.
inline double RoundedLikeMsvc(double value, int decimals)
{
	const int digits = 17;
	if (!isfinite(value))
		return value;
	char text[32];
	snprintf(text, sizeof(text), "%.*e", digits - 1, fabs(value));
	std::string number = text;
	const int kept = atoi(number.c_str() + number.find('e') + 1) + 1 + decimals;
	if (kept < 0 || kept >= digits)
		return value;
	number.erase(1, 1);
	number.resize(digits);
	const bool between = number[kept] == '5' && number.find_first_not_of('0', kept + 1) == std::string::npos;
	return between ? value * (1 + 4 * DBL_EPSILON) : value;
}
} // namespace bw1
