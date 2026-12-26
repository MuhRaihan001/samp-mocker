const net = require('net');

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
  }

  connect() {
    return new Promise((resolve, reject) => {
      let settled = false;
      const socket = net.createConnection(this.port, this.host, () => {
        settled = true;
        resolve();
      });
      this.socket = socket;
      socket.setEncoding('utf8');

      socket.on('error', (err) => {
        if (!settled) {
          settled = true;
          reject(err);
        }
        this._rejectAllPending(err);
      });

      socket.on('data', (chunk) => this._onData(chunk));

      socket.on('close', () => {
        if (this.socket === socket) {
          this.socket = null;
        }
        this._rejectAllPending(new Error('connection to pawn-mocker lost'));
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
    const fullPayload = { ...payload, id };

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
      amxIndex: options.amxIndex,
    });
  }

  trigger(name, params = [], options = {}) {
    return this.invoke(name, params, options);
  }

  mockCallback(name, params = [], options = {}) {
    return this.invoke(name, params, options);
  }

  getVar(name, type = 'i', options = {}) {
    return this._send({
      action: 'getvar',
      name,
      type,
      amxIndex: options.amxIndex,
    });
  }

  setVar(name, value, type = 'i', options = {}) {
    return this._send({
      action: 'setvar',
      name,
      value,
      type,
      maxLen: options.maxLen,
      amxIndex: options.amxIndex,
    });
  }

  mockNative(name, options = {}) {
    return this._send({
      action: 'mocknative',
      name,
      returnValue: options.returnValue,
      returnType: options.returnType,
      writes: options.writes,
      sequence: options.sequence,
      // Type of each parameter for this native, index 0 = first param.
      // Example mysql_tquery(handle, query, callback, format, ...vararg):
      // ['i', 's', 's', 's'] -> param 3 (callback) & param 4 (format) will be
      // decoded as strings in getNativeCalls(), instead of raw AMX addresses.
      paramTypes: options.paramTypes,
      amxIndex: options.amxIndex,
    });
  }

  spyNative(name, options = {}) {
    return this._send({
      action: 'spynative',
      name,
      paramTypes: options.paramTypes,
      amxIndex: options.amxIndex,
    });
  }

  unmockNative(name, options = {}) {
    return this._send({
      action: 'unmocknative',
      name,
      amxIndex: options.amxIndex,
    });
  }

  async getNativeCalls(name, options = {}) {
    const resp = await this._send({
      action: 'getnativecalls',
      name,
      amxIndex: options.amxIndex,
    });
    return resp.calls || [];
  }

  clearNativeCalls(name, options = {}) {
    return this._send({
      action: 'clearnativecalls',
      name,
      amxIndex: options.amxIndex,
    });
  }

  resetMocks(options = {}) {
    return this._send({
      action: 'resetmocks',
      amxIndex: options.amxIndex,
    });
  }

  listAmx() {
    return this._send({ action: 'listamx' });
  }

  ping() {
    return this._send({ action: 'ping' });
  }

  setConfig(options = {}) {
    return this._send({ action: 'setconfig', maxRecvBuffer: options.maxRecvBuffer });
  }

  getConfig() {
    return this._send({ action: 'getconfig' });
  }

  close() {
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

module.exports = { SampMockClient, P };
