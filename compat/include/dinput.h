/* DirectInput 7 interfaces, written from the API reference (the decomp does not ship this header).
 * Vtable order follows the DX7 declarations. Interfaces are declared in both A (char) and W
 * (wide) flavours. The W flavour uses WCHAR strings and the same method layout.
 *
 * Numeric values of DIERR_* codes are not verified against the SDK. */
#ifndef BW1_COMPAT_DINPUT_H
#define BW1_COMPAT_DINPUT_H

#include "objbase.h" /* pulls in <string.h> before the base GUID operators */

#ifndef DIRECTINPUT_VERSION
#define DIRECTINPUT_VERSION 0x0700
#endif

#define DI_OK S_OK
#define DI_NOTATTACHED S_FALSE
#define DI_BUFFEROVERFLOW S_FALSE
#define DI_PROPNOEFFECT S_FALSE
#define DI_NOEFFECT S_FALSE
#define DI_POLLEDDEVICE ((HRESULT)0x00000002L)
#define DI_DOWNLOADSKIPPED ((HRESULT)0x00000003L)
#define DI_EFFECTRESTARTED ((HRESULT)0x00000004L)
#define DI_TRUNCATED ((HRESULT)0x00000008L)
#define DI_SETTINGSNOTSAVED ((HRESULT)0x0000000BL)
#define DI_TRUNCATEDANDRESTARTED ((HRESULT)0x0000000CL)

#define DIERR_OLDDIRECTINPUTVERSION MAKE_HRESULT(1, 0x878, 0x0000000E)
#define DIERR_BETADIRECTINPUTVERSION MAKE_HRESULT(1, 0x878, 0x0000000F)
#define DIERR_BADDRIVERVER MAKE_HRESULT(1, 0x878, 0x00000010)
#define DIERR_DEVICENOTREG MAKE_HRESULT(1, 0x878, 0x00000011)
#define DIERR_NOTFOUND MAKE_HRESULT(1, 0x878, 0x00000012)
#define DIERR_INVALIDPARAM E_INVALIDARG
#define DIERR_NOINTERFACE E_NOINTERFACE
#define DIERR_GENERIC E_FAIL
#define DIERR_OUTOFMEMORY E_OUTOFMEMORY
#define DIERR_UNSUPPORTED E_NOTIMPL
#define DIERR_NOTINITIALIZED MAKE_HRESULT(1, 0x878, 0x00000001)
#define DIERR_ALREADYINITIALIZED MAKE_HRESULT(1, 0x878, 0x00000002)
#define DIERR_NOAGGREGATION MAKE_HRESULT(1, 0x878, 0x00000003)
#define DIERR_OTHERAPPHASPRIO MAKE_HRESULT(1, 0x878, 0x00000005)
#define DIERR_INPUTLOST MAKE_HRESULT(1, 0x878, 0x0000001E)
#define DIERR_ACQUIRED MAKE_HRESULT(1, 0x878, 0x0000001B)
#define DIERR_NOTACQUIRED MAKE_HRESULT(1, 0x878, 0x0000000C)
#define DIERR_HANDLEEXISTS MAKE_HRESULT(1, 0x878, 0x00000004)
#define DIERR_INCOMPLETEEFFECT MAKE_HRESULT(1, 0x878, 0x00000014)
#define DIERR_NOTBUFFERED MAKE_HRESULT(1, 0x878, 0x00000013)
#define DIERR_EFFECTPLAYING MAKE_HRESULT(1, 0x878, 0x00000015)
#define DIERR_INVALIDDOWNLOADID MAKE_HRESULT(1, 0x878, 0x00000018)

/* --- Device and object types, flags -------------------------------------------------------------- */

#define DIDEVTYPE_DEVICE 1
#define DIDEVTYPE_MOUSE 2
#define DIDEVTYPE_KEYBOARD 3
#define DIDEVTYPE_JOYSTICK 4
#define DIDEVTYPE_HID 0x10000

#define DI8DEVCLASS_ALL 0
#define DI8DEVCLASS_POINTER 2
#define DI8DEVCLASS_KEYBOARD 3
#define DI8DEVCLASS_GAMECTRL 4

#define DIEDFL_ALLDEVICES 0x00000000
#define DIEDFL_ATTACHEDONLY 0x00000001
#define DIEDFL_FORCEFEEDBACK 0x00000100
#define DIEDFL_INCLUDEALIASES 0x00010000
#define DIEDFL_INCLUDEPHANTOMS 0x00020000
#define DIEDFL_INCLUDEHIDDEN 0x00040000

#define DIDC_ATTACHED 0x00000001
#define DIDC_POLLEDDEVICE 0x00000002
#define DIDC_EMULATED 0x00000004
#define DIDC_HIDDEN 0x00000008
#define DIDC_FORCEFEEDBACK 0x00000100

#define DIDFT_ALL 0x00000000
#define DIDFT_RELAXIS 0x00000001
#define DIDFT_ABSAXIS 0x00000002
#define DIDFT_AXIS 0x00000003
#define DIDFT_PSHBUTTON 0x00000004
#define DIDFT_TGLBUTTON 0x00000008
#define DIDFT_BUTTON 0x0000000C
#define DIDFT_POV 0x00000010
#define DIDFT_COLLECTION 0x00000040
#define DIDFT_NODATA 0x00000080
#define DIDFT_ANYINSTANCE 0x00FFFF00
#define DIDFT_INSTANCEMASK DIDFT_ANYINSTANCE
#define DIDFT_OPTIONAL 0x80000000
#define DIDFT_NOCOLLECTION 0x00FFFF00
#define DIDFT_MAKEINSTANCE(n) ((WORD)(n) << 8)
#define DIDFT_GETTYPE(n) LOBYTE(n)
#define DIDFT_GETINSTANCE(n) LOWORD((n) >> 8)
#define DIDFT_FFACTUATOR 0x01000000
#define DIDFT_FFEFFECTTRIGGER 0x02000000
#define DIDFT_OUTPUT 0x10000000
#define DIDFT_VENDORDEFINED 0x04000000
#define DIDFT_ALIAS 0x08000000

#define DIDF_ABSAXIS 0x00000001
#define DIDF_RELAXIS 0x00000002

#define DIDOI_FFACTUATOR 0x00000001
#define DIDOI_FFEFFECTTRIGGER 0x00000002
#define DIDOI_POLLED 0x00008000
#define DIDOI_ASPECTPOSITION 0x00000100
#define DIDOI_ASPECTVELOCITY 0x00000200
#define DIDOI_ASPECTACCEL 0x00000300
#define DIDOI_ASPECTFORCE 0x00000400
#define DIDOI_ASPECTMASK 0x00000F00
#define DIDOI_GUIDISUSAGE 0x00010000

#define DISCL_EXCLUSIVE 0x00000001
#define DISCL_NONEXCLUSIVE 0x00000002
#define DISCL_FOREGROUND 0x00000004
#define DISCL_BACKGROUND 0x00000008
#define DISCL_NOWINKEY 0x00000010

#define DIPH_DEVICE 0
#define DIPH_BYOFFSET 1
#define DIPH_BYID 2
#define DIPH_BYUSAGE 3

/* --- Property GUIDs ------------------------------------------------------------------------------ */

#define MAKEDIPROP(prop) BW1_GUID_FROM_INT(prop)

#define DIPROP_BUFFERSIZE MAKEDIPROP(1)
#define DIPROP_AXISMODE MAKEDIPROP(2)
#define DIPROP_GRANULARITY MAKEDIPROP(3)
#define DIPROP_RANGE MAKEDIPROP(4)
#define DIPROP_DEADZONE MAKEDIPROP(5)
#define DIPROP_SATURATION MAKEDIPROP(6)
#define DIPROP_FFGAIN MAKEDIPROP(7)
#define DIPROP_FFLOAD MAKEDIPROP(8)
#define DIPROP_AUTOCENTER MAKEDIPROP(9)
#define DIPROP_CALIBRATIONMODE MAKEDIPROP(10)
#define DIPROP_GUIDANDPATH MAKEDIPROP(12)
#define DIPROP_PRODUCTNAME MAKEDIPROP(13)
#define DIPROP_INSTANCENAME MAKEDIPROP(14)
#define DIPROP_MAXFFSAMPLECOUNT MAKEDIPROP(15)

#define DIPROPAXISMODE_ABS 0
#define DIPROPAXISMODE_REL 1
#define DIPROPAUTOCENTER_OFF 0
#define DIPROPAUTOCENTER_ON 1
#define DIPROPCALIBRATIONMODE_COOKED 0
#define DIPROPCALIBRATIONMODE_RAW 1

#define DIPROPRANGE_NOMIN ((LONG)-32768)
#define DIPROPRANGE_NOMAX ((LONG)32767)

typedef struct _DIPROPHEADER
{
	DWORD dwSize;
	DWORD dwHeaderSize;
	DWORD dwObj;
	DWORD dwHow;
} DIPROPHEADER, *LPDIPROPHEADER;
typedef const DIPROPHEADER* LPCDIPROPHEADER;

typedef struct _DIPROPDWORD
{
	DIPROPHEADER diph;
	DWORD dwData;
} DIPROPDWORD, *LPDIPROPDWORD;
typedef const DIPROPDWORD* LPCDIPROPDWORD;

typedef struct _DIPROPRANGE
{
	DIPROPHEADER diph;
	LONG lMin;
	LONG lMax;
} DIPROPRANGE, *LPDIPROPRANGE;
typedef const DIPROPRANGE* LPCDIPROPRANGE;

typedef struct _DIPROPPOINTER
{
	DIPROPHEADER diph;
	UINT_PTR uData;
} DIPROPPOINTER, *LPDIPROPPOINTER;
typedef const DIPROPPOINTER* LPCDIPROPPOINTER;

typedef struct _DIPROPSTRINGA
{
	DIPROPHEADER diph;
	CHAR wsz[MAX_PATH];
} DIPROPSTRINGA, *LPDIPROPSTRINGA;
typedef struct _DIPROPSTRINGW
{
	DIPROPHEADER diph;
	WCHAR wsz[MAX_PATH];
} DIPROPSTRINGW, *LPDIPROPSTRINGW;
#ifdef UNICODE
typedef DIPROPSTRINGW DIPROPSTRING;
typedef LPDIPROPSTRINGW LPDIPROPSTRING;
#else
typedef DIPROPSTRINGA DIPROPSTRING;
typedef LPDIPROPSTRINGA LPDIPROPSTRING;
#endif

/* --- Data formats and device data ----------------------------------------------------------------- */

typedef struct _DIOBJECTDATAFORMAT
{
	const GUID* pguid;
	DWORD dwOfs;
	DWORD dwType;
	DWORD dwFlags;
} DIOBJECTDATAFORMAT, *LPDIOBJECTDATAFORMAT;
typedef const DIOBJECTDATAFORMAT* LPCDIOBJECTDATAFORMAT;

typedef struct _DIDATAFORMAT
{
	DWORD dwSize;
	DWORD dwObjSize;
	DWORD dwFlags;
	DWORD dwDataSize;
	DWORD dwNumObjs;
	LPDIOBJECTDATAFORMAT rgodf;
} DIDATAFORMAT, *LPDIDATAFORMAT;
typedef const DIDATAFORMAT* LPCDIDATAFORMAT;

/* Predefined data formats, defined by the DirectInput runtime. */
BW1_EXTERN_C const DIDATAFORMAT c_dfDIMouse;
BW1_EXTERN_C const DIDATAFORMAT c_dfDIMouse2;
BW1_EXTERN_C const DIDATAFORMAT c_dfDIKeyboard;
BW1_EXTERN_C const DIDATAFORMAT c_dfDIJoystick;
BW1_EXTERN_C const DIDATAFORMAT c_dfDIJoystick2;

typedef struct _DIDEVICEOBJECTDATA
{
	DWORD dwOfs;
	DWORD dwData;
	DWORD dwTimeStamp;
	DWORD dwSequence;
	UINT_PTR uAppData;
} DIDEVICEOBJECTDATA, *LPDIDEVICEOBJECTDATA;
typedef const DIDEVICEOBJECTDATA* LPCDIDEVICEOBJECTDATA;

/* Mouse state (DX3/DX5 layout, used with c_dfDIMouse). */
typedef struct _DIMOUSESTATE
{
	LONG lX;
	LONG lY;
	LONG lZ;
	BYTE rgbButtons[4];
} DIMOUSESTATE, *LPDIMOUSESTATE;

typedef struct _DIMOUSESTATE2
{
	LONG lX;
	LONG lY;
	LONG lZ;
	BYTE rgbButtons[8];
} DIMOUSESTATE2, *LPDIMOUSESTATE2;

typedef struct _DIJOYSTATE
{
	LONG lX;
	LONG lY;
	LONG lZ;
	LONG lRx;
	LONG lRy;
	LONG lRz;
	LONG rglSlider[2];
	DWORD rgdwPOV[4];
	BYTE rgbButtons[32];
} DIJOYSTATE, *LPDIJOYSTATE;

/* Keyboard state is 256 key bytes; the high bit set means the key is down. */
#define DIKEYBOARD_STATE_SIZE 256

/* --- Device and object description -------------------------------------------------------------- */

typedef struct _DIDEVICEINSTANCEA
{
	DWORD dwSize;
	GUID guidInstance;
	GUID guidProduct;
	DWORD dwDevType;
	CHAR tszInstanceName[MAX_PATH];
	CHAR tszProductName[MAX_PATH];
	GUID guidFFDriver;
	WORD wUsagePage;
	WORD wUsage;
} DIDEVICEINSTANCEA, *LPDIDEVICEINSTANCEA;
typedef struct _DIDEVICEINSTANCEW
{
	DWORD dwSize;
	GUID guidInstance;
	GUID guidProduct;
	DWORD dwDevType;
	WCHAR tszInstanceName[MAX_PATH];
	WCHAR tszProductName[MAX_PATH];
	GUID guidFFDriver;
	WORD wUsagePage;
	WORD wUsage;
} DIDEVICEINSTANCEW, *LPDIDEVICEINSTANCEW;
#ifdef UNICODE
typedef DIDEVICEINSTANCEW DIDEVICEINSTANCE;
typedef LPDIDEVICEINSTANCEW LPDIDEVICEINSTANCE;
#else
typedef DIDEVICEINSTANCEA DIDEVICEINSTANCE;
typedef LPDIDEVICEINSTANCEA LPDIDEVICEINSTANCE;
#endif

typedef struct _DIDEVCAPS
{
	DWORD dwSize;
	DWORD dwFlags;
	DWORD dwDevType;
	DWORD dwAxes;
	DWORD dwButtons;
	DWORD dwPOVs;
	DWORD dwFFSamplePeriod;
	DWORD dwFFMinTimeResolution;
	DWORD dwFirmwareRevision;
	DWORD dwHardwareRevision;
	DWORD dwFFDriverVersion;
} DIDEVCAPS, *LPDIDEVCAPS;

typedef struct _DIDEVICEOBJECTINSTANCEA
{
	DWORD dwSize;
	GUID guidType;
	DWORD dwOfs;
	DWORD dwType;
	DWORD dwFlags;
	CHAR tszName[MAX_PATH];
	DWORD dwFFMaxForce;
	DWORD dwFFForceResolution;
	WORD wCollectionNumber;
	WORD wDesignatorIndex;
	WORD wUsagePage;
	WORD wUsage;
	DWORD dwDimension;
	WORD wExponent;
	WORD wReportId;
} DIDEVICEOBJECTINSTANCEA, *LPDIDEVICEOBJECTINSTANCEA;
typedef struct _DIDEVICEOBJECTINSTANCEW
{
	DWORD dwSize;
	GUID guidType;
	DWORD dwOfs;
	DWORD dwType;
	DWORD dwFlags;
	WCHAR tszName[MAX_PATH];
	DWORD dwFFMaxForce;
	DWORD dwFFForceResolution;
	WORD wCollectionNumber;
	WORD wDesignatorIndex;
	WORD wUsagePage;
	WORD wUsage;
	DWORD dwDimension;
	WORD wExponent;
	WORD wReportId;
} DIDEVICEOBJECTINSTANCEW, *LPDIDEVICEOBJECTINSTANCEW;
#ifdef UNICODE
typedef DIDEVICEOBJECTINSTANCEW DIDEVICEOBJECTINSTANCE;
typedef LPDIDEVICEOBJECTINSTANCEW LPDIDEVICEOBJECTINSTANCE;
#else
typedef DIDEVICEOBJECTINSTANCEA DIDEVICEOBJECTINSTANCE;
typedef LPDIDEVICEOBJECTINSTANCEA LPDIDEVICEOBJECTINSTANCE;
#endif

typedef struct _DIDEVICEOBJECTINSTANCE_DX3A
{
	DWORD dwSize;
	GUID guidType;
	DWORD dwOfs;
	DWORD dwType;
	DWORD dwFlags;
	CHAR tszName[MAX_PATH];
} DIDEVICEOBJECTINSTANCE_DX3A, *LPDIDEVICEOBJECTINSTANCE_DX3A;

/* --- Callbacks ------------------------------------------------------------------------------------ */

typedef BOOL(FAR PASCAL* LPDIENUMDEVICESCALLBACKA)(const DIDEVICEINSTANCEA*, LPVOID);
typedef BOOL(FAR PASCAL* LPDIENUMDEVICESCALLBACKW)(const DIDEVICEINSTANCEW*, LPVOID);
typedef BOOL(FAR PASCAL* LPDIENUMDEVICEOBJECTSCALLBACKA)(const DIDEVICEOBJECTINSTANCEA*, LPVOID);
typedef BOOL(FAR PASCAL* LPDIENUMDEVICEOBJECTSCALLBACKW)(const DIDEVICEOBJECTINSTANCEW*, LPVOID);
typedef BOOL(FAR PASCAL* LPDIENUMCREATEDEFFECTOBJECTSCALLBACK)(struct IDirectInputEffect*, LPVOID);
#ifdef UNICODE
typedef LPDIENUMDEVICESCALLBACKW LPDIENUMDEVICESCALLBACK;
typedef LPDIENUMDEVICEOBJECTSCALLBACKW LPDIENUMDEVICEOBJECTSCALLBACK;
#else
typedef LPDIENUMDEVICESCALLBACKA LPDIENUMDEVICESCALLBACK;
typedef LPDIENUMDEVICEOBJECTSCALLBACKA LPDIENUMDEVICEOBJECTSCALLBACK;
#endif

/* --- Creation entry points ----------------------------------------------------------------------- */

BW1_EXTERN_C HRESULT WINAPI DirectInputCreateA(HINSTANCE hinst, DWORD dwVersion, LPVOID* ppDI, LPUNKNOWN punkOuter);
#ifdef __cplusplus
/* Typed out-parameter: IDirectInputA** converts to the void** the API hands back. */
template<class T> inline HRESULT DirectInputCreateA(HINSTANCE hinst, DWORD dwVersion, T** ppDI, LPUNKNOWN punkOuter)
{
	return DirectInputCreateA(hinst, dwVersion, (LPVOID*)ppDI, punkOuter);
}
#endif
BW1_EXTERN_C HRESULT WINAPI DirectInputCreateW(HINSTANCE hinst, DWORD dwVersion, LPVOID* ppDI, LPUNKNOWN punkOuter);
#ifdef UNICODE
#define DirectInputCreate DirectInputCreateW
#else
#define DirectInputCreate DirectInputCreateA
#endif
BW1_EXTERN_C HRESULT WINAPI DirectInputCreateEx(HINSTANCE hinst, DWORD dwVersion, REFIID riidltf, LPVOID* ppvOut, LPUNKNOWN punkOuter);

/* --- GUIDs ---------------------------------------------------------------------------------------- */

DEFINE_GUID(GUID_XAxis, 0xA36D02E0, 0xC9F3, 0x11CF, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00);
DEFINE_GUID(GUID_YAxis, 0xA36D02E1, 0xC9F3, 0x11CF, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00);
DEFINE_GUID(GUID_ZAxis, 0xA36D02E2, 0xC9F3, 0x11CF, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00);
DEFINE_GUID(GUID_RxAxis, 0xA36D02F4, 0xC9F3, 0x11CF, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00);
DEFINE_GUID(GUID_RyAxis, 0xA36D02F5, 0xC9F3, 0x11CF, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00);
DEFINE_GUID(GUID_RzAxis, 0xA36D02E3, 0xC9F3, 0x11CF, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00);
DEFINE_GUID(GUID_Slider, 0xA36D02E4, 0xC9F3, 0x11CF, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00);
DEFINE_GUID(GUID_Button, 0xA36D02F0, 0xC9F3, 0x11CF, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00);
DEFINE_GUID(GUID_Key, 0x55728220, 0xD33C, 0x11CF, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00);
DEFINE_GUID(GUID_POV, 0xA36D02F2, 0xC9F3, 0x11CF, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00);
DEFINE_GUID(GUID_Joystick, 0x6F1D2B70, 0xD5A0, 0x11CF, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00);
DEFINE_GUID(GUID_SysMouse, 0x6F1D2B60, 0xD5A0, 0x11CF, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00);
DEFINE_GUID(GUID_SysMouseEm, 0x6F1D2B80, 0xD5A0, 0x11CF, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00);
DEFINE_GUID(GUID_SysMouseEm2, 0x6F1D2B82, 0xD5A0, 0x11CF, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00);
DEFINE_GUID(GUID_SysKeyboard, 0x6F1D2B61, 0xD5A0, 0x11CF, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00);
DEFINE_GUID(GUID_SysKeyboardEm, 0x6F1D2B81, 0xD5A0, 0x11CF, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00);
DEFINE_GUID(GUID_SysKeyboardEm2, 0x6F1D2B83, 0xD5A0, 0x11CF, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00);

DEFINE_GUID(IID_IDirectInputA, 0x89521360, 0xAA8A, 0x11CF, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00);
DEFINE_GUID(IID_IDirectInputW, 0x89521361, 0xAA8A, 0x11CF, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00);
DEFINE_GUID(IID_IDirectInput2A, 0x5944E662, 0xAA8A, 0x11CF, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00);
DEFINE_GUID(IID_IDirectInput2W, 0x5944E663, 0xAA8A, 0x11CF, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00);
DEFINE_GUID(IID_IDirectInput7A, 0x9A4CB684, 0x236D, 0x11D3, 0x8E, 0x9D, 0x00, 0xC0, 0x4F, 0x68, 0x44, 0xAE);
DEFINE_GUID(IID_IDirectInput7W, 0x9A4CB685, 0x236D, 0x11D3, 0x8E, 0x9D, 0x00, 0xC0, 0x4F, 0x68, 0x44, 0xAE);
DEFINE_GUID(IID_IDirectInputDeviceA, 0x5944E680, 0xC92E, 0x11CF, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00);
DEFINE_GUID(IID_IDirectInputDeviceW, 0x5944E681, 0xC92E, 0x11CF, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00);
DEFINE_GUID(IID_IDirectInputDevice2A, 0x5944E682, 0xC92E, 0x11CF, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00);
DEFINE_GUID(IID_IDirectInputDevice2W, 0x5944E683, 0xC92E, 0x11CF, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00);
DEFINE_GUID(IID_IDirectInputDevice7A, 0x57D7C6BC, 0x2356, 0x11D3, 0x8E, 0x9D, 0x00, 0xC0, 0x4F, 0x68, 0x44, 0xAE);
DEFINE_GUID(IID_IDirectInputDevice7W, 0x57D7C6BD, 0x2356, 0x11D3, 0x8E, 0x9D, 0x00, 0xC0, 0x4F, 0x68, 0x44, 0xAE);

/* Effect types. Force feedback is declared for completeness; the port does not implement it. */
typedef struct _DIEFFECTINFOA
{
	DWORD dwSize;
	GUID guid;
	DWORD dwEffType;
	DWORD dwStaticParams;
	DWORD dwDynamicParams;
	CHAR tszName[MAX_PATH];
} DIEFFECTINFOA, *LPDIEFFECTINFOA;
typedef struct _DIEFFECTINFOW
{
	DWORD dwSize;
	GUID guid;
	DWORD dwEffType;
	DWORD dwStaticParams;
	DWORD dwDynamicParams;
	WCHAR tszName[MAX_PATH];
} DIEFFECTINFOW, *LPDIEFFECTINFOW;
#ifdef UNICODE
typedef DIEFFECTINFOW DIEFFECTINFO;
typedef LPDIEFFECTINFOW LPDIEFFECTINFO;
#else
typedef DIEFFECTINFOA DIEFFECTINFO;
typedef LPDIEFFECTINFOA LPDIEFFECTINFO;
#endif

typedef struct _DIEFFESCAPE
{
	DWORD dwSize;
	DWORD dwCommand;
	LPVOID lpvInBuffer;
	DWORD cbInBuffer;
	LPVOID lpvOutBuffer;
	DWORD cbOutBuffer;
} DIEFFESCAPE, *LPDIEFFESCAPE;

typedef struct _DIEFFECT DIEFFECT, *LPDIEFFECT;
typedef const DIEFFECT* LPCDIEFFECT;
typedef BOOL(FAR PASCAL* LPDIENUMEFFECTSCALLBACKA)(const DIEFFECTINFOA*, LPVOID);
typedef BOOL(FAR PASCAL* LPDIENUMEFFECTSCALLBACKW)(const DIEFFECTINFOW*, LPVOID);

/* Minimal effect descriptor; full layout is not needed without force feedback. */
struct _DIEFFECT
{
	DWORD dwSize;
	DWORD dwFlags;
	DWORD dwDuration;
	DWORD dwSamplePeriod;
	DWORD dwGain;
	DWORD dwTriggerButton;
	DWORD dwTriggerRepeatInterval;
	DWORD cAxes;
	LPDWORD rgdwAxes;
	LPLONG rglDirection;
	LPVOID lpEnvelope;
	DWORD cbTypeSpecificParams;
	LPVOID lpvTypeSpecificParams;
	DWORD dwStartDelay;
};


/* Effect flags. */
#define DIEFF_OBJECTIDS 0x00000001
#define DIEFF_OBJECTOFFSETS 0x00000002
#define DIEFF_CARTESIAN 0x00000010
#define DIEFF_POLAR 0x00000020
#define DIEFF_SPHERICAL 0x00000040

/* --- Interfaces (DX7 layout) ------------------------------------------------------------------- */

struct IDirectInputA;
struct IDirectInputW;
struct IDirectInput2A;
struct IDirectInput2W;
struct IDirectInput7A;
struct IDirectInput7W;
struct IDirectInputDeviceA;
struct IDirectInputDeviceW;
struct IDirectInputDevice2A;
struct IDirectInputDevice2W;
struct IDirectInputDevice7A;
struct IDirectInputDevice7W;
struct IDirectInputEffect;

typedef struct IDirectInputA FAR* LPDIRECTINPUTA;
typedef struct IDirectInputW FAR* LPDIRECTINPUTW;
typedef struct IDirectInput2A FAR* LPDIRECTINPUT2A;
typedef struct IDirectInput2W FAR* LPDIRECTINPUT2W;
typedef struct IDirectInput7A FAR* LPDIRECTINPUT7A;
typedef struct IDirectInput7W FAR* LPDIRECTINPUT7W;
typedef struct IDirectInputDeviceA FAR* LPDIRECTINPUTDEVICEA;
typedef struct IDirectInputDeviceW FAR* LPDIRECTINPUTDEVICEW;
typedef struct IDirectInputDevice2A FAR* LPDIRECTINPUTDEVICE2A;
typedef struct IDirectInputDevice2W FAR* LPDIRECTINPUTDEVICE2W;
typedef struct IDirectInputDevice7A FAR* LPDIRECTINPUTDEVICE7A;
typedef struct IDirectInputDevice7W FAR* LPDIRECTINPUTDEVICE7W;
typedef struct IDirectInputEffect FAR* LPDIRECTINPUTEFFECT;
#ifdef UNICODE
typedef LPDIRECTINPUTW LPDIRECTINPUT;
typedef LPDIRECTINPUTDEVICEW LPDIRECTINPUTDEVICE;
typedef LPDIRECTINPUTDEVICE2W LPDIRECTINPUTDEVICE2;
#else
typedef LPDIRECTINPUTA LPDIRECTINPUT;
typedef LPDIRECTINPUTDEVICEA LPDIRECTINPUTDEVICE;
typedef LPDIRECTINPUTDEVICE2A LPDIRECTINPUTDEVICE2;
#endif

/* IDirectInputA / IDirectInputW (DX3 base interface, used by the decomp through the A flavour). */
DECLARE_INTERFACE_(IDirectInputA, IUnknown)
{
	STDMETHOD(QueryInterface)(THIS_ REFIID riid, LPVOID* ppvObj) PURE;
	STDMETHOD_(ULONG, AddRef)(THIS) PURE;
	STDMETHOD_(ULONG, Release)(THIS) PURE;
	STDMETHOD(CreateDevice)(THIS_ REFGUID rguid, LPDIRECTINPUTDEVICEA* lplpDirectInputDevice, LPUNKNOWN pUnkOuter) PURE;
	STDMETHOD(EnumDevices)(THIS_ DWORD dwDevType, LPDIENUMDEVICESCALLBACKA lpCallback, LPVOID pvRef, DWORD dwFlags) PURE;
	STDMETHOD(GetDeviceStatus)(THIS_ REFGUID rguidInstance) PURE;
	STDMETHOD(RunControlPanel)(THIS_ HWND hwndOwner, DWORD dwFlags) PURE;
	STDMETHOD(Initialize)(THIS_ HINSTANCE hinst, DWORD dwVersion) PURE;
};

DECLARE_INTERFACE_(IDirectInputW, IUnknown)
{
	STDMETHOD(QueryInterface)(THIS_ REFIID riid, LPVOID* ppvObj) PURE;
	STDMETHOD_(ULONG, AddRef)(THIS) PURE;
	STDMETHOD_(ULONG, Release)(THIS) PURE;
	STDMETHOD(CreateDevice)(THIS_ REFGUID rguid, LPDIRECTINPUTDEVICEW* lplpDirectInputDevice, LPUNKNOWN pUnkOuter) PURE;
	STDMETHOD(EnumDevices)(THIS_ DWORD dwDevType, LPDIENUMDEVICESCALLBACKW lpCallback, LPVOID pvRef, DWORD dwFlags) PURE;
	STDMETHOD(GetDeviceStatus)(THIS_ REFGUID rguidInstance) PURE;
	STDMETHOD(RunControlPanel)(THIS_ HWND hwndOwner, DWORD dwFlags) PURE;
	STDMETHOD(Initialize)(THIS_ HINSTANCE hinst, DWORD dwVersion) PURE;
};

/* IDirectInput2 adds FindDevice. */
DECLARE_INTERFACE_(IDirectInput2A, IDirectInputA)
{
	STDMETHOD(FindDevice)(THIS_ REFGUID rguidClass, LPCSTR ptszName, LPGUID pguidInstance) PURE;
};

DECLARE_INTERFACE_(IDirectInput2W, IDirectInputW)
{
	STDMETHOD(FindDevice)(THIS_ REFGUID rguidClass, LPCWSTR ptszName, LPGUID pguidInstance) PURE;
};

/* IDirectInput7 adds CreateDeviceEx. */
DECLARE_INTERFACE_(IDirectInput7A, IDirectInput2A)
{
	STDMETHOD(CreateDeviceEx)(THIS_ REFGUID rguid, REFIID riid, LPVOID* lplpDirectInputDevice, LPUNKNOWN pUnkOuter) PURE;
};

DECLARE_INTERFACE_(IDirectInput7W, IDirectInput2W)
{
	STDMETHOD(CreateDeviceEx)(THIS_ REFGUID rguid, REFIID riid, LPVOID* lplpDirectInputDevice, LPUNKNOWN pUnkOuter) PURE;
};

/* IDirectInputDeviceA / W (base device interface). */
DECLARE_INTERFACE_(IDirectInputDeviceA, IUnknown)
{
	STDMETHOD(QueryInterface)(THIS_ REFIID riid, LPVOID* ppvObj) PURE;
	STDMETHOD_(ULONG, AddRef)(THIS) PURE;
	STDMETHOD_(ULONG, Release)(THIS) PURE;
	STDMETHOD(GetCapabilities)(THIS_ LPDIDEVCAPS lpDIDevCaps) PURE;
	STDMETHOD(EnumObjects)(THIS_ LPDIENUMDEVICEOBJECTSCALLBACKA lpCallback, LPVOID pvRef, DWORD dwFlags) PURE;
	STDMETHOD(GetProperty)(THIS_ REFGUID rguidProp, LPDIPROPHEADER pdiph) PURE;
	STDMETHOD(SetProperty)(THIS_ REFGUID rguidProp, LPCDIPROPHEADER pdiph) PURE;
	STDMETHOD(Acquire)(THIS) PURE;
	STDMETHOD(Unacquire)(THIS) PURE;
	STDMETHOD(GetDeviceState)(THIS_ DWORD cbData, LPVOID lpvData) PURE;
	STDMETHOD(GetDeviceData)(THIS_ DWORD cbObjectData, LPDIDEVICEOBJECTDATA rgdod, LPDWORD pdwInOut, DWORD dwFlags) PURE;
	STDMETHOD(SetDataFormat)(THIS_ LPCDIDATAFORMAT lpdf) PURE;
	STDMETHOD(SetEventNotification)(THIS_ HANDLE hEvent) PURE;
	STDMETHOD(SetCooperativeLevel)(THIS_ HWND hwnd, DWORD dwFlags) PURE;
	STDMETHOD(GetObjectInfo)(THIS_ LPDIDEVICEOBJECTINSTANCEA pdidoi, DWORD dwObj, DWORD dwHow) PURE;
	STDMETHOD(GetDeviceInfo)(THIS_ LPDIDEVICEINSTANCEA pdidi) PURE;
	STDMETHOD(RunControlPanel)(THIS_ HWND hwndOwner, DWORD dwFlags) PURE;
	STDMETHOD(Initialize)(THIS_ HINSTANCE hinst, DWORD dwVersion, REFGUID rguid) PURE;
};

DECLARE_INTERFACE_(IDirectInputDeviceW, IUnknown)
{
	STDMETHOD(QueryInterface)(THIS_ REFIID riid, LPVOID* ppvObj) PURE;
	STDMETHOD_(ULONG, AddRef)(THIS) PURE;
	STDMETHOD_(ULONG, Release)(THIS) PURE;
	STDMETHOD(GetCapabilities)(THIS_ LPDIDEVCAPS lpDIDevCaps) PURE;
	STDMETHOD(EnumObjects)(THIS_ LPDIENUMDEVICEOBJECTSCALLBACKW lpCallback, LPVOID pvRef, DWORD dwFlags) PURE;
	STDMETHOD(GetProperty)(THIS_ REFGUID rguidProp, LPDIPROPHEADER pdiph) PURE;
	STDMETHOD(SetProperty)(THIS_ REFGUID rguidProp, LPCDIPROPHEADER pdiph) PURE;
	STDMETHOD(Acquire)(THIS) PURE;
	STDMETHOD(Unacquire)(THIS) PURE;
	STDMETHOD(GetDeviceState)(THIS_ DWORD cbData, LPVOID lpvData) PURE;
	STDMETHOD(GetDeviceData)(THIS_ DWORD cbObjectData, LPDIDEVICEOBJECTDATA rgdod, LPDWORD pdwInOut, DWORD dwFlags) PURE;
	STDMETHOD(SetDataFormat)(THIS_ LPCDIDATAFORMAT lpdf) PURE;
	STDMETHOD(SetEventNotification)(THIS_ HANDLE hEvent) PURE;
	STDMETHOD(SetCooperativeLevel)(THIS_ HWND hwnd, DWORD dwFlags) PURE;
	STDMETHOD(GetObjectInfo)(THIS_ LPDIDEVICEOBJECTINSTANCEW pdidoi, DWORD dwObj, DWORD dwHow) PURE;
	STDMETHOD(GetDeviceInfo)(THIS_ LPDIDEVICEINSTANCEW pdidi) PURE;
	STDMETHOD(RunControlPanel)(THIS_ HWND hwndOwner, DWORD dwFlags) PURE;
	STDMETHOD(Initialize)(THIS_ HINSTANCE hinst, DWORD dwVersion, REFGUID rguid) PURE;
};

/* IDirectInputDevice2 adds effect support and Poll/SendDeviceData. */
DECLARE_INTERFACE_(IDirectInputDevice2A, IDirectInputDeviceA)
{
	STDMETHOD(CreateEffect)(THIS_ REFGUID rguid, LPCDIEFFECT lpDiEffect, LPDIRECTINPUTEFFECT* ppdef, LPUNKNOWN punkOuter) PURE;
	STDMETHOD(EnumEffects)(THIS_ LPDIENUMEFFECTSCALLBACKA lpCallback, LPVOID pvRef, DWORD dwEffType) PURE;
	STDMETHOD(GetEffectInfo)(THIS_ LPDIEFFECTINFOA pdei, REFGUID rguid) PURE;
	STDMETHOD(GetForceFeedbackState)(THIS_ LPDWORD pdwOut) PURE;
	STDMETHOD(SendForceFeedbackCommand)(THIS_ DWORD dwFlags) PURE;
	STDMETHOD(EnumCreatedEffectObjects)(THIS_ LPDIENUMCREATEDEFFECTOBJECTSCALLBACK lpCallback, LPVOID pvRef, DWORD fl) PURE;
	STDMETHOD(Escape)(THIS_ LPDIEFFESCAPE pesc) PURE;
	STDMETHOD(Poll)(THIS) PURE;
	STDMETHOD(SendDeviceData)(THIS_ DWORD cbObjectData, LPCDIDEVICEOBJECTDATA rgdod, LPDWORD pdwInOut, DWORD fl) PURE;
};

DECLARE_INTERFACE_(IDirectInputDevice2W, IDirectInputDeviceW)
{
	STDMETHOD(CreateEffect)(THIS_ REFGUID rguid, LPCDIEFFECT lpDiEffect, LPDIRECTINPUTEFFECT* ppdef, LPUNKNOWN punkOuter) PURE;
	STDMETHOD(EnumEffects)(THIS_ LPDIENUMEFFECTSCALLBACKW lpCallback, LPVOID pvRef, DWORD dwEffType) PURE;
	STDMETHOD(GetEffectInfo)(THIS_ LPDIEFFECTINFOW pdei, REFGUID rguid) PURE;
	STDMETHOD(GetForceFeedbackState)(THIS_ LPDWORD pdwOut) PURE;
	STDMETHOD(SendForceFeedbackCommand)(THIS_ DWORD dwFlags) PURE;
	STDMETHOD(EnumCreatedEffectObjects)(THIS_ LPDIENUMCREATEDEFFECTOBJECTSCALLBACK lpCallback, LPVOID pvRef, DWORD fl) PURE;
	STDMETHOD(Escape)(THIS_ LPDIEFFESCAPE pesc) PURE;
	STDMETHOD(Poll)(THIS) PURE;
	STDMETHOD(SendDeviceData)(THIS_ DWORD cbObjectData, LPCDIDEVICEOBJECTDATA rgdod, LPDWORD pdwInOut, DWORD fl) PURE;
};

/* IDirectInputDevice7 adds ComputeRandomEffect. */
DECLARE_INTERFACE_(IDirectInputDevice7A, IDirectInputDevice2A)
{
	STDMETHOD(ComputeRandomEffect)(THIS_ LPDIEFFECT pdef) PURE;
};

DECLARE_INTERFACE_(IDirectInputDevice7W, IDirectInputDevice2W)
{
	STDMETHOD(ComputeRandomEffect)(THIS_ LPDIEFFECT pdef) PURE;
};

/* Effect interface (declared only; force feedback is not supported natively). */
DECLARE_INTERFACE_(IDirectInputEffect, IUnknown)
{
	STDMETHOD(QueryInterface)(THIS_ REFIID riid, LPVOID* ppvObj) PURE;
	STDMETHOD_(ULONG, AddRef)(THIS) PURE;
	STDMETHOD_(ULONG, Release)(THIS) PURE;
	STDMETHOD(Initialize)(THIS_ HINSTANCE hinst, DWORD dwVersion, REFGUID rguid) PURE;
	STDMETHOD(GetEffectGuid)(THIS_ LPGUID pguid) PURE;
	STDMETHOD(GetParameters)(THIS_ LPDIEFFECT peff, DWORD dwFlags) PURE;
	STDMETHOD(SetParameters)(THIS_ LPCDIEFFECT peff, DWORD dwFlags) PURE;
	STDMETHOD(Start)(THIS_ DWORD dwIterations, DWORD dwFlags) PURE;
	STDMETHOD(Stop)(THIS) PURE;
	STDMETHOD(GetEffectStatus)(THIS_ LPDWORD pdwFlags) PURE;
	STDMETHOD(Download)(THIS) PURE;
	STDMETHOD(Unload)(THIS) PURE;
	STDMETHOD(Escape)(THIS_ LPDIEFFESCAPE pesc) PURE;
};

#ifdef UNICODE
#define IID_IDirectInput IID_IDirectInputW
#define IID_IDirectInput2 IID_IDirectInput2W
#define IID_IDirectInput7 IID_IDirectInput7W
#define IID_IDirectInputDevice IID_IDirectInputDeviceW
#define IID_IDirectInputDevice2 IID_IDirectInputDevice2W
#define IID_IDirectInputDevice7 IID_IDirectInputDevice7W
#else
#define IID_IDirectInput IID_IDirectInputA
#define IID_IDirectInput2 IID_IDirectInput2A
#define IID_IDirectInput7 IID_IDirectInput7A
#define IID_IDirectInputDevice IID_IDirectInputDeviceA
#define IID_IDirectInputDevice2 IID_IDirectInputDevice2A
#define IID_IDirectInputDevice7 IID_IDirectInputDevice7A
#endif

/* --- Keyboard scan codes (DIK_*) -------------------------------------------------------------- */

#define DIK_ESCAPE 0x01
#define DIK_1 0x02
#define DIK_2 0x03
#define DIK_3 0x04
#define DIK_4 0x05
#define DIK_5 0x06
#define DIK_6 0x07
#define DIK_7 0x08
#define DIK_8 0x09
#define DIK_9 0x0A
#define DIK_0 0x0B
#define DIK_MINUS 0x0C
#define DIK_EQUALS 0x0D
#define DIK_BACK 0x0E
#define DIK_TAB 0x0F
#define DIK_Q 0x10
#define DIK_W 0x11
#define DIK_E 0x12
#define DIK_R 0x13
#define DIK_T 0x14
#define DIK_Y 0x15
#define DIK_U 0x16
#define DIK_I 0x17
#define DIK_O 0x18
#define DIK_P 0x19
#define DIK_LBRACKET 0x1A
#define DIK_RBRACKET 0x1B
#define DIK_RETURN 0x1C
#define DIK_LCONTROL 0x1D
#define DIK_A 0x1E
#define DIK_S 0x1F
#define DIK_D 0x20
#define DIK_F 0x21
#define DIK_G 0x22
#define DIK_H 0x23
#define DIK_J 0x24
#define DIK_K 0x25
#define DIK_L 0x26
#define DIK_SEMICOLON 0x27
#define DIK_APOSTROPHE 0x28
#define DIK_GRAVE 0x29
#define DIK_LSHIFT 0x2A
#define DIK_BACKSLASH 0x2B
#define DIK_Z 0x2C
#define DIK_X 0x2D
#define DIK_C 0x2E
#define DIK_V 0x2F
#define DIK_B 0x30
#define DIK_N 0x31
#define DIK_M 0x32
#define DIK_COMMA 0x33
#define DIK_PERIOD 0x34
#define DIK_SLASH 0x35
#define DIK_RSHIFT 0x36
#define DIK_MULTIPLY 0x37
#define DIK_LMENU 0x38
#define DIK_SPACE 0x39
#define DIK_CAPITAL 0x3A
#define DIK_F1 0x3B
#define DIK_F2 0x3C
#define DIK_F3 0x3D
#define DIK_F4 0x3E
#define DIK_F5 0x3F
#define DIK_F6 0x40
#define DIK_F7 0x41
#define DIK_F8 0x42
#define DIK_F9 0x43
#define DIK_F10 0x44
#define DIK_NUMLOCK 0x45
#define DIK_SCROLL 0x46
#define DIK_NUMPAD7 0x47
#define DIK_NUMPAD8 0x48
#define DIK_NUMPAD9 0x49
#define DIK_SUBTRACT 0x4A
#define DIK_NUMPAD4 0x4B
#define DIK_NUMPAD5 0x4C
#define DIK_NUMPAD6 0x4D
#define DIK_ADD 0x4E
#define DIK_NUMPAD1 0x4F
#define DIK_NUMPAD2 0x50
#define DIK_NUMPAD3 0x51
#define DIK_NUMPAD0 0x52
#define DIK_DECIMAL 0x53
#define DIK_OEM_102 0x56
#define DIK_F11 0x57
#define DIK_F12 0x58
#define DIK_F13 0x64
#define DIK_F14 0x65
#define DIK_F15 0x66
#define DIK_KANA 0x70
#define DIK_ABNT_C1 0x73
#define DIK_CONVERT 0x79
#define DIK_NOCONVERT 0x7B
#define DIK_YEN 0x7D
#define DIK_ABNT_C2 0x7E
#define DIK_NUMPADEQUALS 0x8D
#define DIK_PREVTRACK 0x90
#define DIK_AT 0x91
#define DIK_COLON 0x92
#define DIK_UNDERLINE 0x93
#define DIK_KANJI 0x94
#define DIK_STOP 0x95
#define DIK_AX 0x96
#define DIK_UNLABELED 0x97
#define DIK_NEXTTRACK 0x99
#define DIK_NUMPADENTER 0x9C
#define DIK_RCONTROL 0x9D
#define DIK_MUTE 0xA0
#define DIK_CALCULATOR 0xA1
#define DIK_PLAYPAUSE 0xA2
#define DIK_MEDIASTOP 0xA4
#define DIK_VOLUMEDOWN 0xAE
#define DIK_VOLUMEUP 0xB0
#define DIK_WEBHOME 0xB2
#define DIK_NUMPADCOMMA 0xB3
#define DIK_DIVIDE 0xB5
#define DIK_SYSRQ 0xB7
#define DIK_RMENU 0xB8
#define DIK_PAUSE 0xC5
#define DIK_HOME 0xC7
#define DIK_UP 0xC8
#define DIK_PRIOR 0xC9
#define DIK_LEFT 0xCB
#define DIK_RIGHT 0xCD
#define DIK_END 0xCF
#define DIK_DOWN 0xD0
#define DIK_NEXT 0xD1
#define DIK_INSERT 0xD2
#define DIK_DELETE 0xD3
#define DIK_LWIN 0xDB
#define DIK_RWIN 0xDC
#define DIK_APPS 0xDD
#define DIK_POWER 0xDE
#define DIK_SLEEP 0xDF
#define DIK_WAKE 0xE3
#define DIK_WEBSEARCH 0xE5
#define DIK_WEBFAVORITES 0xE6
#define DIK_WEBREFRESH 0xE7
#define DIK_WEBSTOP 0xE8
#define DIK_WEBFORWARD 0xE9
#define DIK_WEBBACK 0xEA
#define DIK_MYCOMPUTER 0xEB
#define DIK_MAIL 0xEC
#define DIK_MEDIASELECT 0xED

/* Aliases used by the DirectInput documentation. */
#define DIK_BACKSPACE DIK_BACK
#define DIK_NUMPADSTAR DIK_MULTIPLY
#define DIK_LALT DIK_LMENU
#define DIK_CAPSLOCK DIK_CAPITAL
#define DIK_NUMPADMINUS DIK_SUBTRACT
#define DIK_NUMPADPLUS DIK_ADD
#define DIK_NUMPADPERIOD DIK_DECIMAL
#define DIK_NUMPADSLASH DIK_DIVIDE
#define DIK_RALT DIK_RMENU
#define DIK_UPARROW DIK_UP
#define DIK_PGUP DIK_PRIOR
#define DIK_LEFTARROW DIK_LEFT
#define DIK_RIGHTARROW DIK_RIGHT
#define DIK_DOWNARROW DIK_DOWN
#define DIK_PGDN DIK_NEXT


/* DIERR codes the decomp references beyond those above. Values are local to this port. */
#define DIERR_DEVICEFULL MAKE_HRESULT(1, 0x878, 0x0100)
#define DIERR_HASEFFECTS MAKE_HRESULT(1, 0x878, 0x0101)
#define DIERR_INSUFFICIENTPRIVS MAKE_HRESULT(1, 0x878, 0x0102)
#define DIERR_MOREDATA MAKE_HRESULT(1, 0x878, 0x0103)
#define DIERR_NOTDOWNLOADED MAKE_HRESULT(1, 0x878, 0x0104)
#define DIERR_NOTEXCLUSIVEACQUIRED MAKE_HRESULT(1, 0x878, 0x0105)
#define DIERR_OBJECTNOTFOUND MAKE_HRESULT(1, 0x878, 0x0106)
#define DIERR_READONLY MAKE_HRESULT(1, 0x878, 0x0107)
#define DIERR_REPORTFULL MAKE_HRESULT(1, 0x878, 0x0108)
#define DIERR_UNPLUGGED MAKE_HRESULT(1, 0x878, 0x0109)

#endif /* BW1_COMPAT_DINPUT_H */
