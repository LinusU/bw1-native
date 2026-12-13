// Depth readback conversion for Z buffer locks. Compiled with -O2 even in Debug builds (see CMakeLists.txt).
#include "ddraw_impl.h"

namespace bw1::dd
{

void ConvertDepth(const float* src, uint8_t* dst, int pitch, int w, int h, uint32_t bytes, uint32_t max)
{
	for (int y = 0; y < h; y++)
	{
		const float* row = src ? src + (size_t)y * w : nullptr;
		uint8_t*     out = dst + (size_t)y * pitch;
		for (int x = 0; x < w; x++)
		{
			float    f = row ? row[x] : 1.0f;
			f = f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
			uint32_t v = (uint32_t)((double)f * max + 0.5);
			if (bytes == 2)
				reinterpret_cast<uint16_t*>(out)[x] = (uint16_t)v;
			else
				reinterpret_cast<uint32_t*>(out)[x] = v;
		}
	}
}

} // namespace bw1::dd
