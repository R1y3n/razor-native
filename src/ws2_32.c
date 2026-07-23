/* Winsock 2 shims mapped onto BSD sockets (used by the game's LAN mode). */
#define _GNU_SOURCE
#include "shim.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <sys/ioctl.h>
#include <errno.h>
#include <unistd.h>

typedef unsigned int SOCKET;
#define INVALID_SOCKET ((SOCKET)~0)
#define SOCKET_ERROR (-1)

static int WINAPI WSAStartup(WORD version, void *data)
{
    SHIM_ENTER();
    if (data) { *(WORD *)data = version; *(WORD *)((char *)data + 2) = version; }
    SHIM_LEAVE(); return 0;
}
static int WINAPI WSACleanup(void) { SHIM_ENTER(); SHIM_LEAVE(); return 0; }
static int WINAPI WSAGetLastError(void) { SHIM_ENTER(); int e = errno; SHIM_LEAVE(); return e; }
static SOCKET WINAPI WSASocketA(int af, int type, int proto, void *protoinfo, DWORD g, DWORD flags)
{
    SHIM_ENTER(); SOCKET s = socket(af, type, proto);
    if (s == INVALID_SOCKET) s = ~0u;
    SHIM_LEAVE(); return s;
}
static SOCKET WINAPI socket_shim(int af, int type, int proto)
{
    SHIM_ENTER(); int s = socket(af, type, proto); SHIM_LEAVE();
    return s < 0 ? INVALID_SOCKET : (SOCKET)s;
}
static int WINAPI closesocket(SOCKET s) { SHIM_ENTER(); int r = close(s); SHIM_LEAVE(); return r; }
static struct hostent *WINAPI gethostbyname_shim(const char *name)
{
    SHIM_ENTER(); struct hostent *h = gethostbyname(name); SHIM_LEAVE(); return h;
}
static struct hostent *WINAPI gethostbyaddr_shim(const char *addr, int len, int type)
{
    SHIM_ENTER(); struct hostent *h = gethostbyaddr(addr, len, type); SHIM_LEAVE(); return h;
}
static uint32_t WINAPI inet_addr_shim(const char *s)
{
    SHIM_ENTER(); uint32_t a = inet_addr(s); SHIM_LEAVE(); return a;
}
static char *WINAPI inet_ntoa_shim(struct in_addr a)
{
    SHIM_ENTER(); char *s = inet_ntoa(a); SHIM_LEAVE(); return s;
}
static uint32_t WINAPI htonl_shim(uint32_t x) { SHIM_ENTER(); uint32_t r = htonl(x); SHIM_LEAVE(); return r; }
static uint16_t WINAPI htons_shim(uint16_t x) { SHIM_ENTER(); uint16_t r = htons(x); SHIM_LEAVE(); return r; }
static int WINAPI bind_shim(SOCKET s, const struct sockaddr *a, int len)
{
    SHIM_ENTER(); int r = bind(s, a, len); SHIM_LEAVE(); return r;
}
static int WINAPI setsockopt_shim(SOCKET s, int lvl, int opt, const char *val, int len)
{
    SHIM_ENTER(); int r = setsockopt(s, lvl, opt, val, len); SHIM_LEAVE(); return r;
}
static int WINAPI getsockopt_shim(SOCKET s, int lvl, int opt, char *val, int *len)
{
    SHIM_ENTER(); int r = getsockopt(s, lvl, opt, val, (socklen_t *)len); SHIM_LEAVE(); return r;
}
static int WINAPI ioctlsocket(SOCKET s, long cmd, uint32_t *arg)
{
    SHIM_ENTER(); int r = ioctl(s, cmd, arg); SHIM_LEAVE(); return r;
}
static int WINAPI sendto_shim(SOCKET s, const char *buf, int len, int flags,
                              const struct sockaddr *to, int tolen)
{
    SHIM_ENTER(); int r = sendto(s, buf, len, flags, to, tolen); SHIM_LEAVE(); return r;
}
static int WINAPI recvfrom_shim(SOCKET s, char *buf, int len, int flags,
                                struct sockaddr *from, int *fromlen)
{
    SHIM_ENTER(); int r = recvfrom(s, buf, len, flags, from, (socklen_t *)fromlen);
    SHIM_LEAVE(); return r;
}
static int WINAPI select_shim(int nfds, void *r, void *w, void *e, const struct timeval *tv)
{
    SHIM_ENTER(); int r2 = select(nfds, (fd_set *)r, (fd_set *)w, (fd_set *)e, (struct timeval *)tv);
    SHIM_LEAVE(); return r2;
}
static int WINAPI __WSAFDIsSet(SOCKET s, void *set)
{
    SHIM_ENTER(); int r = FD_ISSET(s, (fd_set *)set); SHIM_LEAVE(); return r;
}
static int WINAPI gethostname_shim(char *buf, int len)
{
    SHIM_ENTER(); int r = gethostname(buf, len); SHIM_LEAVE(); return r;
}
static int WINAPI WSAIoctl(SOCKET s, DWORD code, void *in, DWORD inlen, void *out,
                           DWORD outlen, DWORD *ret, void *ovl, void *cb)
{
    SHIM_ENTER(); int r = ioctl(s, code, in); SHIM_LEAVE(); return r;
}

void ws2_32_init(void)
{
    registry_add("WS2_32.dll", "WSAStartup", (shim_fn_t)WSAStartup);
    registry_add("WS2_32.dll", "WSACleanup", (shim_fn_t)WSACleanup);
    registry_add("WS2_32.dll", "WSAGetLastError", (shim_fn_t)WSAGetLastError);
    registry_add("WS2_32.dll", "WSASocketA", (shim_fn_t)WSASocketA);
    registry_add("WS2_32.dll", "socket", (shim_fn_t)socket_shim);
    registry_add("WS2_32.dll", "closesocket", (shim_fn_t)closesocket);
    registry_add("WS2_32.dll", "gethostbyname", (shim_fn_t)gethostbyname_shim);
    registry_add("WS2_32.dll", "gethostbyaddr", (shim_fn_t)gethostbyaddr_shim);
    registry_add("WS2_32.dll", "inet_addr", (shim_fn_t)inet_addr_shim);
    registry_add("WS2_32.dll", "inet_ntoa", (shim_fn_t)inet_ntoa_shim);
    registry_add("WS2_32.dll", "htonl", (shim_fn_t)htonl_shim);
    registry_add("WS2_32.dll", "htons", (shim_fn_t)htons_shim);
    registry_add("WS2_32.dll", "bind", (shim_fn_t)bind_shim);
    registry_add("WS2_32.dll", "setsockopt", (shim_fn_t)setsockopt_shim);
    registry_add("WS2_32.dll", "getsockopt", (shim_fn_t)getsockopt_shim);
    registry_add("WS2_32.dll", "ioctlsocket", (shim_fn_t)ioctlsocket);
    registry_add("WS2_32.dll", "sendto", (shim_fn_t)sendto_shim);
    registry_add("WS2_32.dll", "recvfrom", (shim_fn_t)recvfrom_shim);
    registry_add("WS2_32.dll", "select", (shim_fn_t)select_shim);
    registry_add("WS2_32.dll", "__WSAFDIsSet", (shim_fn_t)__WSAFDIsSet);
    registry_add("WS2_32.dll", "gethostname", (shim_fn_t)gethostname_shim);
    registry_add("WS2_32.dll", "WSAIoctl", (shim_fn_t)WSAIoctl);

    /* The game imports Winsock almost exclusively by ordinal.  This table
     * follows the documented ws2_32.dll export ordinals. */
    registry_add_ordinal("WS2_32.dll", 115, (shim_fn_t)WSAStartup);
    registry_add_ordinal("WS2_32.dll", 116, (shim_fn_t)WSACleanup);
    registry_add_ordinal("WS2_32.dll", 3, (shim_fn_t)closesocket);
    registry_add_ordinal("WS2_32.dll", 52, (shim_fn_t)gethostbyname_shim);
    registry_add_ordinal("WS2_32.dll", 11, (shim_fn_t)inet_addr_shim);
    registry_add_ordinal("WS2_32.dll", 17, (shim_fn_t)recvfrom_shim);
    registry_add_ordinal("WS2_32.dll", 8, (shim_fn_t)htonl_shim);
    registry_add_ordinal("WS2_32.dll", 51, (shim_fn_t)gethostbyaddr_shim);
    registry_add_ordinal("WS2_32.dll", 23, (shim_fn_t)socket_shim);
    registry_add_ordinal("WS2_32.dll", 7, (shim_fn_t)getsockopt_shim);
    registry_add_ordinal("WS2_32.dll", 21, (shim_fn_t)setsockopt_shim);
    registry_add_ordinal("WS2_32.dll", 2, (shim_fn_t)bind_shim);
    registry_add_ordinal("WS2_32.dll", 10, (shim_fn_t)ioctlsocket);
    registry_add_ordinal("WS2_32.dll", 151, (shim_fn_t)__WSAFDIsSet);
    registry_add_ordinal("WS2_32.dll", 57, (shim_fn_t)gethostname_shim);
    registry_add_ordinal("WS2_32.dll", 111, (shim_fn_t)WSAGetLastError);
    registry_add_ordinal("WS2_32.dll", 9, (shim_fn_t)htons_shim);
    registry_add_ordinal("WS2_32.dll", 20, (shim_fn_t)sendto_shim);
    registry_add_ordinal("WS2_32.dll", 18, (shim_fn_t)select_shim);
    registry_add_ordinal("WS2_32.dll", 12, (shim_fn_t)inet_ntoa_shim);
}
