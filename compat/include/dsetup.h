/* DirectX setup helper (dsetup.h). Only the version query the game uses. */
#ifndef BW1_COMPAT_DSETUP_H
#define BW1_COMPAT_DSETUP_H

#include "windows.h"

#ifdef __cplusplus
extern "C" {
#endif

HRESULT DirectXSetupGetVersion(DWORD* version, DWORD* revision);

#ifdef __cplusplus
}
#endif

#endif /* BW1_COMPAT_DSETUP_H */
