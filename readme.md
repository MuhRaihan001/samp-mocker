# pawn-mocker

A SA-MP server plugin that exposes a local TCP/JSON bridge for triggering
Pawn gamemode callbacks, reading/writing pubvars, and mocking natives directly
from Node.js. Built for writing gamemode unit tests without a real client.

> **Security Warning:** This plugin is intended **strictly for local testing
> and development**. Its local TCP endpoint (`127.0.0.1:7777` by default) has
> no authentication and allows any local process to invoke callbacks, modify
> pubvars, and mock natives. To mitigate cross-protocol browser attacks (e.g.,
> HTTP `POST` requests carrying JSON in the body), the plugin immediately
> disconnects any client that sends a non-JSON or non-object line. Even with
> this safeguard, **never install this plugin on a production server or in any
> untrusted environment.**

> [!IMPORTANT]
> You need **both parts**: this server plugin (`.dll` / `.so`) and the Node.js
> client from npm ([`pawn-mocker`](https://www.npmjs.com/package/pawn-mocker)).
> Neither one is useful on its own.

## How it works

The plugin opens a non-blocking TCP listener on `127.0.0.1:7777` (configurable
via `PAWN_MOCKER_PORT`) and speaks newline-delimited JSON with a fixed 4 MB
receive buffer limit. Each request is a single JSON object per line; each
response is a single JSON object per line, matched back by an `id` field.

When the gamemode loads (`AmxLoad`), the plugin identifies the gamemode AMX
(ignoring filterscripts) and disables AMX `SYSREQ.D` bytecode caching
(`amx->sysreq_d = 0`) so native calls always resolve through the native table
via `SYSREQ.C`, even if a native was already called before mocking was enabled.

> **Note on default port `7777`:** SA-MP servers listen on **UDP** 7777 by
> default while `pawn-mocker` listens on **TCP** 7777, so they do not conflict
> on the OS. Set `PAWN_MOCKER_PORT` if you prefer another port.

## Building & Installation

### Requirements

- **Target architecture:** **32-bit (x86)** only — SA-MP server plugins must be
  32-bit (`static_assert(sizeof(AMX_NATIVE) == sizeof(ucell))` enforces this at
  compile time).
- **SA-MP Plugin SDK:** The `sdk/` directory is not tracked in git. Clone the
  SA-MP Plugin SDK into `sdk/` before building:

  ```bash
  git clone --depth 1 https://github.com/maddinat0r/samp-plugin-sdk.git sdk
  ```

- **Source files required for compilation:** `index.cpp` (which includes
  `src/*.cpp`) **and** the SA-MP Plugin SDK implementation `sdk/amxplugin.cpp`
  (along with `sdk/plugincommon.h` and `sdk/amx/amx.h`).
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
2. Enable it, keeping any existing plugins:

   - **SA-MP** (`server.cfg`):

     ```
     plugins pawn-mocker.so
     ```

     (or `pawn-mocker.dll` on Windows)

   - **open.mp** (`config.json`): add `"pawn-mocker"` to `pawn.legacy_plugins`.

3. Start the server. You should see:

   ```
   [PAWN-MOCKER] listening on 127.0.0.1:7777 (maxRecvBuffer=4194304 bytes)
   [PAWN-MOCKER] gamemode AMX registered (SYSREQ.D disabled)
   ```

### Optional Environment Variables

- **`PAWN_MOCKER_PORT`** — TCP port to bind on `127.0.0.1` (`1–65535`,
  default `7777`).
- **`PAWN_MOCKER_MAX_CALL_LOG`** — Default maximum number of call log entries
  retained per mocked native in the ring buffer (`>= 0`, default `1024`). Can
  also be overridden per mock via `mockNative(name, { maxCallLog })`.
- **`PAWN_MOCKER_MAX_REQUESTS_PER_TICK`** — Maximum number of NDJSON requests
  processed per SA-MP server `ProcessTick()` (`> 0`, default `32`). Remaining
  buffered requests are processed on subsequent ticks.

## JavaScript / TypeScript Client

Install the client in your own test project (you don't need to clone this
repository to use it):

```bash
npm install --save-dev pawn-mocker jest
```

### Quick start

Add this to your gamemode, then compile it and restart the server:

```pawn
forward HaloNode();
public HaloNode()
{
    print("Hai Nodejs");
    return 1;
}
```

Create `tests/halo.test.js`:

```js
const { SampMockClient } = require('pawn-mocker');

describe('HaloNode', () => {
  const client = new SampMockClient('127.0.0.1', 7777);

  beforeAll(() => client.connect());
  afterAll(async () => {
    await client.resetMocks();
    client.close();
  });

  test('prints a greeting', async () => {
    await client.mockNative('print', { paramTypes: ['s'] });

    const result = await client.invoke('HaloNode');

    expect(result.return).toBe(1);
    expect(await client.getNativeCalls('print')).toEqual([['Hai Nodejs']]);
  });
});
```

Run it while the server is running:

```bash
npx jest --runInBand
```

### Usage examples

```js
const { SampMockClient, P } = require('pawn-mocker');

const client = new SampMockClient('127.0.0.1', 7777);

await client.connect();

// 1. Trigger a public callback in the gamemode
await client.invoke('OnPlayerConnect', [P.int(0)]);

// Public callback returning Float:
const dist = await client.invoke(
  'GetDistanceToBase',
  [P.int(0)],
  { returnType: 'f' }
);

// 2. Read / write pubvars (int, float, or string)
const { value } = await client.getVar('gGameState', 'i');
await client.setVar('gGameState', 1, 'i');
await client.setVar('gServerTitle', 'Test Mode', 's', { maxLen: 64 });

// 3. Mock an integer-returning native (default returnType is 'i')
await client.mockNative('GetPlayerMoney', { returnValue: 5000 });

// 4. Mock a Float-returning native using returnType: 'f'
await client.mockNative('GetPlayerDistanceFromPoint', {
  returnValue: 42.5,
  returnType: 'f',
});

// 5. Mock out-parameters (with sizeParam / maxLen clamping for strings)
await client.mockNative('GetPlayerName', {
  returnValue: 8,
  writes: [{ param: 2, type: 's', value: 'TestUser', sizeParam: 3 }],
});

// 6. Inspect or clear recorded calls
const calls = await client.getNativeCalls('GetPlayerMoney');
await client.clearNativeCalls('GetPlayerMoney');

// 7. Restore a single native or reset all mocks
await client.unmockNative('GetPlayerMoney');
await client.resetMocks();

client.close();
```

`P.int`, `P.float`, and `P.str` build tagged parameters for `invoke()`, since
the plugin validates and converts every argument before pushing onto the AMX
stack.

### API Reference

| Method | Description |
| --- | --- |
| `connect()` / `close()` | Connect to or disconnect from the plugin TCP bridge. |
| `invoke(name, params?, options?)` | Invoke a `public` Pawn function (`options: { returnType?: 'i' \| 'f' }`). |
| `getVar(name, type?)` | Read a `pubvar` (`type`: `'i'`, `'f'`, or `'s'`). |
| `setVar(name, value, type?, options?)` | Write a `pubvar` (`type`: `'i'`, `'f'`, or `'s'`; `options.maxLen` clamps strings). |
| `mockNative(name, options?)` | Mock a native (`returnValue`, `returnType?: 'i' \| 'f'`, `writes`, `paramTypes`, `maxCallLog`). |
| `unmockNative(name)` | Restore a mocked native back to its original address. |
| `getNativeCalls(name)` | Return recorded call arguments for a mocked native. |
| `clearNativeCalls(name)` | Clear recorded calls without removing the mock. |
| `resetMocks()` | Restore all mocked natives back to their original addresses. |
| `ping()` | Health check (`{ ok: true, pong: true }`). |

## Testing

- **C++ unit tests** (`tests/test_mocker.cpp`) — run in-process without a
  SA-MP server; verify gamemode vs filterscript detection, `SYSREQ.D`
  prevention, integer/float return mocking, parameter `writes`, call log ring
  buffer eviction, strict mock config validation, non-UTF-8 serialization,
  atomic `invoke` stack/heap rollback, per-tick request budget, and buffer
  overflow disconnect/reconnect:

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
  locally with a mock TCP server (no SA-MP server required):

  ```bash
  cd js && npm test
  ```

- **SA-MP server integration tests** (`tests/test_gamemode.pwn` + `js/test/`) —
  require a running local SA-MP server with `pawn-mocker` loaded (not executed
  in CI). Always run Jest with `--runInBand` because the plugin accepts only
  one TCP client connection at a time:

  ```bash
  cd js && npx jest test/ --runInBand
  # or: npm run test:integration
  ```

## Limitations

- **Single client connection:** The plugin accepts only one TCP client at a
  time; a new connection replaces the previous one. When running multiple Jest
  test files against a live server, run Jest sequentially with `--runInBand`
  (`npx jest --runInBand`) so parallel workers do not disconnect each other.
- **Required bounds for string `writes`:** Every `writes` entry with
  `type: 's'` must specify either `maxLen` (`> 0`) or `sizeParam` (`>= 1`) to
  prevent overwriting adjacent AMX memory.
- Targets the **gamemode AMX only** (filterscripts are ignored). Multi-AMX is
  not supported.
- Up to **512** natives can be mocked simultaneously (`MAX_MOCKED_NATIVES`).
- **Call log ring buffer:** Each mocked native retains up to
  `PAWN_MOCKER_MAX_CALL_LOG` entries (default `1024`, or per-mock `maxCallLog`).
  When capacity is reached, the oldest entries are overwritten while
  `callCount` continues tracking the exact total number of calls (and
  `droppedCalls` reports how many entries were evicted).
- **Per-tick request limit:** Up to `PAWN_MOCKER_MAX_REQUESTS_PER_TICK`
  requests (default `32`) are processed per `ProcessTick()` so large batches
  do not stall the game server tick; remaining requests stay queued for the
  next tick.
- **Buffer overflow handling:** Receive and send buffers are each capped at
  **4 MB** (`MAX_RECV_BUFFER` / `MAX_SEND_BUFFER`). If a client exceeds either
  limit, the plugin disconnects that client and clears its buffers to prevent
  NDJSON frame desynchronization; new connections are accepted immediately.
- **JIT plugin caveat:** If a JIT plugin (`AMX_FLAG_JITC`) compiles AMX
  bytecode to native machine code, native table patching may not intercept
  JIT-compiled calls. Disable JIT during unit tests.
- **CrashDetect compatibility:** Disabling `amx->sysreq_d` without replacing
  `amx->callback` is compatible with CrashDetect.
- Non-UTF-8 bytes in Pawn strings are replaced with the Unicode replacement
  character (`U+FFFD`) during JSON serialization.