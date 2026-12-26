# pawn-mocker

A SA-MP server plugin that exposes a local TCP/JSON bridge for triggering
Pawn gamemode callbacks, reading/writing pubvars, and mocking natives directly
from Node.js. Built for writing gamemode unit tests without a real client.

> **Security Warning:** This plugin is intended **strictly for local testing
> and development**. Its local TCP endpoint (`127.0.0.1:7777` by default) has
> no authentication and allows any local process to invoke callbacks, modify
> pubvars, and mock natives. **Never install this plugin on a production server
> or in any untrusted environment.**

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
   SA-MP server's `plugins/` folder.
2. Add it to `server.cfg` (keeping any existing plugins):

   ```
   plugins pawn-mocker.so
   ```

   (or `pawn-mocker.dll` on Windows)

3. Link or require the Node.js client from `js/`:

   ```bash
   cd js && npm link
   ```

4. Start the SA-MP server. You should see:

   ```
   [PAWN-MOCKER] listening on 127.0.0.1:7777 (maxRecvBuffer=4194304 bytes)
   [PAWN-MOCKER] gamemode AMX registered (SYSREQ.D disabled)
   ```

### Optional Environment Variable

- **`PAWN_MOCKER_PORT`** — TCP port to bind on `127.0.0.1` (`1–65535`,
  default `7777`).

## JavaScript / TypeScript Client (`js/client.js`)

```js
const { SampMockClient, P } = require('pawn-mocker'); // or require('./js/client')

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
| `mockNative(name, options?)` | Mock a native (`returnValue`, `returnType?: 'i' \| 'f'`, `writes`, `paramTypes`). |
| `unmockNative(name)` | Restore a mocked native back to its original address. |
| `getNativeCalls(name)` | Return recorded call arguments for a mocked native. |
| `clearNativeCalls(name)` | Clear recorded calls without removing the mock. |
| `resetMocks()` | Restore all mocked natives back to their original addresses. |
| `ping()` | Health check (`{ ok: true, pong: true }`). |

## Testing

- **C++ unit/integration tests** (`tests/test_mocker.cpp`) verify gamemode vs
  filterscript detection, `SYSREQ.D` prevention (calling a native before and
  after mock activation), Float return mocking, non-UTF-8 string serialization,
  and atomic `invoke` stack/heap safety.
- **SA-MP server end-to-end test** (`tests/test_gamemode.pwn` +
  `js/test/mock_native.test.js`) can be compiled with `pawncc` and run against
  a local SA-MP server with `npx jest`.

## Limitations

- Targets the **gamemode AMX only** (filterscripts are ignored). Multi-AMX is
  not supported.
- Up to **512** natives can be mocked simultaneously (`MAX_MOCKED_NATIVES`).
- Fixed **4 MB** receive buffer limit (`MAX_RECV_BUFFER`).
- **JIT plugin caveat:** If a JIT plugin (`AMX_FLAG_JITC`) compiles AMX
  bytecode to native machine code, native table patching may not intercept
  JIT-compiled calls. Disable JIT during unit tests.
- **CrashDetect compatibility:** Disabling `amx->sysreq_d` without replacing
  `amx->callback` is compatible with CrashDetect.
- Non-UTF-8 bytes in Pawn strings are replaced with the Unicode replacement
  character (`U+FFFD`) during JSON serialization.
