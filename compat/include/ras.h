/* Remote Access Service (ras.h): connection and device enumeration structures. The decomp loads
 * the functions with GetProcAddress, so only the structures and names it uses are declared. */
#ifndef BW1_COMPAT_RAS_H
#define BW1_COMPAT_RAS_H

#include "windows.h"

#define RAS_MaxDeviceType 16
#define RAS_MaxDeviceName 128
#define RAS_MaxEntryName 256
#define RAS_MaxPhoneNumber 128
#define RASDT_Modem "modem"

typedef HANDLE HRASCONN;

typedef struct RASCONNA
{
	DWORD    dwSize;
	HRASCONN hrasconn;
	char     szEntryName[RAS_MaxEntryName + 1];
	char     szDeviceType[RAS_MaxDeviceType + 1];
	char     szDeviceName[RAS_MaxDeviceName + 1];
	char     szPhonebook[261];
	DWORD    dwSubEntry;
} RASCONNA, *LPRASCONNA;
typedef RASCONNA RASCONN;
typedef LPRASCONNA LPRASCONN;

typedef struct RASDEVINFOA
{
	DWORD dwSize;
	char  szDeviceType[RAS_MaxDeviceType + 1];
	char  szDeviceName[RAS_MaxDeviceName + 1];
} RASDEVINFOA, *LPRASDEVINFOA;
typedef RASDEVINFOA RASDEVINFO;
typedef LPRASDEVINFOA LPRASDEVINFO;

typedef DWORD(APIENTRY* RASENUMCONNECTIONS)(LPRASCONN, LPDWORD, LPDWORD);
typedef DWORD(APIENTRY* RASENUMDEVICES)(LPRASDEVINFO, LPDWORD, LPDWORD);

#endif /* BW1_COMPAT_RAS_H */
