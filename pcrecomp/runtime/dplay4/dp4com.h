/* dp4com.h -- IDirectPlay4A as a C table, for the test and for our own object (dp4com.c). The Windows SDK no
 * longer has dplay.h. Names, order and numbers from Microsoft's documentation and [MC-DPL4CS]. */
#ifndef DP4COM_H
#define DP4COM_H
#include <winsock2.h>
#include <windows.h>
#include "dp4.h"

typedef struct { DWORD size, flags; GUID instance, app; DWORD max_players, players; char *name, *password; DWORD reserved1, reserved2, user[4]; } DPDESC;   /* DPSESSIONDESC2 */
typedef struct { DWORD size, flags; char *short_name, *long_name; } DPNAMES;                      /* DPNAME */
typedef BOOL (CALLBACK *dp_sessions_cb)(const DPDESC*, DWORD* timeout, DWORD flags, void* ctx);
typedef BOOL (CALLBACK *dp_players_cb)(DWORD id, DWORD type, const DPNAMES*, DWORD flags, void* ctx);
typedef BOOL (CALLBACK *dp_connections_cb)(const GUID* sp, void* conn, DWORD size, const DPNAMES*, DWORD flags, void* ctx);

typedef struct dp4_iface dp4_iface;
typedef struct {
    HRESULT (WINAPI *QueryInterface)(dp4_iface*, const GUID*, void**);
    ULONG   (WINAPI *AddRef)(dp4_iface*);
    ULONG   (WINAPI *Release)(dp4_iface*);
    void* AddPlayerToGroup;
    HRESULT (WINAPI *Close)(dp4_iface*);
    void* CreateGroup;
    HRESULT (WINAPI *CreatePlayer)(dp4_iface*, DWORD* id, DPNAMES*, HANDLE event, void* data, DWORD size, DWORD flags);
    void *DeletePlayerFromGroup, *DestroyGroup;
    HRESULT (WINAPI *DestroyPlayer)(dp4_iface*, DWORD id);
    void *EnumGroupPlayers, *EnumGroups;
    HRESULT (WINAPI *EnumPlayers)(dp4_iface*, GUID* instance, dp_players_cb, void* ctx, DWORD flags);
    HRESULT (WINAPI *EnumSessions)(dp4_iface*, DPDESC*, DWORD timeout, dp_sessions_cb, void* ctx, DWORD flags);
    HRESULT (WINAPI *GetCaps)(dp4_iface*, void* caps, DWORD flags);
    void *GetGroupData, *GetGroupName;
    HRESULT (WINAPI *GetMessageCount)(dp4_iface*, DWORD id, DWORD* n);
    void *GetPlayerAddress, *GetPlayerCaps, *GetPlayerData;
    HRESULT (WINAPI *GetPlayerName)(dp4_iface*, DWORD id, void* out, DWORD* size);
    HRESULT (WINAPI *GetSessionDesc)(dp4_iface*, void* out, DWORD* size);
    void* Initialize;
    HRESULT (WINAPI *Open)(dp4_iface*, DPDESC*, DWORD flags);
    HRESULT (WINAPI *Receive)(dp4_iface*, DWORD* from, DWORD* to, DWORD flags, void* data, DWORD* size);
    HRESULT (WINAPI *Send)(dp4_iface*, DWORD from, DWORD to, DWORD flags, void* data, DWORD size);
    void *SetGroupData, *SetGroupName, *SetPlayerData, *SetPlayerName;
    HRESULT (WINAPI *SetSessionDesc)(dp4_iface*, DPDESC*, DWORD flags);
    void *AddGroupToGroup, *CreateGroupInGroup, *DeleteGroupFromGroup;
    HRESULT (WINAPI *EnumConnections)(dp4_iface*, const GUID* app, dp_connections_cb, void* ctx, DWORD flags);
    void *EnumGroupsInGroup, *GetGroupConnectionSettings;
    HRESULT (WINAPI *InitializeConnection)(dp4_iface*, void* conn, DWORD flags);
    void *SecureOpen, *SendChatMessage, *SetGroupConnectionSettings, *StartSession, *GetGroupFlags, *GetGroupParent, *GetPlayerAccount, *GetPlayerFlags, *GetGroupOwner, *SetGroupOwner;
    HRESULT (WINAPI *SendEx)(dp4_iface*, DWORD from, DWORD to, DWORD flags, void* data, DWORD size, DWORD pri, DWORD timeout, void* ctx, DWORD* id);
    void *GetMessageQueue, *CancelMessage, *CancelPriority;
} dp4_vtbl;
struct dp4_iface { const dp4_vtbl* v; };

/* A new object of our own, IDirectPlay4A. IDirectPlay4 (16-bit names) with dp4_com_class, or asked for with QueryInterface. */
HRESULT dp4_com_create(void** out);
/* A lobby of our own, IDirectPlayLobby3A: makes addresses, and says that no lobby started the game. */
HRESULT dp4_com_lobby(void** out);
/* CoCreateInstance for both of DirectPlay's classes; 1 if what is one of them. iid: 16-bit names or 8-bit ones (NULL: 8-bit). */
int dp4_com_class(const GUID* what, const GUID* iid, void** out, HRESULT* hr);
/* The compound address the game builds with the lobby's CreateAddress: TCP/IP, and an address to ask ("" = everybody on the network). */
DWORD dp4_com_address(void* out, DWORD room, const char* host);
#endif
