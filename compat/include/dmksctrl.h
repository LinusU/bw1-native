/* IKsControl and the kernel-streaming property structures, written from the API reference.
 * Only what the DirectMusic port code needs; the decomp does not ship this header.
 * Declarations only; GUIDs are external (see DEFINE_GUID in objbase.h). */
#ifndef BW1_COMPAT_DMKSCTRL_H
#define BW1_COMPAT_DMKSCTRL_H

#include "objbase.h"

#ifndef KSPROPERTY_TYPE_GET
#define KSPROPERTY_TYPE_GET 0x00000001
#define KSPROPERTY_TYPE_SET 0x00000002
#endif

#ifndef BW1_KSPROPERTY_DEFINED
#define BW1_KSPROPERTY_DEFINED
typedef struct
{
	GUID  Set;
	ULONG Id;
	ULONG Flags;
} KSIDENTIFIER, *PKSIDENTIFIER;

typedef KSIDENTIFIER KSPROPERTY, *PKSPROPERTY;
typedef KSIDENTIFIER KSMETHOD, *PKSMETHOD;
typedef KSIDENTIFIER KSEVENT, *PKSEVENT;
#endif

DEFINE_GUID(IID_IKsControl, 0x28F54685, 0x06FD, 0x11D2, 0xB2, 0x7A, 0x00, 0xA0, 0xC9, 0x22, 0x31, 0x96);

#ifndef BW1_IKSCONTROL_DEFINED
#define BW1_IKSCONTROL_DEFINED
DECLARE_INTERFACE_(IKsControl, IUnknown)
{
	STDMETHOD(QueryInterface)(THIS_ REFIID riid, LPVOID* ppvObj) PURE;
	STDMETHOD_(ULONG, AddRef)(THIS) PURE;
	STDMETHOD_(ULONG, Release)(THIS) PURE;
	STDMETHOD(KsProperty)(THIS_ PKSPROPERTY Property, ULONG PropertyLength, LPVOID PropertyData, ULONG DataLength,
	                      ULONG* BytesReturned) PURE;
	STDMETHOD(KsMethod)(THIS_ PKSMETHOD Method, ULONG MethodLength, LPVOID MethodData, ULONG DataLength,
	                    ULONG* BytesReturned) PURE;
	STDMETHOD(KsEvent)(THIS_ PKSEVENT Event, ULONG EventLength, LPVOID EventData, ULONG DataLength,
	                   ULONG* BytesReturned) PURE;
};
typedef IKsControl* PIKSCONTROL;
#endif

#endif /* BW1_COMPAT_DMKSCTRL_H */
