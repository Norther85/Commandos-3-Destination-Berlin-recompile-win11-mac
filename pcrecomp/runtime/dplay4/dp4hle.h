/* dp4hle.h -- DirectPlay 4 of our own for a game on runtime/win32hle (dp4hle.c). */
#ifndef DP4HLE_H
#define DP4HLE_H
#include <stdint.h>
/* CoCreateInstance then makes both of DirectPlay's classes, IDirectPlay4A and IDirectPlayLobby3A. */
void dp4_hle_register(void);
/* DirectPlayLobbyCreateA (dplayx.dll#4), a shim for the port's table. */
void dp4_hle_LobbyCreateA(void);
/* What the game sends and what it gets, for a port that writes it down or compares it; NULL: nobody wants to know.
 * got is called for every Receive, also when nothing had come (hr DP4_NOMESSAGES, data NULL). */
extern void (*dp4_hle_sent)(uint32_t from, uint32_t to, const void *data, uint32_t size, uint32_t hr);
extern void (*dp4_hle_got)(uint32_t from, uint32_t to, const void *data, uint32_t size, uint32_t hr);
#endif
