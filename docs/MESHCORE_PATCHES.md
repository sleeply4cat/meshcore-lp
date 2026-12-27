# Changes to the MeshCore sources

`src/meshcore/` and `src/repeater/` are copies of MeshCore [`repeater-v1.19.0`](https://github.com/meshcore-dev/MeshCore/releases/tag/repeater-v1.19.0) at `a2921870` (`src/`, `src/helpers/` and
`examples/simple_repeater/`). Local adaptations are marked `[LP]` in the code
(`grep -rn '\[LP\]' src/`). To move to a newer MeshCore, copy the new upstream files over and re-apply
the marked edits (a three-way merge per file, base = the previous upstream tag, works well:
`git merge-file <ours> <upstream-old> <upstream-new>`). `make test` includes a check that a
`/prefs.json` written by the previous release still loads.

| File | Change | Why |
|---|---|---|
| `Dispatcher.h/.cpp` | `PacketManager::getNextOutboundTime/InboundTime()`, `Dispatcher::getNextWakeMillis()` | the main loop sleeps until the next timed job instead of polling |
| `Dispatcher.h/.cpp` | `PacketManager::peekNextOutbound()`, `Radio::setNextTxUrgent()`; checkSend marks direct-routed packets urgent | replies are not held back by CAD |
| `Mesh.cpp` | `getCADFailRetryDelay()` random 120..360 ms (was 120/240/360) | nodes deferring on the same busy channel do not retry in lock-step (from upstream PR #2916) |
| `helpers/StaticPoolPacketManager.*` | `PacketQueue::earliest()`, `PacketQueue::peek()` + overrides | the two items above |
| `repeater/MyMesh.cpp` | packet log (`log start`) goes to the USB console instead of a flash file | flash logging erases a page per packet |
| `repeater/MyMesh.cpp` | `lp …`, `set lp.*`, `get cad`, `start ota …` command handlers, `/lp_prefs` file | low-power receiver settings and diagnostics |
| `repeater/MyMesh.cpp` | defaults: `LP_QUIET_DEFAULTS` (repeat off, adverts off), CAD on, AGC reset 8 s, optional `LP_DEFAULT_PATH_HASH_MODE` | quiet new nodes, channel access |
| `repeater/MyMesh.cpp` | `onAdvertRecv()` → `syncClockFromAdvert()`, `set/get lp.timesrc`, `/lp_timesrc` file | clock follows a trusted repeater's adverts (back by at most 60 s) |
| `repeater/MyMesh.cpp` | `getNextWakeMillis()` adds advert / radio-revert / ACL-save / telemetry timers | sleep scheduling |
| `repeater/Blacklist.*`, `repeater/MyMesh.*` | manual SPb path and channel filters in `filterRecvFloodPacket()` before deduplication | reject unwanted flood copies while allowing alternate paths |
| `repeater/SerialCommand.h`, `repeater/main.cpp` | reject an entire overlong USB command and reset the input buffer on reconnect | prevent accidental edits from truncated lines |
| `repeater/main.cpp` | rewritten main loop (sleep), hardware RNG for the identity, boot advert only when adverts are enabled | bare metal |
| `helpers/AutoDiscoverRTCClock.*`, `repeater/target.*`, `repeater/main.cpp` | J5 software I²C, probe after VCC settles, mirror RTC time in RAM and retry failed writes | same clock commands and chip priority without Wire |
| `repeater/MyMesh.cpp`, `repeater/ClientSession.h` | schedule sampling by millis, isolate login and subscription checks, validate scalar LPP lengths and reset stale snapshots when fields change | avoid continuous I²C polling and malformed deltas, test ACL persistence and expiry on the host |
| `repeater/ClientSession.h` | compare telemetry in integer LPP units, preserve the original sample bytes and reject negative thresholds | prevent repeated pushes for unchanged values and keep the strict greater-than comparison at the threshold |
| `helpers/TxtDataHelpers.cpp` | unsigned mantissa for float formatting | avoid signed shift overflow in `get radio` |

MeshCore 1.19.0 adds read-only logins, telemetry subscriptions, CLI echo and text checks, and
separate timestamps for requests. Scope zero uses the unscoped hop limit. The signed TX power
and non-finite airtime fixes previously backported here are now part of upstream.
`make test` checks settings written by 1.17.1 and 1.18.0 and the new fields in 1.19.0.

Not taken from MeshCore: RadioLib wrappers (replaced by `repeater/LoRaRadio.*` + `hal/sx1262.c`),
`NRF52Board`/`PromicroBoard` (replaced by `repeater/target.*`), Arduino core, Adafruit LittleFS
(replaced by `compat/flashfs.cpp`), Bluefruit/SoftDevice, sensors, display, bridges.
