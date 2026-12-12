// COM (ole32) for the native port. There are no COM servers here: DirectMusic is not implemented,
// so every CoCreateInstance reports its class as unregistered. The game's LHAudio layer handles
// that by disabling MIDI music (LH_AudioSystem::LHMidiOpen returns false and wave audio carries on).
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <ctime>

// Reports the class that was asked for, once per call, so a run without music says why.
static void ReportUnregisteredClass(REFCLSID rclsid)
{
	fprintf(stderr,
	        "CoCreateInstance: class {%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X} is not registered "
	        "(COM servers are not implemented)\n",
	        static_cast<unsigned long>(rclsid.Data1), rclsid.Data2, rclsid.Data3, rclsid.Data4[0], rclsid.Data4[1],
	        rclsid.Data4[2], rclsid.Data4[3], rclsid.Data4[4], rclsid.Data4[5], rclsid.Data4[6], rclsid.Data4[7]);
}

HRESULT CoInitialize(LPVOID pvReserved)
{
	return S_OK;
}

void CoUninitialize(void) {}

HRESULT CoCreateInstance(REFCLSID rclsid, LPUNKNOWN pUnkOuter, DWORD dwClsContext, REFIID riid, LPVOID* ppv)
{
	if (ppv == NULL)
		return E_INVALIDARG;
	*ppv = NULL;
	ReportUnregisteredClass(rclsid);
	return REGDB_E_CLASSNOTREG;
}
