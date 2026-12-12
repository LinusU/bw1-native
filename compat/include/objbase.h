/* COM base: IUnknown, interface declaration macros, GUID definition macros and the
 * CoXxx entry points the DirectX headers need. Only declarations; the implementations live
 * in compat/src (or are not needed at all on the native port). */
#ifndef BW1_COMPAT_OBJBASE_H
#define BW1_COMPAT_OBJBASE_H

#include <string.h> /* memcmp, used by the GUID comparison operators in bw1_compat_base.h */
#include "bw1_compat_base.h"

#ifndef MAKE_HRESULT
#define SEVERITY_ERROR 1
#define SEVERITY_SUCCESS 0
#define MAKE_HRESULT(sev, fac, code) \
	((HRESULT)(((uint32_t)(sev) << 31) | ((uint32_t)(fac) << 16) | ((uint32_t)(code))))
#endif

#ifndef S_OK
#define S_OK ((HRESULT)0x00000000L)
#define S_FALSE ((HRESULT)0x00000001L)
#define E_NOTIMPL ((HRESULT)0x80004001L)
#define E_NOINTERFACE ((HRESULT)0x80004002L)
#define E_POINTER ((HRESULT)0x80004003L)
#define E_ABORT ((HRESULT)0x80004004L)
#define E_FAIL ((HRESULT)0x80004005L)
#define E_UNEXPECTED ((HRESULT)0x8000FFFFL)
#define E_OUTOFMEMORY ((HRESULT)0x8007000EL)
#define E_INVALIDARG ((HRESULT)0x80070057L)
#endif

/* --- Interface declaration macros (SDK-compatible C++ forms) ------------------------------- */

#define interface struct
#define MIDL_INTERFACE(x) struct
#define EXTERN_C BW1_EXTERN_C

#define DECLARE_INTERFACE(iface) struct iface
#define DECLARE_INTERFACE_(iface, baseiface) struct iface : public baseiface
#define DECLARE_INTERFACE_IID_(iface, baseiface, iid) struct iface : public baseiface

#define STDMETHOD(method) virtual HRESULT STDMETHODCALLTYPE method
#define STDMETHOD_(type, method) virtual type STDMETHODCALLTYPE method
#define STDMETHODV(method) virtual HRESULT STDMETHODVCALLTYPE method
#define STDMETHODV_(type, method) virtual type STDMETHODVCALLTYPE method
#define IFACEMETHOD(method) virtual HRESULT STDMETHODCALLTYPE method
#define IFACEMETHOD_(type, method) virtual type STDMETHODCALLTYPE method
#define PURE = 0
#define THIS void
#define THIS_

/* --- GUIDs ----------------------------------------------------------------------------------- */

/* DEFINE_GUID declares an external GUID in every translation unit. Exactly one unit must
 * define INITGUID before its first include of a header that uses DEFINE_GUID to get the storage. */
#ifdef INITGUID
#define DEFINE_GUID(name, l, w1, w2, b1, b2, b3, b4, b5, b6, b7, b8) \
	BW1_EXTERN_C const GUID name = {l, w1, w2, {b1, b2, b3, b4, b5, b6, b7, b8}}
#else
#define DEFINE_GUID(name, l, w1, w2, b1, b2, b3, b4, b5, b6, b7, b8) \
	BW1_EXTERN_C const GUID name
#endif

#define DEFINE_OLEGUID(name, l, w1, w2) DEFINE_GUID(name, l, w1, w2, 0xC0, 0, 0, 0, 0, 0, 0, 0x46)

#ifdef __cplusplus
#define BW1_GUID_FROM_INT(n) (*(const GUID*)(UINT_PTR)(n))
#else
#define BW1_GUID_FROM_INT(n) ((REFGUID)(UINT_PTR)(n))
#endif

/* --- IUnknown -------------------------------------------------------------------------------- */

#ifndef BW1_IUNKNOWN_DEFINED
#define BW1_IUNKNOWN_DEFINED
DECLARE_INTERFACE(IUnknown)
{
	STDMETHOD(QueryInterface)(THIS_ REFIID riid, LPVOID* ppvObject) PURE;
	STDMETHOD_(ULONG, AddRef)(THIS) PURE;
	STDMETHOD_(ULONG, Release)(THIS) PURE;
};
typedef IUnknown* LPUNKNOWN;
#endif

#define IUnknown_QueryInterface(p, a, b) (p)->QueryInterface(a, b)
#define IUnknown_AddRef(p) (p)->AddRef()
#define IUnknown_Release(p) (p)->Release()

/* --- Class contexts and apartment flags ------------------------------------------------------- */

#define CLSCTX_INPROC_SERVER 0x1
#define CLSCTX_INPROC_HANDLER 0x2
#define CLSCTX_LOCAL_SERVER 0x4
#define CLSCTX_INPROC_SERVER16 0x8
#define CLSCTX_REMOTE_SERVER 0x10
#define CLSCTX_INPROC_HANDLER16 0x20
#define CLSCTX_INPROC (CLSCTX_INPROC_SERVER | CLSCTX_INPROC_HANDLER)
#define CLSCTX_ALL (CLSCTX_INPROC_SERVER | CLSCTX_INPROC_HANDLER | CLSCTX_LOCAL_SERVER | CLSCTX_REMOTE_SERVER)

/* Returned by CoCreateInstance for a class that is not registered (the native port has no COM
 * servers, so every class is unregistered). */
#define REGDB_E_CLASSNOTREG ((HRESULT)0x80040154L)

#define COINIT_MULTITHREADED 0x0
#define COINIT_APARTMENTTHREADED 0x2
#define COINIT_DISABLE_OLE1DDE 0x4
#define COINIT_SPEED_OVER_MEMORY 0x8

/* --- Entry points ---------------------------------------------------------------------------- */

#define WINOLEAPI BW1_EXTERN_C HRESULT STDAPICALLTYPE
#define WINOLEAPI_(type) BW1_EXTERN_C type STDAPICALLTYPE

WINOLEAPI CoInitialize(LPVOID pvReserved);
WINOLEAPI CoInitializeEx(LPVOID pvReserved, DWORD dwCoInit);
WINOLEAPI_(void) CoUninitialize(void);
WINOLEAPI CoCreateInstance(REFCLSID rclsid, LPUNKNOWN pUnkOuter, DWORD dwClsContext, REFIID riid, LPVOID* ppv);
WINOLEAPI_(LPVOID) CoTaskMemAlloc(SIZE_T cb);
WINOLEAPI_(void) CoTaskMemFree(LPVOID pv);

struct _FILETIME;
WINOLEAPI_(BOOL) CoFileTimeToDosDateTime(const struct _FILETIME* file_time, WORD* dos_date, WORD* dos_time);

#endif /* BW1_COMPAT_OBJBASE_H */
