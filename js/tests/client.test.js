const net = require('net');
const { SampMockClient, P } = require('../client');

function createMockTcpServer(onLine) {
  return new Promise((resolve) => {
    const sockets = new Set();
    const server = net.createServer((socket) => {
      sockets.add(socket);
      socket.on('close', () => sockets.delete(socket));

      let buf = '';
      socket.setEncoding('utf8');
      socket.on('data', (chunk) => {
        buf += chunk;
        let idx;
        while ((idx = buf.indexOf('\n')) >= 0) {
          const line = buf.slice(0, idx).replace(/\r$/, '');
          buf = buf.slice(idx + 1);
          if (!line.trim()) continue;
          const req = JSON.parse(line);
          onLine(req, socket);
        }
      });
    });

    server.listen(0, '127.0.0.1', () => {
      const { port } = server.address();
      resolve({
        port,
        close: () =>
          new Promise((res) => {
            for (const s of sockets) s.destroy();
            server.close(() => res());
          }),
      });
    });
  });
}

describe('SampMockClient unit tests', () => {
  test('normal request-response roundtrip (ping, invoke, getVar, setVar, mockNative, getNativeCalls)', async () => {
    const received = [];
    const server = await createMockTcpServer((req, socket) => {
      received.push(req);
      if (req.action === 'ping') {
        socket.write(JSON.stringify({ id: req.id, ok: true, pong: true }) + '\n');
      } else if (req.action === 'invoke') {
        socket.write(JSON.stringify({ id: req.id, ok: true, name: req.name, return: 42 }) + '\n');
      } else if (req.action === 'getnativecalls') {
        socket.write(JSON.stringify({ id: req.id, ok: true, callCount: 1, calls: [[0, 500]] }) + '\n');
      } else {
        socket.write(JSON.stringify({ id: req.id, ok: true }) + '\n');
      }
    });

    const client = new SampMockClient('127.0.0.1', server.port);
    try {
      await client.connect();
      expect(await client.ping()).toMatchObject({ ok: true, pong: true });

      const inv = await client.invoke('OnPlayerConnect', [P.int(0), P.str('Alice')], { returnType: 'i' });
      expect(inv.return).toBe(42);

      await client.mockNative('GivePlayerMoney', { returnValue: 1, maxCallLog: 10 });
      const calls = await client.getNativeCalls('GivePlayerMoney');
      expect(calls).toEqual([[0, 500]]);

      expect(received[2]).toMatchObject({
        action: 'mocknative',
        name: 'GivePlayerMoney',
        returnValue: 1,
        maxCallLog: 10,
      });
    } finally {
      client.close();
      await server.close();
    }
  });

  test('handles multiple concurrent requests with out-of-order responses matched by id', async () => {
    const held = [];
    const server = await createMockTcpServer((req, socket) => {
      held.push({ req, socket });
      if (held.length === 3) {
        // Reply in reverse order: 3, 1, 2
        const order = [held[2], held[0], held[1]];
        for (const item of order) {
          item.socket.write(
            JSON.stringify({ id: item.req.id, ok: true, name: item.req.name, return: item.req.id * 10 }) + '\n'
          );
        }
      }
    });

    const client = new SampMockClient('127.0.0.1', server.port);
    try {
      await client.connect();
      const [r1, r2, r3] = await Promise.all([
        client.invoke('Fn1'),
        client.invoke('Fn2'),
        client.invoke('Fn3'),
      ]);
      expect(r1).toMatchObject({ name: 'Fn1', return: 10 });
      expect(r2).toMatchObject({ name: 'Fn2', return: 20 });
      expect(r3).toMatchObject({ name: 'Fn3', return: 30 });
    } finally {
      client.close();
      await server.close();
    }
  });

  test('rejects with timeout error when server does not respond', async () => {
    const server = await createMockTcpServer(() => {
      // Intentionally never respond
    });

    const client = new SampMockClient('127.0.0.1', server.port, { timeoutMs: 60 });
    try {
      await client.connect();
      await expect(client.ping()).rejects.toThrow(/timeout/i);
    } finally {
      client.close();
      await server.close();
    }
  });

  test('rejects pending request when server disconnects mid-flight', async () => {
    const server = await createMockTcpServer((_req, socket) => {
      socket.destroy();
    });

    const client = new SampMockClient('127.0.0.1', server.port);
    try {
      await client.connect();
      await expect(client.ping()).rejects.toThrow(/connection/i);
    } finally {
      client.close();
      await server.close();
    }
  });

  test('rejects connect() on socket error (connection refused)', async () => {
    // Bind and immediately close to get an unused localhost port
    const temp = await createMockTcpServer(() => {});
    const unusedPort = temp.port;
    await temp.close();

    const client = new SampMockClient('127.0.0.1', unusedPort);
    await expect(client.connect()).rejects.toThrow();
  });

  test('ignores malformed JSON response and resolves subsequent valid response', async () => {
    const errorSpy = jest.spyOn(console, 'error').mockImplementation(() => {});
    const server = await createMockTcpServer((req, socket) => {
      socket.write('{not-valid-json\n');
      socket.write(JSON.stringify({ id: req.id, ok: true, pong: true }) + '\n');
    });

    const client = new SampMockClient('127.0.0.1', server.port);
    try {
      await client.connect();
      const res = await client.ping();
      expect(res).toMatchObject({ ok: true, pong: true });
      expect(errorSpy).toHaveBeenCalled();
    } finally {
      errorSpy.mockRestore();
      client.close();
      await server.close();
    }
  });

  test('ignores response with unknown request ID and resolves matching request', async () => {
    const server = await createMockTcpServer((req, socket) => {
      socket.write(JSON.stringify({ id: 999999, ok: true, stray: true }) + '\n');
      socket.write(JSON.stringify({ id: req.id, ok: true, pong: true }) + '\n');
    });

    const client = new SampMockClient('127.0.0.1', server.port);
    try {
      await client.connect();
      const res = await client.ping();
      expect(res).toMatchObject({ ok: true, pong: true });
    } finally {
      client.close();
      await server.close();
    }
  });

  test('rejects pending requests immediately when client.close() is called', async () => {
    const server = await createMockTcpServer(() => {
      // Never reply so request stays pending
    });

    const client = new SampMockClient('127.0.0.1', server.port, { timeoutMs: 5000 });
    try {
      await client.connect();
      const pendingPromise = client.ping();
      client.close();
      await expect(pendingPromise).rejects.toThrow(/closed/i);
    } finally {
      await server.close();
    }
  });

  test('attaches auth token when configured and recovers cleanly after reconnect', async () => {
    const server = await createMockTcpServer((req, socket) => {
      if (req.token !== 'dev-secret') {
        socket.write(JSON.stringify({ id: req.id, error: 'unauthorized' }) + '\n');
        return;
      }
      socket.write(JSON.stringify({ id: req.id, ok: true, pong: true }) + '\n');
    });

    const client = new SampMockClient('127.0.0.1', server.port, { token: 'dev-secret' });
    try {
      await client.connect();
      expect(client.isConnected()).toBe(true);
      expect(await client.ping()).toMatchObject({ ok: true, pong: true });

      client.close();
      expect(client.isConnected()).toBe(false);

      // Reconnect and verify requests succeed again
      await client.connect();
      expect(client.isConnected()).toBe(true);
      expect(await client.ping()).toMatchObject({ ok: true, pong: true });
    } finally {
      client.close();
      await server.close();
    }
  });

  test('provides native call inspection helpers and player simulation API', async () => {
    const invoked = [];
    const server = await createMockTcpServer((req, socket) => {
      if (req.action === 'getnativecalls') {
        socket.write(JSON.stringify({
          id: req.id,
          ok: true,
          callCount: 5,
          droppedCalls: 3,
          maxCallLog: 2,
          calls: [[0, 250], [1, 500]],
        }) + '\n');
      } else if (req.action === 'invoke') {
        invoked.push({ name: req.name, params: req.params });
        socket.write(JSON.stringify({ id: req.id, ok: true, name: req.name, return: 1 }) + '\n');
      } else {
        socket.write(JSON.stringify({ id: req.id, ok: true }) + '\n');
      }
    });

    const client = new SampMockClient('127.0.0.1', server.port);
    try {
      await client.connect();

      expect(await client.wasNativeCalled('GivePlayerMoney')).toBe(true);
      expect(await client.getNativeCallCount('GivePlayerMoney')).toBe(5);
      expect(await client.getLastNativeCall('GivePlayerMoney')).toEqual([1, 500]);
      expect(await client.hasNativeCallMatching('GivePlayerMoney', [1, (amt) => amt >= 500])).toBe(true);
      expect(await client.hasNativeCallMatching('GivePlayerMoney', [null, 250])).toBe(true);
      expect(await client.hasNativeCallMatching('GivePlayerMoney', [2, 500])).toBe(false);

      const info = await client.getNativeCallInfo('GivePlayerMoney');
      expect(info).toMatchObject({ callCount: 5, droppedCalls: 3, maxCallLog: 2 });

      const player = client.player(3);
      expect(player.isConnected()).toBe(false);
      await player.connect();
      expect(player.isConnected()).toBe(true);
      await player.spawn();
      await player.say('hello');
      await player.command('/help');
      await player.disconnect(1);
      expect(player.isConnected()).toBe(false);

      expect(invoked.map((x) => x.name)).toEqual([
        'OnPlayerConnect',
        'OnPlayerSpawn',
        'OnPlayerText',
        'OnPlayerCommandText',
        'OnPlayerDisconnect',
      ]);
      expect(invoked[0].params).toEqual([P.int(3)]);
      expect(invoked[2].params).toEqual([P.int(3), P.str('hello')]);
    } finally {
      client.close();
      await server.close();
    }
  });
});
