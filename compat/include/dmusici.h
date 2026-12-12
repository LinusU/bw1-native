/* DirectMusic (DX7 era) interfaces and types, written from the API reference. Only what the
 * decomp uses is declared. Interfaces keep the real vtable order; methods nothing calls are
 * kept as placeholder slots where they precede a used method. Declarations only; GUIDs are
 * external (see DEFINE_GUID in objbase.h). */
#ifndef BW1_COMPAT_DMUSICI_H
#define BW1_COMPAT_DMUSICI_H

#include "objbase.h"
#include "winbase_compat.h" /* FILETIME, MAX_PATH */
#include "dsound.h"         /* LPDIRECTSOUND, IDirectSoundBuffer */
#include "dmksctrl.h"

#ifndef REFERENCE_TIME_DEFINED
#define REFERENCE_TIME_DEFINED
typedef LONGLONG REFERENCE_TIME;
#endif
typedef LONG MUSIC_TIME;

/* COM plumbing the shared compat headers lack (guarded so they can move there later). */
#ifndef STDMETHODIMP
#define STDMETHODIMP HRESULT STDMETHODCALLTYPE
#endif
#ifndef STDMETHODIMP_
#define STDMETHODIMP_(type) type STDMETHODCALLTYPE
#endif
#ifndef BW1_IID_IUNKNOWN_DECLARED
#define BW1_IID_IUNKNOWN_DECLARED
DEFINE_GUID(IID_IUnknown, 0x00000000, 0x0000, 0x0000, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46);
#endif

/* --- GUIDs ----------------------------------------------------------------------------------- */
DEFINE_GUID(CLSID_DirectMusic, 0x636b9f10, 0x0c7d, 0x11d1, 0x95, 0xb2, 0x00, 0x20, 0xaf, 0xdc, 0x74, 0x21);
DEFINE_GUID(CLSID_DirectMusicPerformance, 0xd2ac2881, 0xb39b, 0x11d1, 0x87, 0x04, 0x00, 0x60, 0x08, 0x93, 0xb1, 0xbd);
DEFINE_GUID(CLSID_DirectMusicSegment, 0xd2ac2882, 0xb39b, 0x11d1, 0x87, 0x04, 0x00, 0x60, 0x08, 0x93, 0xb1, 0xbd);
DEFINE_GUID(CLSID_DirectMusicGraph, 0xd2ac2884, 0xb39b, 0x11d1, 0x87, 0x04, 0x00, 0x60, 0x08, 0x93, 0xb1, 0xbd);
DEFINE_GUID(CLSID_DirectMusicLoader, 0xd2ac2892, 0xb39b, 0x11d1, 0x87, 0x04, 0x00, 0x60, 0x08, 0x93, 0xb1, 0xbd);
DEFINE_GUID(CLSID_DirectMusicSynth, 0x58c2b4d0, 0x46e7, 0x11d1, 0x89, 0xac, 0x00, 0xa0, 0xc9, 0x05, 0x41, 0x29);

DEFINE_GUID(IID_IDirectMusic, 0x6536115a, 0x7b2d, 0x11d2, 0xba, 0x18, 0x00, 0x00, 0xf8, 0x75, 0xac, 0x12);
DEFINE_GUID(IID_IDirectMusicPort, 0x08f2d8c9, 0x37c2, 0x11d2, 0xb9, 0xf9, 0x00, 0x00, 0xf8, 0x75, 0xac, 0x12);
DEFINE_GUID(IID_IDirectMusicPerformance, 0x07d43d03, 0x6523, 0x11d2, 0x87, 0x1d, 0x00, 0x60, 0x08, 0x93, 0xb1, 0xbd);
DEFINE_GUID(IID_IDirectMusicSegment, 0xf96029a2, 0x4282, 0x11d2, 0x87, 0x17, 0x00, 0x60, 0x08, 0x93, 0xb1, 0xbd);
DEFINE_GUID(IID_IDirectMusicLoader, 0x2ffaaca2, 0x5dca, 0x11d2, 0xaf, 0xa6, 0x00, 0xaa, 0x00, 0x24, 0xd8, 0xb6);
DEFINE_GUID(IID_IDirectMusicGraph, 0x2befc277, 0x5497, 0x11d2, 0xbc, 0xcb, 0x00, 0xa0, 0xc9, 0x22, 0xe6, 0xeb);
DEFINE_GUID(IID_IDirectMusicTool, 0xd2ac28ba, 0xb39b, 0x11d1, 0x87, 0x04, 0x00, 0x60, 0x08, 0x93, 0xb1, 0xbd);

DEFINE_GUID(GUID_DirectMusicAllTypes, 0xd2ac2893, 0xb39b, 0x11d1, 0x87, 0x04, 0x00, 0x60, 0x08, 0x93, 0xb1, 0xbd);
DEFINE_GUID(GUID_PerfAutoDownload, 0xfb09565b, 0x3631, 0x11d2, 0xbc, 0xb8, 0x00, 0xa0, 0xc9, 0x22, 0xe6, 0xeb);
DEFINE_GUID(GUID_PerfMasterTempo, 0xd2ac28b0, 0xb39b, 0x11d1, 0x87, 0x04, 0x00, 0x60, 0x08, 0x93, 0xb1, 0xbd);
DEFINE_GUID(GUID_Unload, 0xd2ac28a8, 0xb39b, 0x11d1, 0x87, 0x04, 0x00, 0x60, 0x08, 0x93, 0xb1, 0xbd);
DEFINE_GUID(GUID_DMUS_PROP_WavesReverb, 0x04cb5622, 0x32e5, 0x11d2, 0xaf, 0xa6, 0x00, 0xaa, 0x00, 0x24, 0xd8, 0xb6);

/* --- Success codes --------------------------------------------------------------------------- */
#define DMUS_S_REQUEUE MAKE_HRESULT(0, 0x878, 0x10)
#define DMUS_S_FREE MAKE_HRESULT(0, 0x878, 0x20)

/* --- Constants ------------------------------------------------------------------------------- */
#define DMUS_PORTPARAMS_VOICES 0x00000001
#define DMUS_PORTPARAMS_CHANNELGROUPS 0x00000002
#define DMUS_PORTPARAMS_AUDIOCHANNELS 0x00000004
#define DMUS_PORTPARAMS_SAMPLERATE 0x00000008
#define DMUS_PORTPARAMS_EFFECTS 0x00000020
#define DMUS_PORTPARAMS_SHARE 0x00000040

#define DMUS_EFFECT_NONE 0x00000000
#define DMUS_EFFECT_REVERB 0x00000001
#define DMUS_EFFECT_CHORUS 0x00000002

#define DMUS_SEGF_REFTIME (1 << 6)
#define DMUS_SEGF_SECONDARY (1 << 7)
#define DMUS_SEGF_QUEUE (1 << 8)
#define DMUS_SEGF_CONTROL (1 << 9)
#define DMUS_SEGF_AFTERPREPARETIME (1 << 10)
#define DMUS_SEGF_GRID (1 << 11)
#define DMUS_SEGF_BEAT (1 << 12)
#define DMUS_SEGF_MEASURE (1 << 13)
#define DMUS_SEGF_DEFAULT (1 << 14)
#define DMUS_SEGF_NOINVALIDATE (1 << 15)

#define DMUS_OBJ_OBJECT (1 << 0)
#define DMUS_OBJ_CLASS (1 << 1)
#define DMUS_OBJ_NAME (1 << 2)
#define DMUS_OBJ_CATEGORY (1 << 3)
#define DMUS_OBJ_FILENAME (1 << 4)
#define DMUS_OBJ_FULLPATH (1 << 5)
#define DMUS_OBJ_URL (1 << 6)
#define DMUS_OBJ_VERSION (1 << 7)
#define DMUS_OBJ_DATE (1 << 8)
#define DMUS_OBJ_LOADED (1 << 9)
#define DMUS_OBJ_MEMORY (1 << 10)

#define DMUS_PMSGF_REFTIME (1 << 0)
#define DMUS_PMSGF_MUSICTIME (1 << 1)
#define DMUS_PMSGF_TOOL_IMMEDIATE (1 << 2)
#define DMUS_PMSGF_TOOL_QUEUE (1 << 3)
#define DMUS_PMSGF_TOOL_ATTIME (1 << 4)
#define DMUS_PMSGF_TOOL_FLUSH (1 << 5)
#define DMUS_PMSGF_LOCKTOREFTIME (1 << 6)

#define DMUS_PMSGT_MIDI 0
#define DMUS_PMSGT_NOTE 1
#define DMUS_PMSGT_SYSEX 2
#define DMUS_PMSGT_NOTIFICATION 3
#define DMUS_PMSGT_TEMPO 4
#define DMUS_PMSGT_CURVE 5
#define DMUS_PMSGT_TIMESIG 6
#define DMUS_PMSGT_PATCH 7
#define DMUS_PMSGT_TRANSPOSE 8
#define DMUS_PMSGT_CHANNEL_PRIORITY 9
#define DMUS_PMSGT_STOP 10
#define DMUS_PMSGT_DIRTY 11
#define DMUS_PMSGT_USER 255

#define DMUS_DELIVER_IMMEDIATE 1
#define DMUS_DELIVER_QUEUE 2
#define DMUS_DELIVER_ATTIME 3

/* --- Structures ------------------------------------------------------------------------------ */
struct IDirectMusicTool;
struct IDirectMusicGraph;

typedef struct _DMUS_PMSG
{
	DWORD            dwSize;
	REFERENCE_TIME   rtTime;
	MUSIC_TIME       mtTime;
	DWORD            dwFlags;
	DWORD            dwPChannel;
	DWORD            dwVirtualTrackID;
	IDirectMusicTool*  pTool;
	IDirectMusicGraph* pGraph;
	DWORD            dwType;
	DWORD            dwVoiceID;
	DWORD            dwGroupID;
	IUnknown*        punkUser;
} DMUS_PMSG, *LPDMUS_PMSG;

typedef struct _DMUS_MIDI_PMSG
{
	/* Common PMSG header (same layout as DMUS_PMSG). */
	DWORD            dwSize;
	REFERENCE_TIME   rtTime;
	MUSIC_TIME       mtTime;
	DWORD            dwFlags;
	DWORD            dwPChannel;
	DWORD            dwVirtualTrackID;
	IDirectMusicTool*  pTool;
	IDirectMusicGraph* pGraph;
	DWORD            dwType;
	DWORD            dwVoiceID;
	DWORD            dwGroupID;
	IUnknown*        punkUser;
	BYTE             bStatus;
	BYTE             bByte1;
	BYTE             bByte2;
	BYTE             bPad[1];
} DMUS_MIDI_PMSG, *LPDMUS_MIDI_PMSG;

typedef struct _DMUS_PORTPARAMS
{
	DWORD dwSize;
	DWORD dwValidParams;
	DWORD dwVoices;
	DWORD dwChannelGroups;
	DWORD dwAudioChannels;
	DWORD dwSampleRate;
	DWORD dwEffectFlags;
	BOOL  fShare;
} DMUS_PORTPARAMS, *LPDMUS_PORTPARAMS;

typedef struct _DMUS_WAVES_REVERB_PARAMS
{
	float fInGain;
	float fReverbMix;
	float fReverbTime;
	float fHighFreqRTRatio;
} DMUS_WAVES_REVERB_PARAMS, *LPDMUS_WAVES_REVERB_PARAMS;

typedef struct _DMUS_VERSION
{
	DWORD dwVersionMS;
	DWORD dwVersionLS;
} DMUS_VERSION, *LPDMUS_VERSION;

typedef struct _DMUS_OBJECTDESC
{
	DWORD         dwSize;
	DWORD         dwValidData;
	GUID          guidObject;
	GUID          guidClass;
	FILETIME      ftDate;
	DMUS_VERSION  vVersion;
	WCHAR         wszName[64];
	WCHAR         wszCategory[64];
	WCHAR         wszFileName[MAX_PATH];
	LONGLONG      llMemLength;
	BYTE*         pbMemData;
} DMUS_OBJECTDESC, *LPDMUS_OBJECTDESC;

/* --- Interfaces ------------------------------------------------------------------------------ */
struct IDirectMusic;
struct IDirectMusicPort;
struct IDirectMusicLoader;
struct IDirectMusicPerformance;
struct IDirectMusicSegment;
struct IDirectMusicSegmentState;

typedef struct IDirectMusicSegmentState IDirectMusicSegmentState;

/* Slots we never call are declared with this macro so the vtable order stays real. */
#define BW1_DM_UNUSED_SLOT(n) STDMETHOD(Unused##n)(THIS) PURE

DECLARE_INTERFACE_(IDirectMusicTool, IUnknown)
{
	STDMETHOD(QueryInterface)(THIS_ REFIID riid, LPVOID* ppvObj) PURE;
	STDMETHOD_(ULONG, AddRef)(THIS) PURE;
	STDMETHOD_(ULONG, Release)(THIS) PURE;
	STDMETHOD(Init)(THIS_ IDirectMusicGraph* pGraph) PURE;
	STDMETHOD(GetMsgDeliveryType)(THIS_ DWORD* pdwDeliveryType) PURE;
	STDMETHOD(GetMediaTypeArraySize)(THIS_ DWORD* pdwNumElements) PURE;
	STDMETHOD(GetMediaTypes)(THIS_ DWORD** padwMediaTypes, DWORD dwNumElements) PURE;
	STDMETHOD(ProcessPMsg)(THIS_ IDirectMusicPerformance* pPerf, DMUS_PMSG* pPMSG) PURE;
	STDMETHOD(Flush)(THIS_ IDirectMusicPerformance* pPerf, DMUS_PMSG* pPMSG, REFERENCE_TIME rtTime) PURE;
};

DECLARE_INTERFACE_(IDirectMusicGraph, IUnknown)
{
	STDMETHOD(QueryInterface)(THIS_ REFIID riid, LPVOID* ppvObj) PURE;
	STDMETHOD_(ULONG, AddRef)(THIS) PURE;
	STDMETHOD_(ULONG, Release)(THIS) PURE;
	STDMETHOD(StampPMsg)(THIS_ DMUS_PMSG* pPMSG) PURE;
	STDMETHOD(InsertTool)(THIS_ IDirectMusicTool* pTool, DWORD* pdwPChannels, DWORD cPChannels, LONG lIndex) PURE;
	STDMETHOD(GetTool)(THIS_ DWORD dwIndex, IDirectMusicTool** ppTool) PURE;
	STDMETHOD(RemoveTool)(THIS_ IDirectMusicTool* pTool) PURE;
};

DECLARE_INTERFACE_(IDirectMusicPort, IUnknown)
{
	STDMETHOD(QueryInterface)(THIS_ REFIID riid, LPVOID* ppvObj) PURE;
	STDMETHOD_(ULONG, AddRef)(THIS) PURE;
	STDMETHOD_(ULONG, Release)(THIS) PURE;
	BW1_DM_UNUSED_SLOT(PlayBuffer);
	BW1_DM_UNUSED_SLOT(SetReadNotificationHandle);
	BW1_DM_UNUSED_SLOT(Read);
	BW1_DM_UNUSED_SLOT(DownloadInstrument);
	BW1_DM_UNUSED_SLOT(UnloadInstrument);
	BW1_DM_UNUSED_SLOT(GetLatencyClock);
	BW1_DM_UNUSED_SLOT(GetRunningStats);
	BW1_DM_UNUSED_SLOT(Compact);
	BW1_DM_UNUSED_SLOT(GetCaps);
	BW1_DM_UNUSED_SLOT(DeviceIoControl);
	BW1_DM_UNUSED_SLOT(SetNumChannelGroups);
	BW1_DM_UNUSED_SLOT(GetNumChannelGroups);
	BW1_DM_UNUSED_SLOT(Activate);
	BW1_DM_UNUSED_SLOT(SetChannelPriority);
	BW1_DM_UNUSED_SLOT(GetChannelPriority);
	STDMETHOD(SetDirectSound)(THIS_ LPDIRECTSOUND pDirectSound, IDirectSoundBuffer* pDirectSoundBuffer) PURE;
	STDMETHOD(GetFormat)(THIS_ WAVEFORMATEX* pWaveFormatEx, DWORD* pdwWaveFormatExSize, DWORD* pdwBufferSize) PURE;
};

DECLARE_INTERFACE_(IDirectMusic, IUnknown)
{
	STDMETHOD(QueryInterface)(THIS_ REFIID riid, LPVOID* ppvObj) PURE;
	STDMETHOD_(ULONG, AddRef)(THIS) PURE;
	STDMETHOD_(ULONG, Release)(THIS) PURE;
	BW1_DM_UNUSED_SLOT(EnumPort);
	BW1_DM_UNUSED_SLOT(CreateMusicBuffer);
	STDMETHOD(CreatePort)(THIS_ REFCLSID rclsidPort, DMUS_PORTPARAMS* pPortParams, IDirectMusicPort** ppPort,
	                      IUnknown* pUnkOuter) PURE;
	BW1_DM_UNUSED_SLOT(EnumMasterClock);
	BW1_DM_UNUSED_SLOT(GetMasterClock);
	BW1_DM_UNUSED_SLOT(SetMasterClock);
	STDMETHOD(Activate)(THIS_ BOOL fEnable) PURE;
	BW1_DM_UNUSED_SLOT(GetDefaultPort);
	STDMETHOD(SetDirectSound)(THIS_ LPDIRECTSOUND pDirectSound, HWND hWnd) PURE;
};

DECLARE_INTERFACE_(IDirectMusicLoader, IUnknown)
{
	STDMETHOD(QueryInterface)(THIS_ REFIID riid, LPVOID* ppvObj) PURE;
	STDMETHOD_(ULONG, AddRef)(THIS) PURE;
	STDMETHOD_(ULONG, Release)(THIS) PURE;
	STDMETHOD(GetObject)(THIS_ DMUS_OBJECTDESC* pDesc, REFIID riid, LPVOID* ppv) PURE;
	BW1_DM_UNUSED_SLOT(SetObject);
	STDMETHOD(SetSearchDirectory)(THIS_ REFGUID rguidClass, WCHAR* pwzPath, BOOL fClear) PURE;
	BW1_DM_UNUSED_SLOT(ScanDirectory);
	BW1_DM_UNUSED_SLOT(CacheObject);
	BW1_DM_UNUSED_SLOT(ReleaseObject);
	BW1_DM_UNUSED_SLOT(ClearCache);
	BW1_DM_UNUSED_SLOT(EnableCache);
	BW1_DM_UNUSED_SLOT(EnumObject);
};

DECLARE_INTERFACE_(IDirectMusicSegment, IUnknown)
{
	STDMETHOD(QueryInterface)(THIS_ REFIID riid, LPVOID* ppvObj) PURE;
	STDMETHOD_(ULONG, AddRef)(THIS) PURE;
	STDMETHOD_(ULONG, Release)(THIS) PURE;
	BW1_DM_UNUSED_SLOT(GetLength);
	BW1_DM_UNUSED_SLOT(SetLength);
	BW1_DM_UNUSED_SLOT(GetRepeats);
	STDMETHOD(SetRepeats)(THIS_ DWORD dwRepeats) PURE;
	BW1_DM_UNUSED_SLOT(GetDefaultResolution);
	BW1_DM_UNUSED_SLOT(SetDefaultResolution);
	BW1_DM_UNUSED_SLOT(GetTrack);
	BW1_DM_UNUSED_SLOT(GetTrackGroup);
	BW1_DM_UNUSED_SLOT(InsertTrack);
	BW1_DM_UNUSED_SLOT(RemoveTrack);
	BW1_DM_UNUSED_SLOT(InitPlay);
	BW1_DM_UNUSED_SLOT(GetGraph);
	BW1_DM_UNUSED_SLOT(SetGraph);
	BW1_DM_UNUSED_SLOT(AddNotificationType);
	BW1_DM_UNUSED_SLOT(RemoveNotificationType);
	BW1_DM_UNUSED_SLOT(GetParam);
	STDMETHOD(SetParam)(THIS_ REFGUID rguidType, DWORD dwGroupBits, DWORD dwIndex, MUSIC_TIME mtTime, void* pParam) PURE;
	BW1_DM_UNUSED_SLOT(Clone);
	BW1_DM_UNUSED_SLOT(SetStartPoint);
	BW1_DM_UNUSED_SLOT(GetStartPoint);
	STDMETHOD(SetLoopPoints)(THIS_ MUSIC_TIME mtStart, MUSIC_TIME mtEnd) PURE;
};

DECLARE_INTERFACE_(IDirectMusicPerformance, IUnknown)
{
	STDMETHOD(QueryInterface)(THIS_ REFIID riid, LPVOID* ppvObj) PURE;
	STDMETHOD_(ULONG, AddRef)(THIS) PURE;
	STDMETHOD_(ULONG, Release)(THIS) PURE;
	STDMETHOD(Init)(THIS_ IDirectMusic** ppDirectMusic, LPDIRECTSOUND pDirectSound, HWND hWnd) PURE;
	STDMETHOD(PlaySegment)(THIS_ IDirectMusicSegment* pSegment, DWORD dwFlags, LONGLONG i64StartTime,
	                       IDirectMusicSegmentState** ppSegmentState) PURE;
	STDMETHOD(Stop)(THIS_ IDirectMusicSegment* pSegment, IDirectMusicSegmentState* pSegmentState, MUSIC_TIME mtTime,
	                DWORD dwFlags) PURE;
	BW1_DM_UNUSED_SLOT(GetSegmentState);
	BW1_DM_UNUSED_SLOT(SetPrepareTime);
	BW1_DM_UNUSED_SLOT(GetPrepareTime);
	BW1_DM_UNUSED_SLOT(SetBumperLength);
	BW1_DM_UNUSED_SLOT(GetBumperLength);
	STDMETHOD(SendPMsg)(THIS_ DMUS_PMSG* pPMSG) PURE;
	BW1_DM_UNUSED_SLOT(MusicToReferenceTime);
	BW1_DM_UNUSED_SLOT(ReferenceToMusicTime);
	BW1_DM_UNUSED_SLOT(IsPlaying);
	STDMETHOD(GetTime)(THIS_ REFERENCE_TIME* prtNow, MUSIC_TIME* pmtNow) PURE;
	STDMETHOD(AllocPMsg)(THIS_ ULONG cb, DMUS_PMSG** ppPMSG) PURE;
	BW1_DM_UNUSED_SLOT(FreePMsg);
	BW1_DM_UNUSED_SLOT(GetGraph);
	STDMETHOD(SetGraph)(THIS_ IDirectMusicGraph* pGraph) PURE;
	BW1_DM_UNUSED_SLOT(SetNotificationHandle);
	BW1_DM_UNUSED_SLOT(GetNotificationPMsg);
	BW1_DM_UNUSED_SLOT(AddNotificationType);
	BW1_DM_UNUSED_SLOT(RemoveNotificationType);
	STDMETHOD(AddPort)(THIS_ IDirectMusicPort* pPort) PURE;
	BW1_DM_UNUSED_SLOT(RemovePort);
	STDMETHOD(AssignPChannelBlock)(THIS_ DWORD dwBlockNum, IDirectMusicPort* pPort, DWORD dwGroup) PURE;
	BW1_DM_UNUSED_SLOT(AssignPChannel);
	BW1_DM_UNUSED_SLOT(PChannelInfo);
	BW1_DM_UNUSED_SLOT(DownloadInstrument);
	BW1_DM_UNUSED_SLOT(Invalidate);
	BW1_DM_UNUSED_SLOT(GetParam);
	BW1_DM_UNUSED_SLOT(SetParam);
	BW1_DM_UNUSED_SLOT(GetGlobalParam);
	STDMETHOD(SetGlobalParam)(THIS_ REFGUID rguidType, void* pParam, DWORD dwSize) PURE;
	BW1_DM_UNUSED_SLOT(GetLatencyTime);
	BW1_DM_UNUSED_SLOT(GetQueueTime);
	BW1_DM_UNUSED_SLOT(AdjustTime);
	STDMETHOD(CloseDown)(THIS) PURE;
};

typedef IDirectMusic* LPDIRECTMUSIC;
typedef IDirectMusicPort* LPDIRECTMUSICPORT;
typedef IDirectMusicLoader* LPDIRECTMUSICLOADER;
typedef IDirectMusicPerformance* LPDIRECTMUSICPERFORMANCE;
typedef IDirectMusicSegment* LPDIRECTMUSICSEGMENT;
typedef IDirectMusicGraph* LPDIRECTMUSICGRAPH;
typedef IDirectMusicTool* LPDIRECTMUSICTOOL;

#undef BW1_DM_UNUSED_SLOT

#endif /* BW1_COMPAT_DMUSICI_H */
