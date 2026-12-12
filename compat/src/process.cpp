// Process-wide state shared between the native entry point and the Win32 compat layer.
#include <string>

namespace bw1
{
std::string g_commandLine = "runblack.exe";
} // namespace bw1
