// DirectX setup helper. The game refuses to start below DirectX 7 (Black/PCMain.cpp,
// DIRECTX_VERSION_REQUIRED 0x00040007), so this reports the DirectX 7.0a runtime the port provides.
#include <dsetup.h>

BW1_EXTERN_C_BEGIN

BOOL DirectXSetupGetVersion(DWORD* version, DWORD* revision)
{
	if (version == NULL || revision == NULL)
		return FALSE;
	*version = 0x00040007;
	*revision = 0x00000700;
	return TRUE;
}

BW1_EXTERN_C_END
