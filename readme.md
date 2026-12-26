# pawn-mocker

A SA-MP server plugin that exposes a local TCP/JSON bridge for triggering
Pawn callbacks, reading/writing pubvars, spying on natives, and mocking
natives directly from Node.js. Built for writing gamemode and filterscript
unit tests without a real client.

## How it works

The plugin opens a non-blocking TCP listener on `127.0.0.1:7777` (configurable
via `PAWN_MOCKER_PORT`) and speaks newline-delimited JSON. Each request is a
single JSON object per line; each response is a single JSON object per line,
matched back by an `id` field.

> **Note on default port `7777`:** SA-MP servers listen on **UDP** 7777 by
> default while `pawn-mocker` listens on **TCP** 7777, so they do not conflict
> on the OS. If you prefer a separate port (or have firewall rules on 7777),
> set `PAWN_MOCKER_PORT` to another port such as `7778`.

From Node.js you connect with the bundled client (`js/client.js`, with
TypeScript definitions in `js/client.d.ts`) and can:

- invoke any `public` callback in the gamemode or loaded filterscripts
  (supporting `int` and `Float` return values)
- read/write `pubvar` values (`int`, `float`, and `string`)
- mock a native — override its return value (`int` or `Float`), return
  sequential responses across multiple calls, and safely write to its
  out-parameters (`int`, `float`, or `string` with `maxLen` / `sizeParam`
  bounds clamping)
- spy on a native (passthrough mode) — log all calls while still executing the
  real native implementation
- inspect or clear recorded native calls, and reset mocks per AMX or globally

## Building & Installation

SA-MP server plugins must be compiled as **32-bit (x86)** binaries (the plugin
includes a `static_assert` guard against 64-bit builds).

### Prerequisites

Place the SA-MP Plugin SDK inside `sdk/` (containing `sdk/amxplugin.cpp`,
`sdk/plugincommon.h`, and `sdk/amx/amx.h`).

### Build with CMake

**Windows (MSVC, 32-bit):**

```powershell
cmake -S . -B build -A Win32
cmake --build build --config Release
# Output: build/Release/pawn-mocker.dll
```

**Linux (GCC, 32-bit):**

```bash
# Requires g++-multilib on 64-bit Linux
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
# Output: build/pawn-mocker.so
```

A GitHub Actions workflow is also included at `.github/workflows/build.yml`
to build `.dll` and `.so` artifacts automatically.

### Server Setup

1. Copy the compiled binary (`pawn-mocker.dll` on Windows or `pawn-mocker.so`
   on Linux) into your SA-MP server's `plugins/` folder.
2. Add it to `server.cfg` (keeping any existing plugins):

   ```
   plugins pawn-mocker.so
   ```

   (or `pawn-mocker.dll` on Windows)

3. Install/link the Node.js client from `js/`:

   ```bash
   cd js && npm link
   ```

   Or require `js/client.js` directly in your test project, and install Jest:

   ```bash
   npm install --save-dev jest
   ```

4. Start the SA-MP server. You should see in the console:

   ```
   [PAWN-MOCKER] listening on 127.0.0.1:7777 (maxRecvBuffer=4194304 bytes)
   ```

No gamemode-side code changes are required — the plugin hooks purely at the
AMX/native level.

### Configuration

- **`PAWN_MOCKER_PORT`** — TCP port to bind on `127.0.0.1` (`1–65535`,
  default `7777`).
- **`PAWN_MOCKER_MAX_RECV_BUFFER`** — Maximum receive buffer size in bytes at
  startup (default `4194304`, i.e. 4 MB).
- The receive buffer limit can also be updated at runtime with
  `client.setConfig({ maxRecvBuffer })` and inspected with `client.getConfig()`.

## JavaScript / TypeScript Client (`js/client.js`)

```js
const { SampMockClient, P } = require('pawn-mocker'); // or require('./js/client')

const client = new SampMockClient('127.0.0.1', 7777);

await client.connect();

// 1. Trigger a public callback
const res = await client.invoke('OnPlayerConnect', [P.int(0)]);
// For callbacks returning Float:
const dmg = await client.invoke('GetDamageMultiplier', [P.int(0)], { returnType: 'f' });

// 2. Read / write pubvars (int, float, or string)
const { value } = await client.getVar('gGameState', 'i');
await client.setVar('gGameState', 1, 'i');
await client.setVar('gServerTitle', 'Test Mode', 's', { maxLen: 64 });

// 3. Mock a native (return value + out-params + float return + sequence)
await client.mockNative('GetPlayerMoney', { returnValue: 5000 });

await client.mockNative('GetPlayerHealth', {
  returnValue: 1,
  writes: [{ param: 2, type: 'f', value: 75.5 }],
});

// Safe string out-param write clamped by Pawn's size argument (param 3 = len)
await client.mockNative('GetPlayerName', {
  returnValue: 8,
  writes: [{ param: 2, type: 's', value: 'TestUser', sizeParam: 3 }],
});

// Float-returning native
await client.mockNative('GetPlayerDistanceFromPoint', {
  returnValue: 12.5,
  returnType: 'f',
});

// Sequential responses (call #1 -> 0, call #2 -> 500, call #3+ -> fallback 1000)
await client.mockNative('GetPlayerMoney', {
  sequence: [0, 500],
  returnValue: 1000,
});

// 4. Spy on a native (logs calls while still running the real native)
await client.spyNative('SendClientMessage', {
  paramTypes: ['i', 'i', 's'],
});

// 5. Inspect & manage recorded calls
const calls = await client.getNativeCalls('SendClientMessage');
await client.clearNativeCalls('SendClientMessage');

// 6. Restore a single native or reset all mocks/spies
await client.unmockNative('GetPlayerMoney');
await client.resetMocks();

// 7. Multi-AMX / Filterscript support
const { amx } = await client.listAmx();
// Target a specific AMX by index (0 = default / first loaded AMX)
await client.invoke('OnFilterScriptCustomCb', [P.int(1)], { amxIndex: 1 });

client.close();
```

`P.int`, `P.float`, and `P.str` build tagged parameters for `invoke()` (and
its aliases `trigger()` / `mockCallback()`), since the plugin needs each
argument's type (`i`, `f`, `s`) to push it onto the AMX stack properly.

### API Summary

| Method | Description |
| --- | --- |
| `connect()` / `close()` | Connect to or disconnect from the plugin TCP bridge. |
| `invoke(name, params?, options?)` | Invoke a `public` Pawn function (`options: { returnType?: 'i' \| 'f', amxIndex?: number }`). Aliases: `trigger`, `mockCallback`. |
| `getVar(name, type?, options?)` | Read a `pubvar` (`type`: `'i'`, `'f'`, or `'s'`). |
| `setVar(name, value, type?, options?)` | Write a `pubvar` (`type`: `'i'`, `'f'`, or `'s'`; `options.maxLen` clamps strings). |
| `mockNative(name, options?)` | Mock a native (`returnValue`, `returnType`, `writes`, `sequence`, `paramTypes`, `amxIndex`). |
| `spyNative(name, options?)` | Spy on a native in passthrough mode (`paramTypes`, `amxIndex`). |
| `unmockNative(name, options?)` | Restore a mocked or spied native back to its original address. |
| `getNativeCalls(name, options?)` | Return recorded call arguments for a mocked/spied native. |
| `clearNativeCalls(name, options?)` | Clear recorded calls without removing the mock/spy. |
| `resetMocks(options?)` | Restore all mocks/spies (globally, or for a single `amxIndex`). |
| `listAmx()` | List all loaded AMX instances and their native counts. |
| `getConfig()` / `setConfig({ maxRecvBuffer })` | Read or update runtime server configuration. |
| `ping()` | Health check (`{ ok: true, pong: true }`). |

## Example Unit Test (Jest)

```js
const { SampMockClient, P } = require('../client');

describe('OnPlayerConnect', () => {
  let client;

  beforeAll(async () => {
    client = new SampMockClient();
    await client.connect();
  });

  afterAll(() => {
    client.close();
  });

  afterEach(async () => {
    await client.resetMocks();
  });

  test('gives a new player starting money', async () => {
    await client.mockNative('GetPlayerMoney', { returnValue: 0 });
    await client.mockNative('GivePlayerMoney');

    await client.invoke('OnPlayerConnect', [P.int(0)]);

    const calls = await client.getNativeCalls('GivePlayerMoney');
    expect(calls).toHaveLength(1);
    expect(calls[0]).toEqual([0, 500]); // playerid, amount
  });

  test('rejects invalid nickname format', async () => {
    await client.mockNative('GetPlayerName', {
      returnValue: 3,
      writes: [{ param: 2, type: 's', value: 'bad', sizeParam: 3 }],
    });

    const result = await client.invoke('OnPlayerConnect', [P.int(1)]);
    expect(result.return).toBe(1);
  });
});
```

Run it with:

```bash
npx jest
```

## Notes

- All loaded AMX instances (gamemode + filterscripts) are tracked in load
  order; index `0` is the default target when `amxIndex` is omitted. Unloading
  an AMX automatically restores and clears its mocks via `AmxUnload`.
- Up to `512` natives can be mocked or spied simultaneously
  (`MAX_MOCKED_NATIVES`).
- String `writes` should specify `sizeParam` (the 1-based index of the Pawn
  buffer-size parameter) or `maxLen` to prevent overwriting adjacent AMX
  memory.
