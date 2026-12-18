// Immersion Foundation Classes (IFC22.dll), the force feedback mouse library. There is no such device
// here: CImmMouse::Initialize fails as it does on a PC without the drivers, upon which
// GInterface::InitImmersionData deletes the mouse and the game runs without force feedback. Everything
// past that point needs an initialised mouse, so it is left to the trap stubs.
#include <windows.h>

#if __has_include(<IFC/IFC.h>)
#include <dinput.h>

// This unit holds the FEELIT GUIDs. dinput.h comes first, since guids.cpp holds its GUIDs.
#undef DEFINE_GUID
#define DEFINE_GUID(name, l, w1, w2, b1, b2, b3, b4, b5, b6, b7, b8) \
	BW1_EXTERN_C const GUID name = {l, w1, w2, {b1, b2, b3, b4, b5, b6, b7, b8}}
#include <IFC/IFC.h>

HRESULT CIFCErrors::m_Err;
unsigned long CIFCErrors::m_dwErrHandlingFlags;

CEffectList::~CEffectList() {}

CImmDevice::CImmDevice() {}
CImmDevice::~CImmDevice() {}

CImmMouse::CImmMouse() : m_piApi(NULL), m_piDevice(NULL) {}
CImmMouse::~CImmMouse() {}

BOOL CImmMouse::Initialize(HANDLE, HANDLE, DWORD, BOOL)
{
	return FALSE;
}
#endif
