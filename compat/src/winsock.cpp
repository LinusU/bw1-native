// WinSock entry points for the native port. Multiplayer is out of scope, so Winsock is never
// initialised: WSAStartup reports the network subsystem as not ready. The game's LHSocket layer
// then stays disabled (every operation it guards returns LH_ERROR), and the calls that are left
// fail with WSANOTINITIALISED, as they do on Windows before WSAStartup.
#include <winsock2.h>

#include <cstdio>

namespace
{
// The last error reported by this layer. Winsock calls that fail here set it.
thread_local int g_lastError = 0;
} // namespace

BW1_EXTERN_C_BEGIN

int WINAPI WSAStartup(WORD wVersionRequested, LPWSADATA lpWSAData)
{
	(void)wVersionRequested;
	(void)lpWSAData;
	g_lastError = WSASYSNOTREADY;
	return WSASYSNOTREADY;
}

int WINAPI WSACleanup(void)
{
	// Windows: WSACleanup without a prior WSAStartup fails with WSANOTINITIALISED.
	g_lastError = WSANOTINITIALISED;
	return SOCKET_ERROR;
}

int WINAPI WSAGetLastError(void)
{
	return g_lastError;
}

int WINAPI WSAEventSelect(SOCKET s, WSAEVENT hEventObject, long lNetworkEvents)
{
	(void)s;
	(void)hEventObject;
	(void)lNetworkEvents;
	g_lastError = WSANOTINITIALISED;
	return SOCKET_ERROR;
}

BW1_EXTERN_C_END
