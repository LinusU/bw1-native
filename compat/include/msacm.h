/* Audio Compression Manager (msacm.h): the stream conversion calls the decoder uses. */
#ifndef BW1_COMPAT_MSACM_H
#define BW1_COMPAT_MSACM_H

#include "windows.h"
#include "mmreg.h"

#define ACM_STREAMOPENF_NONREALTIME 0x00000002u

typedef struct ACMSTREAMHEADER
{
	DWORD cbStruct;
	DWORD fdwStatus;
	DWORD_PTR dwUser;
	LPBYTE pbSrc;
	DWORD cbSrcLength;
	DWORD cbSrcLengthUsed;
	DWORD_PTR dwSrcUser;
	LPBYTE pbDst;
	DWORD cbDstLength;
	DWORD cbDstLengthUsed;
	DWORD_PTR dwDstUser;
	DWORD reserved[10];
} ACMSTREAMHEADER, *PACMSTREAMHEADER, *LPACMSTREAMHEADER;

typedef HANDLE HACMSTREAM;
typedef HANDLE HACMDRIVER;

#ifdef __cplusplus
extern "C" {
#endif

MMRESULT acmStreamOpen(HACMSTREAM* stream, HACMDRIVER driver, LPWAVEFORMATEX source, LPWAVEFORMATEX destination,
                       void* filter, DWORD_PTR callback, DWORD_PTR instance, DWORD open_flags);
MMRESULT acmStreamClose(HACMSTREAM stream, DWORD close_flags);
MMRESULT acmStreamPrepareHeader(HACMSTREAM stream, LPACMSTREAMHEADER header, DWORD prepare_flags);
MMRESULT acmStreamConvert(HACMSTREAM stream, LPACMSTREAMHEADER header, DWORD convert_flags);

#ifdef __cplusplus
}
#endif

#endif /* BW1_COMPAT_MSACM_H */
