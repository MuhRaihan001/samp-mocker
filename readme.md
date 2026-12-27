# pawn-mocker (`samp-mocker`)

A SA-MP / open.mp server plugin that exposes a local TCP/JSON bridge for
invoking Pawn gamemode callbacks, reading/writing pubvars, and mocking natives
directly from Node.js and Jest — enabling automated gamemode unit tests
without a real GTA:SA client.

> **Security Warning:** This plugin is intended **strictly for local testing
> and development**. Its local TCP endpoint (`127.0.0.1:7777` by default)
> allows local processes to invoke callbacks, modify pubvars, and mock natives.
> To mitigate cross-protocol browser attacks (e.g., HTTP `POST` requests with
> JSON in the body), the plugin immediately disconnects any client that sends
> a non-JSON or non-object line, and supports an optional shared secret via
> `PAWN_MOCKER_TOKEN`. Even with these safeguards, **never install this plugin
> on a production server or in any untrusted environment.**

---

## Architecture Overview

```text
Node.js / Jest (js/client.js)
        │  newline-delimited JSON over 127.0.0.1:7777 (TCP)
        ▼
Socket Server (src/socket_server.cpp)
  - Non-blocking accept/recv/send inside ProcessTick()
  - Per-tick request budget (default 32) & 4 MB recv/send caps
  - Rejects non-JSON frames immediately; optional PAWN_MOCKER_TOKEN check
        │
        ▼
Command Dispatcher & Validators (src/handlers.cpp)
  - Atomic validation before touching AMX stack/heap or MockSlot
        │
        ├──▶ Runtime Adapter (src/runtime_adapter.cpp)
        │      - Isolates SA-MP / open.mp AMX lifecycle (IsGamemodeAmx,
        │        SYSREQ.D disable/restore, JIT diagnostics)
        │
        └──▶ Native Trampoline Table (src/mock_native.cpp)
               - 512 compile-time trampolines patched into AMX native table
               - Conditional `when` matchers, bounds-checked `writes`,
                 and ring-buffer `callLog`
```

All socket I/O and AMX execution run on the server's main `ProcessTick()`
thread — no extra threads are spawned, eliminating data races on `AMX*` state.

---

## Supported Runtimes

- **SA-MP 0.3.7** (Windows x86 `.dll` and Linux x86 `.so`).
- **open.mp (`omp-server`)** via its legacy 32-bit SA-MP plugin loader
  (`plugins/`). Gamemode detection handles dual-mode includes (such as YSI,
  foreach, sscanf, and open.mp stdlib) that define both `OnGameModeInit` and
  `OnFilterScriptInit`.
- **Future native open.mp component support:** AMX lifecycle specifics are
  isolated in `src/runtime_adapter.{h,cpp}` so a native `IComponent` /
  `IPawnComponent` adapter can be added without modifying handlers, mocking,
  or socket code.

---

## Building & Installation

### Requirements

- **Target architecture:** **32-bit (x86)** only — SA-MP/open.mp legacy
  plugins must be 32-bit (`static_assert(sizeof(AMX_NATIVE) == sizeof(ucell))`
  enforces this at compile time).
- **SA-MP Plugin SDK:** The `sdk/` directory is not tracked in git. Clone it
  into `sdk/` before building:

  ```bash
  git clone --depth 1 https://github.com/maddinat0r/samp-plugin-sdk.git sdk
  ```

- **Source files required for compilation:** `index.cpp` (which includes
  `src/*.cpp`) **and** `sdk/amxplugin.cpp` (with `sdk/plugincommon.h` and
  `sdk/amx/amx.h`).
- **Compiler:** C++17 compiler — MSVC (`Win32`), MinGW/GCC (`-m32`), or Linux
  GCC (`g++-multilib` with `-m32`).

### Build with CMake

**Windows (MSVC, 32-bit):**

```powershell
cmake -S . -B build -A Win32
cmake --build build --config Release
# Output: build/Release/pawn-mocker.dll
```

**Windows (MinGW / TDM-GCC, 32-bit):**

```powershell
cmake -S . -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build
# Output: build/pawn-mocker.dll
```

**Linux (GCC, 32-bit):**

```bash
# Requires g++-multilib on 64-bit Linux
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
# Output: build/pawn-mocker.so
```

### Manual GCC Build

**Windows (MinGW 32-bit):**

```powershell
g++ -m32 -std=c++17 -O2 -shared -DWIN32 -DHAVE_STDINT_H `
  -I. -Isdk -Isdk/amx `
  index.cpp sdk/amxplugin.cpp pawn-mocker.def `
  -lws2_32 "-Wl,--enable-stdcall-fixup" -o pawn-mocker.dll
```

**Linux (GCC 32-bit):**

```bash
g++ -m32 -std=c++17 -O2 -shared -fPIC -fvisibility=hidden -DLINUX -DHAVE_STDINT_H \
  -I. -Isdk -Isdk/amx \
  index.cpp sdk/amxplugin.cpp -o pawn-mocker.so
```

### Server Installation

1. Copy `pawn-mocker.dll` (Windows) or `pawn-mocker.so` (Linux) into your
   server's `plugins/` folder.
2. Enable it in `server.cfg` (SA-MP) or `config.json` → `pawn.legacy_plugins`
   (open.mp):

   ```text
   plugins pawn-mocker.so
   ```

3. Install the Node.js client from npm in your test project (along with Jest):

   ```bash
   npm install --save-dev pawn-mocker jest
   ```

4. Start the server. You should see:

   ```text
   [PAWN-MOCKER] listening on 127.0.0.1:7777 (maxRecvBuffer=4194304, maxCallLog=1024, maxReqPerTick=32, auth=off)
   [PAWN-MOCKER] gamemode AMX registered (SYSREQ.D disabled)
   ```

---

## Configuration (Environment Variables)

| Variable | Default | Description |
| --- | --- | --- |
| `PAWN_MOCKER_PORT` | `7777` | TCP port bound on `127.0.0.1` (`1–65535`). SA-MP/open.mp uses UDP 7777 so TCP 7777 does not conflict, but you can override it. |
| `PAWN_MOCKER_TOKEN` | *(empty / off)* | Optional shared secret. When set, every JSON request must include a matching `"token"` (verified in constant time). Pass `{ token }` to `new SampMockClient(...)`. |
| `PAWN_MOCKER_MAX_CALL_LOG` | `1024` | Default ring-buffer capacity per mocked native (`>= 0`). Can also be overridden per mock via `mockNative(name, { maxCallLog })`. |
| `PAWN_MOCKER_MAX_REQUESTS_PER_TICK` | `32` | Maximum NDJSON requests processed per `ProcessTick()` (`> 0`). Remaining buffered requests are processed on subsequent ticks. |

---

## API Reference (`pawn-mocker`)

### Low-Level Bridge Methods

| Method | Description |
| --- | --- |
| `new SampMockClient(host?, port?, opts?)` | `opts`: `{ timeoutMs?: 5000, verbose?: false, token?: string }`. |
| `connect()` / `close()` / `isConnected()` | Connect (with `timeoutMs` timeout), close (rejects in-flight pending requests immediately), or inspect connection state. |
| `invoke(name, params?, options?)` | Invoke a `public` Pawn function (`options: { returnType?: 'i' \| 'f' }`). |
| `getVar(name, type?)` | Read a `pubvar` (`type`: `'i'`, `'f'`, or `'s'`). |
| `setVar(name, value, type?, options?)` | Write a `pubvar` (`type`: `'i'`, `'f'`, or `'s'`; `options.maxLen` clamps strings). |
| `mockNative(name, options?)` | Mock a native (`returnValue`, `returnType?: 'i' \| 'f'`, `writes`, `when`, `paramTypes`, `maxCallLog`). |
| `unmockNative(name)` | Restore a mocked native to its original AMX address. |
| `getNativeCalls(name)` | Return recorded call argument arrays (`calls[]`). |
| `getNativeCallInfo(name)` | Return `{ callCount, droppedCalls, maxCallLog, calls }`. |
| `clearNativeCalls(name)` | Reset recorded calls and `callCount` for a mocked native. |
| `resetMocks()` | Restore all mocked natives back to their original addresses. |
| `ping()` | Health check (`{ ok: true, pong: true }`). |

### Inspection Helpers & Player Simulation

| Helper | Description |
| --- | --- |
| `wasNativeCalled(name)` | Returns `true` if `callCount > 0`. |
| `getNativeCallCount(name)` | Returns exact `callCount` (even if ring buffer evicted older entries). |
| `getLastNativeCall(name)` | Returns the most recent call's arguments array, or `null`. |
| `hasNativeCallMatching(name, matchers)` | Returns `true` if any recorded call matches `matchers` (exact value, `null` wildcard, or predicate `(val) => bool`). |
| `client.player(playerid)` | Returns a `PlayerSimulator` with `connect()`, `disconnect(reason?)`, `spawn()`, `death(killerid?, reason?)`, `say(text)`, `command(cmdtext)`, and local `isConnected()`. |

---

## Examples

### Native Mocking (Return Values, Float, Out-Params, and Conditional `when`)

```js
const { SampMockClient, P } = require('pawn-mocker');

const client = new SampMockClient('127.0.0.1', 7777, {
  token: process.env.PAWN_MOCKER_TOKEN, // optional
});
await client.connect();

// 1. Simple integer return mock
await client.mockNative('GetPlayerMoney', { returnValue: 5000 });

// 2. Conditional mocking per argument (null = wildcard, returnValue = fallback)
await client.mockNative('GetPlayerMoney', {
  returnValue: 0,
  when: [
    { args: [0], returnValue: 5000 }, // playerid 0
    { args: [1], returnValue: 250 },  // playerid 1
  ],
});

// 3. Float-returning native
await client.mockNative('GetPlayerDistanceFromPoint', {
  returnValue: 42.5,
  returnType: 'f',
});

// 4. Out-parameter writes (string writes REQUIRE sizeParam or maxLen)
await client.mockNative('GetPlayerName', {
  returnValue: 5,
  writes: [{ param: 2, type: 's', value: 'Alice', sizeParam: 3 }],
});
```

### Callback & Player Simulation Testing (Jest)

```js
const { SampMockClient } = require('pawn-mocker');

describe('Player join bonus', () => {
  const client = new SampMockClient();

  beforeAll(() => client.connect());
  afterEach(() => client.resetMocks());
  afterAll(() => client.close());

  test('gives starting money to a connecting player', async () => {
    await client.mockNative('GetPlayerMoney', { returnValue: 0 });
    await client.mockNative('GivePlayerMoney', { returnValue: 1 });

    const player = client.player(0);
    await player.connect();

    expect(player.isConnected()).toBe(true);
    expect(await client.getNativeCallCount('GivePlayerMoney')).toBe(1);
    expect(await client.hasNativeCallMatching('GivePlayerMoney', [0, (amt) => amt >= 500])).toBe(true);
  });
});
```

Run Jest sequentially with `--runInBand`:

```bash
npx jest --runInBand
```

---

## Testing & CI

- **C++ unit & TCP loopback tests** (`tests/test_mocker.cpp`) — run in-process
  without a SA-MP server:

  ```bash
  # Linux (32-bit)
  g++ -m32 -std=c++17 -O2 -DLINUX -DHAVE_STDINT_H -I. -Isdk -Isdk/amx \
    tests/test_mocker.cpp -pthread -o build/test_mocker && ./build/test_mocker
  ```

  ```powershell
  # Windows (MinGW 32-bit)
  g++ -m32 -std=c++17 -O2 -DWIN32 -DHAVE_STDINT_H -I. -Isdk -Isdk/amx `
    tests/test_mocker.cpp -lws2_32 -o build/test_mocker.exe
  .\build\test_mocker.exe
  ```

- **Node.js client unit tests** (`js/tests/client.test.js`) — run in CI and
  locally with an in-process mock TCP server:

  ```bash
  cd js && npm test
  ```

- **Live SA-MP / open.mp integration tests** (`tests/test_gamemode.pwn` +
  `js/test/`) — require a running local server with `pawn-mocker` loaded
  (explicitly marked skipped in CI):

  ```bash
  cd js && npm run test:integration
  ```

- **CI/CD (`.github/workflows/build.yml`):** Builds 32-bit Linux `.so` and
  Windows `.dll`, runs C++ and Node.js unit tests with step summaries, uploads
  build artifacts, and automatically publishes GitHub Releases on `v*` tags.

---

## Troubleshooting

- **`connection to pawn-mocker lost` when running multiple Jest files:**
  Jest runs test files in parallel by default, and `pawn-mocker` allows only
  one active TCP client. Run Jest with `npx jest --runInBand`.
- **`no gamemode AMX loaded yet`:**
  Make sure your gamemode defines `OnGameModeInit` / `OnGameModeExit` or
  `main()`. Pure filterscripts are intentionally ignored.
- **Native mock not triggered:**
  Verify `pawn-mocker` logged `gamemode AMX registered (SYSREQ.D disabled)` at
  startup and that no JIT plugin (`AMX_FLAG_JITC`) is active.
- **`unauthorized: invalid or missing token`:**
  `PAWN_MOCKER_TOKEN` is set on the server; pass `{ token: '...' }` to
  `new SampMockClient(host, port, { token })`.

---

## Known Limitations

- **Single client connection:** Only one TCP client can connect at a time; a
  new connection replaces the previous one. Use `jest --runInBand`.
- **Single gamemode AMX:** Targets the gamemode AMX only (filterscripts are
  ignored; multi-AMX is not supported).
- **Required bounds for string `writes`:** Every `writes` entry with
  `type: 's'` must specify either `maxLen` (`> 0`) or `sizeParam` (`>= 1`).
- **Max 512 simultaneous mocked natives** (`MAX_MOCKED_NATIVES`).
- **Bounded call log ring buffer:** Retains up to `PAWN_MOCKER_MAX_CALL_LOG`
  entries (default `1024`); oldest entries are evicted while `callCount` stays
  exact.
- **4 MB buffer caps:** Exceeding `MAX_RECV_BUFFER` or `MAX_SEND_BUFFER`
  disconnects the client cleanly to prevent NDJSON frame desynchronization.
- **JIT plugin caveat:** Disable JIT plugins during unit tests; native table
  patching cannot intercept JIT-compiled machine code calls.
- **CrashDetect compatibility:** Disabling `amx->sysreq_d` without replacing
  `amx->callback` is compatible with CrashDetect.
- **Non-UTF-8 Pawn strings:** Invalid UTF-8 bytes are replaced with `U+FFFD`
  during JSON serialization.
