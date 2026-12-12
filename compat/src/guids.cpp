// Storage for every GUID the compat headers declare with DEFINE_GUID. INITGUID must be defined
// before the first header that uses DEFINE_GUID, and only this translation unit defines it, so
// every other unit sees the extern declarations and links against the one definition here.
//
// The values come from the headers. They were checked against the game's own binaries (runblack.exe
// and LHaudiodllR.dll store each CLSID/IID/GUID the game uses), which is the strongest source
// available here. The DS3DALG_* values are not used by the game, so they were checked against Wine's
// dsound.h and MinGW-w64's dsound.h instead; both agree, and the header's old values were corrected.
// IID_IDirect3DRGBDevice is in neither the game binaries nor the Wine dsound header and is unverified.
#define INITGUID
#include <objbase.h>

#include <d3d.h>
#include <ddraw.h>
#include <dinput.h>
#include <dmksctrl.h>
#include <dmusici.h>
#include <dsound.h>
