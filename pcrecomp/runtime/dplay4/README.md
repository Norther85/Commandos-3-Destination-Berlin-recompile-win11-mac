# DirectPlay 4 of our own

DirectPlay 4 (peer to peer, TCP/IP, reliable protocol) for a game that runs without Microsoft's `dplayx.dll`. It sends what
Microsoft's sends, so the original Windows game can be the other player.

| File | What |
|---|---|
| `dp4.c`, `dp4.h` | the whole of it: sockets, a network thread, a plain C interface; built and tested on Windows and macOS; written for Linux too, never built there |
| `dp4com.c`, `dp4com.h` | the same as `IDirectPlay4A`, `IDirectPlay4` (16-bit names, `dp4_wide`: Commandos 3) and a small `IDirectPlayLobby3A` for a 32-bit Windows program (`dp4_com_class`) |
| `dp4hle.c`, `dp4hle.h` | the same for a program lifted for macOS or Linux (`win32hle`): `dp4_hle_register()`, and `dp4_hle_LobbyCreateA` for `dplayx.dll#4` |
| `tests/dp4posix.c` | macOS and Linux: a host and two players in one program, every byte checked |
| `tests/dp4test.c` | a host and players that check every byte; `ours` or `ms` on each side |
| `tests/dp4tap.c` | writes down what Microsoft's DLL sends |

`DP4_TRACE=1` (or 2) says what happens; `DP4_LOSS=10` loses 10% of the UDP packets both ways, for tests.

Not made: groups, local player data, moving the host to another player, passwords, IPX and modems, hosting a session without
`DPSESSION_DIRECTPLAYPROTOCOL` (a host of ours always sets it; joining one without it works). A method that is not made says so in the log.

## What Microsoft's documents leave out or have differently

Written from [MC-DPL4CS] and [MC-DPL4R], and compared with recordings of dplayx.dll 5.3 on Windows 11.

- The last field of ADDFORWARDREQUEST, "tick count", is the session's key (`dwReserved1`). A wrong one is refused with
  DPERR_NONEWPLAYERS.
- A player made with DPPLAYER_SERVERPLAYER has number 1, index 0xFFFE in UDP frames, and flag 0x80 in the player lists. Every player
  in the list of SUPERENUMPLAYERSREPLY has flag 4. With neither of the two Microsoft's joiner crashed; it worked once both were there.
- After the session is found, the joiner's system messages, and the host's later ones, are wrapped in DPSP_MSG_PACKET, even in one part.
- A UDP frame names the sending *player* and the receiving machine's *system player*. Receipts come from the system player.
- Microsoft's has the router open ports (UPnP) and then names the machine's address on the Internet, even to a neighbour. The real port
  is not in the message. Ours tries that address if the message came from the Internet; for a neighbour the ports from 2300
  and 2350 up, one after another, until one answers.
- Ours marks its addresses in their unused bytes. Two of ours answer on the connection they were asked on, and tell the game when the
  other program died, which Microsoft's was not seen doing.

- Player data is behind the service provider's data in a packed player. A change is command 0xF (id to, player, size, offset 24, data) and
  comes by UDP, behind the numbers of sender and receiver. Microsoft's tells the player who made the change as well.
- Without DPSESSION_DIRECTPLAYPROTOCOL a message is just: from, to, the game's bytes. By UDP; the guaranteed ones by TCP behind the usual 20 bytes.

## Limits

- Two Microsoft players on **one** computer cannot join a host of ours there (both name an Internet address: which port is whose
  cannot be told). Microsoft's own third player did not find the session there either.
- A Microsoft player whose program dies is not noticed.
- Ours sending big messages to Microsoft's over a line that loses 10% is slow, though nothing gets lost.
- Through a router and over the Internet: not tested.
