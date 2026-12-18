/* Minimal, source-compatible subset of the Win32 API for the native build.
 *
 * Types keep their Win32 widths (DWORD and LONG are 32-bit) because game data structures and
 * file formats depend on them; handles and pointer-sized types are native 64-bit.
 * Functions are declared here and implemented on SDL3 in compat/src. Anything declared but not
 * implemented resolves to a generated trap stub that aborts with a diagnostic. */
#ifndef BW1_COMPAT_WINDOWS_H
#define BW1_COMPAT_WINDOWS_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <stdarg.h>
#include <wchar.h>

#include "bw1_compat_base.h"

#include "winerror.h"
#include "winbase_compat.h"
#include "winuser_compat.h"
#include "wingdi_compat.h"
#include "objbase.h"
#include "mmsystem.h"
#include "commdlg.h"
#include "shellapi.h"

#ifndef INADDR_ANY
#define INADDR_ANY ((unsigned long)0x00000000)
#endif

#endif /* BW1_COMPAT_WINDOWS_H */
