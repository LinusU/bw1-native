/* WinSock 2 declarations for the native build, layered on the BSD socket API that macOS
 * provides. SOCKET is an int, WSAGetLastError returns Windows-numbered WSA* error codes (the
 * implementation maps errno to them), and ioctlsocket takes Windows command numbers.
 * Written from the Winsock reference. Implementations live in compat/src. */
#ifndef BW1_COMPAT_WINSOCK2_H
#define BW1_COMPAT_WINSOCK2_H

#include "windows.h"

#include <errno.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <sys/time.h>
#include <sys/ioctl.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/tcp.h>

#include <unistd.h>

typedef int SOCKET;
#define INVALID_SOCKET ((SOCKET)(~0))
#define SOCKET_ERROR (-1)

#define WSADESCRIPTION_LEN 256
#define WSASYS_STATUS_LEN 128

typedef struct WSAData
{
	WORD wVersion;
	WORD wHighVersion;
	char szDescription[WSADESCRIPTION_LEN + 1];
	char szSystemStatus[WSASYS_STATUS_LEN + 1];
	unsigned short iMaxSockets;
	unsigned short iMaxUdpDg;
	char* lpVendorInfo;
} WSADATA, *LPWSADATA;

/* WSA error codes (Windows values; WSAGetLastError reports these) */
#define WSABASEERR 10000
#define WSAEINTR 10004
#define WSAEBADF 10009
#define WSAEACCES 10013
#define WSAEFAULT 10014
#define WSAEINVAL 10022
#define WSAEMFILE 10024
#define WSAEWOULDBLOCK 10035
#define WSAEINPROGRESS 10036
#define WSAEALREADY 10037
#define WSAENOTSOCK 10038
#define WSAEDESTADDRREQ 10039
#define WSAEMSGSIZE 10040
#define WSAEPROTOTYPE 10041
#define WSAENOPROTOOPT 10042
#define WSAEPROTONOSUPPORT 10043
#define WSAESOCKTNOSUPPORT 10044
#define WSAEOPNOTSUPP 10045
#define WSAEPFNOSUPPORT 10046
#define WSAEAFNOSUPPORT 10047
#define WSAEADDRINUSE 10048
#define WSAEADDRNOTAVAIL 10049
#define WSAENETDOWN 10050
#define WSAENETUNREACH 10051
#define WSAENETRESET 10052
#define WSAECONNABORTED 10053
#define WSAECONNRESET 10054
#define WSAENOBUFS 10055
#define WSAEISCONN 10056
#define WSAENOTCONN 10057
#define WSAESHUTDOWN 10058
#define WSAETOOMANYREFS 10059
#define WSAETIMEDOUT 10060
#define WSAECONNREFUSED 10061
#define WSAELOOP 10062
#define WSAENAMETOOLONG 10063
#define WSAEHOSTDOWN 10064
#define WSAEHOSTUNREACH 10065
#define WSAENOTEMPTY 10066
#define WSAEPROCLIM 10067
#define WSAEUSERS 10068
#define WSAEDQUOT 10069
#define WSAESTALE 10070
#define WSAEREMOTE 10071
#define WSAEDISCON 10101
#define WSASYSNOTREADY 10091
#define WSAVERNOTSUPPORTED 10092
#define WSANOTINITIALISED 10093
#define WSAHOST_NOT_FOUND 11001
#define WSATRY_AGAIN 11002
#define WSANO_RECOVERY 11003
#define WSANO_DATA 11004
#define WSA_INVALID_HANDLE 6
#define WSA_NOT_ENOUGH_MEMORY 8
#define WSA_INVALID_PARAMETER 87
#define WSA_OPERATION_ABORTED 995
#define WSA_IO_PENDING 997
#define WSA_IO_INCOMPLETE 996
#define WSA_WAIT_TIMEOUT 258

#define SD_RECEIVE 0
#define SD_SEND 1
#define SD_BOTH 2

#define WSA_FLAG_OVERLAPPED 0x01

typedef struct hostent HOSTENT, *PHOSTENT, *LPHOSTENT;
typedef struct sockaddr SOCKADDR, *PSOCKADDR, *LPSOCKADDR;
typedef struct sockaddr_in SOCKADDR_IN, *PSOCKADDR_IN, *LPSOCKADDR_IN;
typedef struct in_addr IN_ADDR, *PIN_ADDR, *LPIN_ADDR;
typedef struct linger LINGER, *PLINGER, *LPLINGER;

typedef HANDLE WSAEVENT;
typedef HANDLE LPWSAEVENT;

#define FD_READ 0x01
#define FD_WRITE 0x02
#define FD_OOB 0x04
#define FD_ACCEPT 0x08
#define FD_CONNECT 0x10
#define FD_CLOSE 0x20
#define FD_QOS 0x40
#define FD_GROUP_QOS 0x80
#define FD_ROUTING_INTERFACE_CHANGE 0x100
#define FD_ADDRESS_LIST_CHANGE 0x200
#define FD_MAX_EVENTS 10
#define WSA_INFINITE 0xFFFFFFFF
#define WSA_MAXIMUM_WAIT_EVENTS 64

typedef struct _WSANETWORKEVENTS
{
	long lNetworkEvents;
	int iErrorCode[FD_MAX_EVENTS];
} WSANETWORKEVENTS, *LPWSANETWORKEVENTS;

BW1_EXTERN_C_BEGIN

int WINAPI WSAStartup(WORD wVersionRequested, LPWSADATA lpWSAData);
int WINAPI WSACleanup(void);
void WINAPI WSASetLastError(int iError);
int WINAPI WSAGetLastError(void);
int WINAPI WSAIsBlocking(void);
int WINAPI WSACancelBlockingCall(void);
int WINAPI WSAAsyncSelect(SOCKET s, HWND hWnd, UINT wMsg, long lEvent);
int WINAPI closesocket(SOCKET s);
int WINAPI ioctlsocket(SOCKET s, long cmd, u_long* argp);
int WINAPI WSAEventSelect(SOCKET s, WSAEVENT hEventObject, long lNetworkEvents);
WSAEVENT WINAPI WSACreateEvent(void);
BOOL WINAPI WSACloseEvent(WSAEVENT hEvent);
BOOL WINAPI WSASetEvent(WSAEVENT hEvent);
BOOL WINAPI WSAResetEvent(WSAEVENT hEvent);
DWORD WINAPI WSAWaitForMultipleEvents(DWORD cEvents, const WSAEVENT* lphEvents, BOOL fWaitAll, DWORD dwTimeout,
	BOOL fAlertable);
int WINAPI WSAEnumNetworkEvents(SOCKET s, WSAEVENT hEventObject, LPWSANETWORKEVENTS lpNetworkEvents);

BW1_EXTERN_C_END

#ifdef __cplusplus
/* Winsock takes int* length parameters; the POSIX calls take socklen_t*. These adapters keep the
 * Winsock signatures the decomp is written against and convert through a socklen_t temporary. */
inline SOCKET accept(SOCKET s, struct sockaddr* addr, int* addrlen)
{
	socklen_t length = (addrlen != NULL) ? (socklen_t)*addrlen : 0;
	SOCKET    result = ::accept(s, addr, (addrlen != NULL) ? &length : NULL);
	if (addrlen != NULL)
		*addrlen = (int)length;
	return result;
}

inline int getsockname(SOCKET s, struct sockaddr* name, int* namelen)
{
	socklen_t length = (namelen != NULL) ? (socklen_t)*namelen : 0;
	int       result = ::getsockname(s, name, (namelen != NULL) ? &length : NULL);
	if (namelen != NULL)
		*namelen = (int)length;
	return result;
}

inline int getpeername(SOCKET s, struct sockaddr* name, int* namelen)
{
	socklen_t length = (namelen != NULL) ? (socklen_t)*namelen : 0;
	int       result = ::getpeername(s, name, (namelen != NULL) ? &length : NULL);
	if (namelen != NULL)
		*namelen = (int)length;
	return result;
}

inline int getsockopt(SOCKET s, int level, int optname, void* optval, int* optlen)
{
	socklen_t length = (optlen != NULL) ? (socklen_t)*optlen : 0;
	int       result = ::getsockopt(s, level, optname, optval, (optlen != NULL) ? &length : NULL);
	if (optlen != NULL)
		*optlen = (int)length;
	return result;
}

inline int recvfrom(SOCKET s, void* buf, int len, int flags, struct sockaddr* from, int* fromlen)
{
	socklen_t length = (fromlen != NULL) ? (socklen_t)*fromlen : 0;
	int       result = (int)::recvfrom(s, buf, (size_t)len, flags, from, (fromlen != NULL) ? &length : NULL);
	if (fromlen != NULL)
		*fromlen = (int)length;
	return result;
}
#endif

#endif /* BW1_COMPAT_WINSOCK2_H */
