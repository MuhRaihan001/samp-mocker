const net = require('net');

class PlayerSimulator {
  constructor(client, playerid) {
    this.client = client;
    this.id = playerid;
    this._connected = false;
  }

  async connect() {
    const res = await this.client.invoke('OnPlayerConnect', [P.int(this.id)]);
    this._connected = true;
    return res;
  }

  async disconnect(reason = 1) {
    const res = await this.client.invoke('OnPlayerDisconnect', [P.int(this.id), P.int(reason)]);
    this._connected = false;
    return res;
  }

  spawn() {
    return this.client.invoke('OnPlayerSpawn', [P.int(this.id)]);
  }

  death(killerid = 65535, reason = 0) {
    return this.client.invoke('OnPlayerDeath', [P.int(this.id), P.int(killerid), P.int(reason)]);
  }

  say(text) {
    return this.client.invoke('OnPlayerText', [P.int(this.id), P.str(text)]);
  }

  command(cmdtext) {
    return this.client.invoke('OnPlayerCommandText', [P.int(this.id), P.str(cmdtext)]);
  }

  isConnected() {
    return this._connected;
  }
}

class SampMockClient {
  constructor(host = '127.0.0.1', port = 7777, opts = {}) {
    this.host = host;
    this.port = port;
    this.socket = null;
    this.buffer = '';
    this.pending = new Map();
    this.nextId = 1;
    this.timeoutMs = opts.timeoutMs ?? 5000;
    this.verbose = opts.verbose ?? false;
    this.token = opts.token ?? null;
  }

  isConnected() {
    return Boolean(this.socket && !this.socket.destroyed);
  }

  connect() {
    return new Promise((resolve, reject) => {
      let settled = false;
      const socket = net.createConnection(this.port, this.host, () => {
        if (settled) return;
        settled = true;
        clearTimeout(connectTimer);
        resolve();
      });

      const connectTimer = setTimeout(() => {
        if (settled) return;
        settled = true;
        socket.destroy();
        if (this.socket === socket) this.socket = null;
        reject(new Error(`timeout (${this.timeoutMs}ms) connecting to ${this.host}:${this.port}`));
      }, this.timeoutMs);

      this.socket = socket;
      this.buffer = '';
      socket.setEncoding('utf8');

      socket.on('error', (err) => {
        clearTimeout(connectTimer);
        if (!settled) {
          settled = true;
          reject(err);
        }
        if (this.socket === socket) {
          this._rejectAllPending(err);
        }
      });

      socket.on('data', (chunk) => {
        if (this.socket === socket) {
          this._onData(chunk);
        }
      });

      socket.on('close', () => {
        clearTimeout(connectTimer);
        if (this.socket === socket) {
          this.socket = null;
          this._rejectAllPending(new Error('connection to pawn-mocker lost'));
        }
      });
    });
  }

  _rejectAllPending(err) {
    for (const [, req] of this.pending) {
      clearTimeout(req.timer);
      req.reject(err);
    }
    this.pending.clear();
  }

  _onData(chunk) {
    this.buffer += chunk;
    let idx;

    while ((idx = this.buffer.indexOf('\n')) >= 0) {
      const line = this.buffer.slice(0, idx).replace(/\r$/, '');
      this.buffer = this.buffer.slice(idx + 1);

      if (!line.trim()) continue;

      let resp;
      try {
        resp = JSON.parse(line);
        if (this.verbose) console.log('RESP', resp);
      } catch {
        console.error('plugin response is not valid JSON, ignoring:', line);
        continue;
      }

      const id = resp.id;

      if (id === undefined || !this.pending.has(id)) {
        if (this.verbose) {
          console.warn('response without matching pending request id:', resp);
        }
        continue;
      }

      const req = this.pending.get(id);
      this.pending.delete(id);
      clearTimeout(req.timer);

      if (resp.error) req.reject(new Error(resp.error));
      else req.resolve(resp);
    }
  }

  _send(payload) {
    if (!this.socket || this.socket.destroyed) {
      return Promise.reject(new Error('not connected yet, call .connect() first'));
    }

    const id = this.nextId++;
    const fullPayload = this.token !== null
      ? { ...payload, token: this.token, id }
      : { ...payload, id };

    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        this.pending.delete(id);
        reject(new Error(`timeout (${this.timeoutMs}ms) waiting for response to action "${payload.action}"`));
      }, this.timeoutMs);

      this.pending.set(id, { resolve, reject, timer });
      this.socket.write(JSON.stringify(fullPayload) + '\n');
    });
  }

  invoke(name, params = [], options = {}) {
    return this._send({
      action: 'invoke',
      name,
      params,
      returnType: options.returnType,
    });
  }

  getVar(name, type = 'i') {
    return this._send({
      action: 'getvar',
      name,
      type,
    });
  }

  setVar(name, value, type = 'i', options = {}) {
    return this._send({
      action: 'setvar',
      name,
      value,
      type,
      maxLen: options.maxLen,
    });
  }

  mockNative(name, options = {}) {
    return this._send({
      action: 'mocknative',
      name,
      returnValue: options.returnValue,
      returnType: options.returnType,
      writes: options.writes,
      when: options.when,
      maxCallLog: options.maxCallLog,
      // Type of each parameter for this native, index 0 = first param.
      // Example mysql_tquery(handle, query, callback, format, ...vararg):
      // ['i', 's', 's', 's'] -> param 3 (callback) & param 4 (format) will be
      // decoded as strings in getNativeCalls(), instead of raw AMX addresses.
      paramTypes: options.paramTypes,
    });
  }

  unmockNative(name) {
    return this._send({
      action: 'unmocknative',
      name,
    });
  }

  async getNativeCallInfo(name) {
    const resp = await this._send({
      action: 'getnativecalls',
      name,
    });
    return {
      callCount: resp.callCount ?? (resp.calls ? resp.calls.length : 0),
      droppedCalls: resp.droppedCalls ?? 0,
      maxCallLog: resp.maxCallLog ?? 0,
      calls: resp.calls || [],
    };
  }

  async getNativeCalls(name) {
    const info = await this.getNativeCallInfo(name);
    return info.calls;
  }

  async getNativeCallCount(name) {
    const info = await this.getNativeCallInfo(name);
    return info.callCount;
  }

  async wasNativeCalled(name) {
    return (await this.getNativeCallCount(name)) > 0;
  }

  async getLastNativeCall(name) {
    const calls = await this.getNativeCalls(name);
    return calls.length > 0 ? calls[calls.length - 1] : null;
  }

  async hasNativeCallMatching(name, expectedArgs) {
    const calls = await this.getNativeCalls(name);
    return calls.some((actual) => {
      if (expectedArgs.length > actual.length) return false;
      return expectedArgs.every((matcher, idx) => {
        if (matcher === null || matcher === undefined) return true;
        if (typeof matcher === 'function') return Boolean(matcher(actual[idx]));
        return actual[idx] === matcher;
      });
    });
  }

  clearNativeCalls(name) {
    return this._send({
      action: 'clearnativecalls',
      name,
    });
  }

  resetMocks() {
    return this._send({ action: 'resetmocks' });
  }

  ping() {
    return this._send({ action: 'ping' });
  }

  player(playerid) {
    return new PlayerSimulator(this, playerid);
  }

  close() {
    this._rejectAllPending(new Error('connection closed by client'));
    if (this.socket) {
      const socket = this.socket;
      this.socket = null;
      this.buffer = '';
      socket.end();
    }
  }
}

const P = {
  int: (value) => ({ type: 'i', value }),
  float: (value) => ({ type: 'f', value }),
  str: (value) => ({ type: 's', value }),
};

module.exports = { SampMockClient, PlayerSimulator, P };
