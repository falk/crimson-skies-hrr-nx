# System Link (issue #20): audit and result, 2026-12-13

Source: `assets/default.xbe` (SHA-256 f923b28f...98ba), read with `work/xnet_table.py` (local scripts, no game run).
Reviewed by Codex and Fable (methodology); neither saw XBE bytes.

## Structure of the XNET library in this XBE
Public entries are tiny thunks `mov ecx,[0x32DBB0]; jmp inner` (some with a null check that returns WSANOTINITIALISED
0x276D, `ret N`). `0x32DBB0` is the title's XNet object (null in our port); the inner methods are thiscall.
**Bind the thunks, not the inner methods.** The five addresses in RESEARCH.md (socket 0x2757B0, bind 0x274762,
connect 0x2747E6, ioctlsocket 0x273C92, recv 0x27519E) are inner methods; their thunks are below. The game's own code
calls the thunks directly (call counts in the table).

## Coverage table (thunk run 0x2734D9-0x273647; names by library order + arg count, "?" = not proven)
| Thunk | Inner | Args | Calls game/XONLINE | Name | In game.toml | Confidence |
|---|---|---|---|---|---|---|
| 0x2734D9 | 0x2734B7 | 2 | 0/0 (1 internal) | ? (not XNetStartup, 2 args) | - | unknown |
| 0x2734E4 | 0x2734C8 | 1 | 0/2 | XNetStartup (1 arg, first in order) | 0 | medium |
| 0x2734EF | 0x273453 | 2 | 1/6 | XNetRandom | set | high |
| 0x2734FA | 0x273420 | 2 | 1/0 | XNetCreateKey | set | high |
| **0x273505** | 0x273431 | 2 | 2/0 | **XNetRegisterKey** (between CreateKey and UnregisterKey) | 0 | high |
| 0x273510 | 0x273442 | 1 | 3/0 | XNetUnregisterKey | set | high |
| 0x27351B | 0x279652 | 3 | 3/0 | XNetXnAddrToInAddr | set | high |
| 0x273532 | 0x27C559 | 3 | 0/1 | XNetDnsLookup | set | high |
| 0x273549 | 0x27347F | 1 | 0/2 | XNetDnsRelease | set | high |
| 0x273554 | 0x273490 | 5 | 3/0 | ? (5 args, QoS-like?) | - | unknown |
| 0x27357F | 0x2734A6 | 1 | 4/1 | ? (1 arg) | - | unknown |
| 0x27358A | 0x273470 | 1 | 1/6 | XNetGetTitleXnAddr | set | high |
| **0x273595** | 0x2757B0 | 3 | 2/4 | **socket** | 0 | high (known inner) |
| **0x2735A0** | 0x27569B | 1 | 5/5 | **closesocket** | 0 | medium-high |
| 0x2735AB | 0x273BF5 | 2 | 0/5 | shutdown? | 0 | medium |
| **0x2735B6** | 0x273C92 | 3 | 1/1 | **ioctlsocket** | 0 | high (known inner) |
| 0x2735C1 | 0x274527 | 5 | 1/4 | setsockopt | set | high |
| **0x2735D0** | 0x274762 | 3 | 1/2 | **bind** | 0 | high (known inner) |
| **0x2735DB** | 0x2747E6 | 3 | 0/1 | **connect** | 0 | high (known inner) |
| 0x2735E6 | 0x2748E1 | 5 | 0/1 | select | set | high |
| 0x2735F5 | 0x274C68 | 5 | 0/1 | WSAGetOverlappedResult | set | high |
| **0x273604** | 0x274D3C | 1 | 0/3 | **WSACancelOverlappedIO** (1 arg, after GetOverlappedResult) | 0 | medium-high |
| **0x27360F** | 0x27519E | 4 | 1/0 | **recv** | 0 | high (known inner) |
| 0x27361A / 629 / 638 / 647 | | | | WSARecv / WSASend / sendto / WSASendTo | set | high |
| 0x2736E9 | 0x279773 | 3 | 0/1 | XNetInAddrToXnAddr? (null-check shape like XnAddrToInAddr, 3 args) | 0 | medium |
| 0x273927 | | | 0/1 | WSAStartup | set | high |

**Not linked (no thunk; adjacent thunks leave no room): `send`, `recvfrom`, `WSARecvFrom`, `listen`, `accept`,
`getsockopt`, `getsockname`.** The game sends with `sendto` and receives with `recv`/`WSARecv`. Leave these at 0 as
"not linked", not "missing". Not found yet: `WSAGetLastError`, `XNetGetEthernetLinkStatus` (0x1D2F70 is set far
outside the run), `XOnlineCleanup`, `XNetGetConnectStatus`/QoS/`getpeername`/`XNetCleanup`/`WSACleanup`.

## Open items before binding
1. Verify the three "?" and medium rows by looking at inner behaviour and caller argument setup (not just order).
2. `WSAGetLastError` (go/no-go): handlers report via `t_error`; if the game's copy stays guest code, a pending
   `WSARecv` reads as a hard error. Find where the game reads it (inlined? via the XNet object?).
3. Calls that need no handler but are linked: confirm none is on the System Link path (connect status, QoS).
4. Baseline run of the System Link menu on the current build (needs approval), with a first-call log per handler.
5. Bind in closed groups (creators with every consumer + closesocket + WSAGetLastError + startup), assert the hook map.

## Baseline run, build 1.18.4 (2026-12-13, 1 run, user at the controller)
Multiplayer > System Link shows the game's sign-in screen (A to continue, then it waits for another player). The
log has no `xnet:` lines and no socket activity (the thunks run unreplaced guest code, which logs nothing). No crash,
no error. User closed the game (`Exit (0)` at 68.8 s). So today's state is "System Link menu opens, no network I/O
through the port". Settings were restored afterwards.

## Binding batch (2026-12-13, config/game.toml, not yet run)
Bound the thunks: socket 0x273595, closesocket 0x2735A0, shutdown 0x2735AB (medium), ioctlsocket 0x2735B6, bind 0x2735D0,
connect 0x2735DB, WSACancelOverlappedIO 0x273604, recv 0x27360F, XNetRegisterKey 0x273505, XNetStartup 0x2734E4 (medium),
XNetInAddrToXnAddr 0x2736E9 (medium; shares the null-check/ret 12 shape with XNetXnAddrToInAddr, so arg count cannot tell
them apart; a Live-only neighbour such as XNetServerToInAddr is the alternative). Checks done: no duplicate address in the
config, all 11 arg counts match HLE_STDCALL, regenerated and built (Release, 436 steps, 0 failures), no `// ERROR` in
generated code. Codex review of the config diff: no blocking finding; asks to verify the three medium entries, the shared
key/address/socket tables, and WSAGetLastError (still unlocated) before relying on a loopback result.
Build note: `build.bat` from a shell without `clang` on PATH wipes the cache and reconfigures as Debug; use
`cmake --preset release -DCMAKE_C_COMPILER=<clang.exe> -DCMAKE_CXX_COMPILER=<clang++.exe>` then `cmake --build`.

## Correction and first verbose run (2026-12-13, XBE_LOG=1, one instance, build with binding batch + diagnostics)
**Correction:** release builds log errors only (`XBE_LOG=1` turns on info, and writes `logs/crimsonskies_NNN.log`). The
"no `xnet:` lines" in the baseline and in the first runs of the binding batch proved nothing. Also the log is only flushed
on warnings, errors and exit.
Run (user: A, wait Ready, A, Start; then Y to create a game):
- The sign-in screen advanced: second A at 18.1 s hit the chooser commit (`0xF231F`) and the goto (`0xF23D3`). The
  earlier stall did not reproduce (cause unknown; the input manager showed no missing-controller state, gate 71C = -1).
- Right after the goto the game used the bound XNet functions: `XNetGetTitleXnAddr`, `socket` (AF_INET, DGRAM, UDP), `bind`
  (127.0.0.1:1000 and :1016 as instance 1), `ioctlsocket`, `setsockopt`, `XNetRandom`, `recv`, `sendto` (the search broadcast),
  `closesocket`; on Y (create game) `XNetCreateKey`, `XNetRegisterKey` and more binds (:1000, :1016, :1001, :1003). No warnings
  or errors. Never called in this run: `XNetStartup`, `WSAStartup`, `WSAGetLastError`, `shutdown`, `select`, `WSARecv`,
  `XNetInAddrToXnAddr`, `XNetDnsLookup` (so the medium-confidence `XNetStartup`/`shutdown`/`XNetInAddrToXnAddr` bindings are
  still unproven, and `WSAGetLastError` has not been needed so far).
- Not yet tested: a second instance finding and joining this game.

## Result: System Link works on loopback (2026-12-13)
Two instances (`--instance 1` and `2`, one Vader moved between windows), build with the six bindings below:
the second window found the first window's game, joined, and both played ("they connected"). Both logs: no warnings or errors;
join showed `XNetRegisterKey` + `XNetXnAddrToInAddr` and the game's UDP sockets on 127.0.0.1 / 127.0.0.2.
**Bound and proven by this run:** `socket` 0x273595, `closesocket` 0x2735A0, `ioctlsocket` 0x2735B6, `bind` 0x2735D0,
`recv` 0x27360F, `XNetRegisterKey` 0x273505 (plus the previously bound `sendto`, `setsockopt`, `XNetCreateKey`, `XNetRandom`,
`XNetGetTitleXnAddr`, `XNetXnAddrToInAddr`, `XNetGetEthernetLinkStatus`, `XOnlineStartup`).
**Reverted to 0 (never called by game code, only by the Live library, and unproven):** `connect`, `shutdown`,
`WSACancelOverlappedIO`, `XNetStartup`, `XNetInAddrToXnAddr`. `WSAGetLastError` was not needed on this path.
The sign-in stall seen in two earlier runs did not recur in the three later ones; cause unknown (the log level was wrong in
the earlier "no calls" readings, see the correction above).
Not tested yet: two PCs on a real LAN (broadcast discovery, firewall prompt), join by IP (F10), leave and rehost, a full match.
Diagnostics (first-call trace in the SDK's xnet.cpp, sign-in hooks) were removed again.
