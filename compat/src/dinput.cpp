// DirectInput on SDL: the system mouse. The game (LHMouse) creates GUID_SysMouse, selects c_dfDIMouse and
// polls GetDeviceState for relative movement; button and position input comes through window messages.
#include "user32_internal.h"

#include <dinput.h>

// Defined with the other GUIDs (guids.cpp); only dmusici.h declares it.
BW1_EXTERN_C const IID IID_IUnknown;

namespace
{
using namespace bw1::user32;

// The mouse data format (DX3 DIMOUSESTATE): X, Y and an optional wheel axis, then the buttons.
const DIOBJECTDATAFORMAT kMouseObjects[] = {
	{&GUID_XAxis, offsetof(DIMOUSESTATE, lX), DIDFT_AXIS | DIDFT_ANYINSTANCE, 0},
	{&GUID_YAxis, offsetof(DIMOUSESTATE, lY), DIDFT_AXIS | DIDFT_ANYINSTANCE, 0},
	{&GUID_ZAxis, offsetof(DIMOUSESTATE, lZ), DIDFT_OPTIONAL | DIDFT_AXIS | DIDFT_ANYINSTANCE, 0},
	{nullptr, offsetof(DIMOUSESTATE, rgbButtons) + 0, DIDFT_BUTTON | DIDFT_ANYINSTANCE, 0},
	{nullptr, offsetof(DIMOUSESTATE, rgbButtons) + 1, DIDFT_BUTTON | DIDFT_ANYINSTANCE, 0},
	{nullptr, offsetof(DIMOUSESTATE, rgbButtons) + 2, DIDFT_BUTTON | DIDFT_ANYINSTANCE, 0},
	{nullptr, offsetof(DIMOUSESTATE, rgbButtons) + 3, DIDFT_OPTIONAL | DIDFT_BUTTON | DIDFT_ANYINSTANCE, 0},
};

class MouseDevice final : public IDirectInputDeviceA
{
public:
	STDMETHOD(QueryInterface)(REFIID riid, LPVOID* ppvObj) override
	{
		if (riid == IID_IUnknown || riid == IID_IDirectInputDeviceA)
		{
			*ppvObj = this;
			AddRef();
			return S_OK;
		}
		*ppvObj = nullptr;
		return E_NOINTERFACE;
	}
	STDMETHOD_(ULONG, AddRef)() override { return ++refs_; }
	STDMETHOD_(ULONG, Release)() override
	{
		ULONG refs = --refs_;
		if (refs == 0)
			delete this;
		return refs;
	}
	STDMETHOD(GetCapabilities)(LPDIDEVCAPS) override { BW1_UNIMPLEMENTED("IDirectInputDevice::GetCapabilities"); }
	STDMETHOD(EnumObjects)(LPDIENUMDEVICEOBJECTSCALLBACKA, LPVOID, DWORD) override
	{
		BW1_UNIMPLEMENTED("IDirectInputDevice::EnumObjects");
	}
	STDMETHOD(GetProperty)(REFGUID, LPDIPROPHEADER) override { BW1_UNIMPLEMENTED("IDirectInputDevice::GetProperty"); }
	STDMETHOD(SetProperty)(REFGUID rguidProp, LPCDIPROPHEADER) override
	{
		// Only buffered input has properties worth setting, and buffered input is not supported.
		if (rguidProp == DIPROP_BUFFERSIZE)
			BW1_UNIMPLEMENTED("buffered DirectInput mouse data");
		BW1_UNIMPLEMENTED("IDirectInputDevice::SetProperty");
	}
	STDMETHOD(Acquire)() override
	{
		if (!formatSet_)
			return DIERR_INVALIDPARAM; // real DirectInput requires SetDataFormat first
		if (!cooperativeSet_)
			return DIERR_NOTINITIALIZED;
		if (!AppActive())
			return DIERR_OTHERAPPHASPRIO; // DISCL_FOREGROUND: only the foreground application owns the mouse
		bool already = acquired_;
		acquired_ = true;
		return already ? S_FALSE : S_OK;
	}
	STDMETHOD(Unacquire)() override
	{
		bool was = acquired_;
		acquired_ = false;
		return was ? S_OK : S_FALSE;
	}
	STDMETHOD(GetDeviceState)(DWORD cbData, LPVOID lpvData) override
	{
		if (cbData != dataSize_ || !lpvData)
			return DIERR_INVALIDPARAM;
		memset(lpvData, 0, cbData);
		bw1::PumpSDLEvents();
		if (acquired_ && !AppActive())
			acquired_ = false; // foreground cooperative level: losing focus loses the device
		if (!acquired_)
			return DIERR_NOTACQUIRED;
		InputState& in = Input();
		auto* state = static_cast<DIMOUSESTATE*>(lpvData);
		state->lX = in.deltaX.exchange(0);
		state->lY = in.deltaY.exchange(0);
		state->lZ = in.deltaWheel.exchange(0);
		state->rgbButtons[0] = in.vkDown[VK_LBUTTON] ? 0x80 : 0;
		state->rgbButtons[1] = in.vkDown[VK_RBUTTON] ? 0x80 : 0;
		state->rgbButtons[2] = in.vkDown[VK_MBUTTON] ? 0x80 : 0;
		if (cbData >= sizeof(DIMOUSESTATE))
			state->rgbButtons[3] = in.vkDown[VK_XBUTTON1] ? 0x80 : 0;
		return DI_OK;
	}
	STDMETHOD(GetDeviceData)(DWORD, LPDIDEVICEOBJECTDATA, LPDWORD, DWORD) override
	{
		BW1_UNIMPLEMENTED("buffered DirectInput mouse data");
	}
	STDMETHOD(SetDataFormat)(LPCDIDATAFORMAT lpdf) override
	{
		if (lpdf != &c_dfDIMouse)
			BW1_UNIMPLEMENTED("a DirectInput data format other than c_dfDIMouse");
		dataSize_ = lpdf->dwDataSize;
		formatSet_ = true;
		return DI_OK;
	}
	STDMETHOD(SetEventNotification)(HANDLE) override { BW1_UNIMPLEMENTED("IDirectInputDevice::SetEventNotification"); }
	STDMETHOD(SetCooperativeLevel)(HWND hwnd, DWORD dwFlags) override
	{
		if (!(dwFlags & DISCL_NONEXCLUSIVE) || !(dwFlags & DISCL_FOREGROUND))
			BW1_UNIMPLEMENTED("DirectInput cooperative level other than non-exclusive foreground");
		(void)hwnd;
		cooperativeSet_ = true;
		return DI_OK;
	}
	STDMETHOD(GetObjectInfo)(LPDIDEVICEOBJECTINSTANCEA, DWORD, DWORD) override
	{
		BW1_UNIMPLEMENTED("IDirectInputDevice::GetObjectInfo");
	}
	STDMETHOD(GetDeviceInfo)(LPDIDEVICEINSTANCEA) override { BW1_UNIMPLEMENTED("IDirectInputDevice::GetDeviceInfo"); }
	STDMETHOD(RunControlPanel)(HWND, DWORD) override { BW1_UNIMPLEMENTED("IDirectInputDevice::RunControlPanel"); }
	STDMETHOD(Initialize)(HINSTANCE, DWORD, REFGUID) override { return DI_OK; }

private:
	ULONG refs_ = 1;
	DWORD dataSize_ = 0;
	bool formatSet_ = false;
	bool cooperativeSet_ = false;
	bool acquired_ = false;
};

class DirectInput final : public IDirectInputA
{
public:
	STDMETHOD(QueryInterface)(REFIID riid, LPVOID* ppvObj) override
	{
		if (riid == IID_IUnknown || riid == IID_IDirectInputA)
		{
			*ppvObj = this;
			AddRef();
			return S_OK;
		}
		*ppvObj = nullptr;
		return E_NOINTERFACE;
	}
	STDMETHOD_(ULONG, AddRef)() override { return ++refs_; }
	STDMETHOD_(ULONG, Release)() override
	{
		ULONG refs = --refs_;
		if (refs == 0)
			delete this;
		return refs;
	}
	STDMETHOD(CreateDevice)(REFGUID rguid, LPDIRECTINPUTDEVICEA* lplpDirectInputDevice, LPUNKNOWN pUnkOuter) override
	{
		if (pUnkOuter)
			return DIERR_NOAGGREGATION;
		if (rguid == GUID_SysKeyboard)
			BW1_UNIMPLEMENTED("DirectInput keyboard device (the game reads the keyboard through window messages)");
		if (rguid != GUID_SysMouse)
			return DIERR_DEVICENOTREG;
		*lplpDirectInputDevice = new MouseDevice();
		return DI_OK;
	}
	STDMETHOD(EnumDevices)(DWORD, LPDIENUMDEVICESCALLBACKA, LPVOID, DWORD) override
	{
		BW1_UNIMPLEMENTED("IDirectInput::EnumDevices");
	}
	STDMETHOD(GetDeviceStatus)(REFGUID) override { BW1_UNIMPLEMENTED("IDirectInput::GetDeviceStatus"); }
	STDMETHOD(RunControlPanel)(HWND, DWORD) override { BW1_UNIMPLEMENTED("IDirectInput::RunControlPanel"); }
	STDMETHOD(Initialize)(HINSTANCE, DWORD) override { return DI_OK; }

private:
	ULONG refs_ = 1;
};
} // namespace

extern "C"
{
const DIDATAFORMAT c_dfDIMouse = {sizeof(DIDATAFORMAT), sizeof(DIOBJECTDATAFORMAT), DIDF_RELAXIS,
                                  sizeof(DIMOUSESTATE), sizeof(kMouseObjects) / sizeof(kMouseObjects[0]),
                                  const_cast<LPDIOBJECTDATAFORMAT>(kMouseObjects)};

HRESULT WINAPI DirectInputCreateA(HINSTANCE hinst, DWORD dwVersion, LPVOID* ppDI, LPUNKNOWN punkOuter)
{
	(void)hinst;
	(void)dwVersion;
	if (punkOuter)
		return DIERR_NOAGGREGATION;
	bw1::user32::EnsureSDL();
	*ppDI = new DirectInput();
	return DI_OK;
}
}
