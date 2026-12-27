// The functions whose x87 sequences do arithmetic between their transcendental instructions. That
// arithmetic follows the precision in the control word, which Direct3D leaves at 24 bits, so their
// results differ from the C library's by more than the last bit of a double. The compile step in
// tools/x87_single.py calls these from the game's code; fsin, fcos, fptan, fpatan and fyl2x alone
// are not affected.

#include <math.h>

namespace
{

float Single(double value)
{
	return static_cast<float>(value);
}

// 2 to the power of an exponent, by frndint, f2xm1 and fscale.
double PowerOfTwo(double exponent)
{
	const double whole = rint(exponent);
	const float  fraction = Single(exponent - whole);
	return scalbn(static_cast<double>(Single(exp2(static_cast<double>(fraction)))), static_cast<int>(whole));
}

// The sine (cosine) that belongs to a cosine (sine).
double OtherSide(double value)
{
	return Single(sqrt(static_cast<double>(Single(static_cast<double>(Single(1.0 + value)) * Single(1.0 - value)))));
}

} // namespace

extern "C" double bw1_single_exp(double value)
{
	const double exponent = Single(value * M_LOG2E);
	return fabs(exponent) < 1000.0 ? PowerOfTwo(exponent) : exp(value);
}

extern "C" double bw1_single_pow(double base, double exponent)
{
	const double result = pow(base, exponent);
	if (base == 0.0 || !isnormal(result))
	{
		return result;
	}
	return copysign(PowerOfTwo(exponent * log2(fabs(base))), result);
}

extern "C" double bw1_single_acos(double value)
{
	return fabs(value) < 1.0 ? atan2(OtherSide(value), value) : acos(value);
}

extern "C" double bw1_single_asin(double value)
{
	return fabs(value) < 1.0 ? atan2(value, OtherSide(value)) : asin(value);
}

// What a function of the game returned with more bits than its type has (tools/x87_single.py).
// Not a thread_local, whose symbol the compiler keeps to this file.
extern "C" __thread double bw1_x87_result;
__thread double bw1_x87_result = 0.0;
