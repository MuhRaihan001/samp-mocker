const { SampMockClient, P } = require('../client');

/**
 * End-to-end test against tests/test_gamemode.pwn running on a local SA-MP server.
 * Verifies SYSREQ.D bypass prevention: calling a native BEFORE mocking must not
 * prevent subsequent calls from routing to the mock trampoline.
 */
describe('Native Mocking (SYSREQ.D & Float return)', () => {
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

  test('native called before mock still routes to mock after mockNative', async () => {
    // 1. Call original native BEFORE mock is enabled
    const before = await client.invoke('TestCallGetMaxPlayers');
    expect(before.ok).toBe(true);
    expect(before.return).toBeGreaterThan(0); // real server maxplayers

    // 2. Enable mock for the same native
    await client.mockNative('GetMaxPlayers', { returnValue: 999 });

    // 3. Call the same native again -> must hit mock
    const after = await client.invoke('TestCallGetMaxPlayers');
    expect(after.ok).toBe(true);
    expect(after.return).toBe(999);

    const calls = await client.getNativeCalls('GetMaxPlayers');
    expect(calls).toHaveLength(1);

    // 4. Unmock -> must return original value again
    await client.unmockNative('GetMaxPlayers');
    const restored = await client.invoke('TestCallGetMaxPlayers');
    expect(restored.return).toBe(before.return);
  });

  test('supports Float return values via returnType: "f"', async () => {
    await client.mockNative('GetPlayerDistanceFromPoint', {
      returnValue: 42.5,
      returnType: 'f',
    });

    const res = await client.invoke(
      'TestCallDistance',
      [P.int(0), P.float(1.0), P.float(2.0), P.float(3.0)],
      { returnType: 'f' }
    );
    expect(res.ok).toBe(true);
    expect(res.return).toBeCloseTo(42.5, 4);
  });
});
