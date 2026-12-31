/* dp4.h -- DirectPlay 4 over TCP/IP without Microsoft's DLLs, talking to them. See dp4.c and README.md.
 * No Windows types: addresses of the game's memory are 32-bit numbers, so a 64-bit host can use it too. */
#ifndef DP4_H
#define DP4_H
#include <stdint.h>

typedef struct { uint8_t b[16]; } dp4_guid;
typedef struct {                          /* DPSESSIONDESC2, as in the game's memory and on the wire */
    uint32_t size, flags; dp4_guid instance, app; uint32_t max_players, players, name, password, key, reserved2, user[4];
} dp4_desc;
typedef struct { dp4_desc d; char name[128]; } dp4_session;
typedef struct { uint32_t id, flags; char short_name[128], long_name[128]; int has_short, has_long; } dp4_player;   /* flags: DPENUMPLAYERS_* */
typedef struct dp4 dp4;

enum { DP4_PLAYER_DATA = 1024 };          /* the most bytes of it */
enum {
    DP4_OK = 0, DP4_PENDING = 0x8000000Au, DP4_TOOSMALL = 0x8877001Eu, DP4_GENERIC = 0x80004005u, DP4_INVALIDPARAMS = 0x80070057u, DP4_UNSUPPORTED = 0x80004001u,
    DP4_INVALIDPLAYER = 0x88770096u, DP4_NOCONNECTION = 0x887700AAu, DP4_NOMESSAGES = 0x887700BEu, DP4_NOSESSIONS = 0x887700DCu, DP4_TIMEOUT = 0x887700F0u,
    DP4_NONEWPLAYERS = 0x8877014Au, DP4_CANTCREATESESSION = 0x88770118u, DP4_ACCESSDENIED = 0x8877000Au,
    DP4_SESSION_JOINDISABLED = 0x20, DP4_SESSION_PROTOCOL = 0x2000,
    DP4_PLAYER_SERVER = 0x100,            /* CreatePlayer: the host's, always number 1 */
    DP4_SEND_GUARANTEED = 1, DP4_SEND_ASYNC = 0x200
};

dp4* dp4_new(void);
void dp4_free(dp4*);
void dp4_address(dp4*, const char* host); /* whom to ask for sessions: a name or an address; "" everybody on the network */
void dp4_ask(dp4*, const dp4_guid* app, uint32_t flags, int on);          /* EnumSessions: keep asking, or stop */
int dp4_sessions(dp4*, dp4_session* out, int room);                       /* the answers so far */
uint32_t dp4_host(dp4*, const dp4_desc*, const char* name);
uint32_t dp4_join(dp4*, const dp4_guid* instance);
void dp4_close(dp4*);
uint32_t dp4_create_player(dp4*, uint32_t* id, const char* short_name, const char* long_name, const void* data, uint32_t data_size, uint32_t flags);
uint32_t dp4_set_data(dp4*, uint32_t id, const void* data, uint32_t size);   /* what the game keeps with a player, told to everybody */
uint32_t dp4_get_data(dp4*, uint32_t id, void* data, uint32_t* size);
uint32_t dp4_destroy_player(dp4*, uint32_t id);
int dp4_players(dp4*, dp4_player* out, int room);
uint32_t dp4_get_desc(dp4*, dp4_session* out);
uint32_t dp4_set_desc(dp4*, const dp4_desc*, const char* name);
uint32_t dp4_send(dp4*, uint32_t from, uint32_t to, uint32_t flags, const void* data, uint32_t size);
/* The next message, into data, which the game knows as address at (names in system messages are pointers). */
uint32_t dp4_receive(dp4*, uint32_t* from, uint32_t* to, int peek, void* data, uint32_t at, uint32_t* size);
int dp4_waiting(dp4*, uint32_t to);       /* messages for one player, or for all (0) */
/* The game uses IDirectPlay4 and not IDirectPlay4A: names in system messages are 16-bit (Commandos 3). Names given to and taken
 * from the functions here stay 8-bit; dp4_name_in and dp4_name_out change them. */
void dp4_wide(dp4*, int on);
int dp4_is_wide(const dp4*);
const char* dp4_name_in(const dp4*, char out[128], const void* name);      /* the game's to ours; NULL stays NULL */
uint32_t dp4_name_out(const dp4*, void* out, const char* name);            /* ours to the game's, at most 256 bytes; its length with the 0 at the end */
void dp4_wake(dp4*, void (*wake)(void*), void* ctx);       /* called, on any thread, for each message that comes */
extern int dp4_trace;                     /* 1: what happens; 2: every message of the protocol; to stderr */
#endif
