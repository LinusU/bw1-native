/* MSVC-compatible <stdio.h>: the system header, but with a sprintf that rounds like MSVC's, and a scanf that
 * knows how wide Win32's long is. */
#ifndef BW1_COMPAT_STDIO_H
#define BW1_COMPAT_STDIO_H

#include_next <stdio.h>
#include "bw1_crt.h"

#undef sprintf
#undef vsprintf
#define sprintf bw1_sprintf
#define vsprintf bw1_vsprintf

#ifdef __cplusplus
extern "C++"
{
/* Where scanf stores a value. Win32's long is as wide as int, so %d and %ld both fill it: here, they would leave half
 * of it as it was, or write past an int. */
struct bw1_scan_target
{
	enum Type
	{
		OTHER,
		LONG,
		UNSIGNED_LONG,
	};

	bw1_scan_target(long* place): place(place), type(LONG) {}
	bw1_scan_target(unsigned long* place): place(place), type(UNSIGNED_LONG) {}
	template<typename T>
	bw1_scan_target(T* place): place(place), type(OTHER) {}

	void* place;
	Type  type;
};

int bw1_scan(FILE* file, const char* text, const char* format, const bw1_scan_target* targets, int count);

template<typename... T>
int bw1_fscanf(FILE* file, const char* format, T*... places)
{
	const bw1_scan_target targets[] = {places..., (char*)NULL};
	return bw1_scan(file, NULL, format, targets, sizeof...(T));
}

template<typename... T>
int bw1_sscanf(const char* text, const char* format, T*... places)
{
	const bw1_scan_target targets[] = {places..., (char*)NULL};
	return bw1_scan(NULL, text, format, targets, sizeof...(T));
}
}

#undef fscanf
#undef sscanf
#define fscanf bw1_fscanf
#define sscanf bw1_sscanf
#endif

#endif /* BW1_COMPAT_STDIO_H */
