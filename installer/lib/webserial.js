// WaveX UV-5R Mini installer: the cable, through Chrome's or Edge's Web Serial.
// WaveX / wavexradio.com. Our own code. Same calls as the practice line (pipe.js Endpoint), so the update and backup
// code runs unchanged on both.
//
// Reading runs in its own loop and wakes whoever waits as soon as bytes arrive, so answers never wait on a timer (a
// hidden tab's timers run only once a second). pause() spins on MessageChannel messages, which are not slowed down.

export const CABLE_FILTERS = [
  { usbVendorId: 0x1A86 },                       // CH340 / CH341 (the usual K1 cable)
  { usbVendorId: 0x067B },                       // Prolific PL2303
  { usbVendorId: 0x10C4 },                       // Silicon Labs CP210x
  { usbVendorId: 0x0403 },                       // FTDI
  { usbVendorId: 0x1209, usbProductId: 0x7388 }, // NA6D AIOC (All-In-One-Cable)
];

const RECOVERABLE = new Set(['BreakError', 'FramingError', 'ParityError', 'BufferOverrunError']);

export class SerialLink {
  constructor(port) { this.port = port; this.chunks = []; this.waiters = []; this.error = null; this.open_ = false; }

  static supported() { return typeof navigator !== 'undefined' && 'serial' in navigator; }
  static async pick() { return new SerialLink(await navigator.serial.requestPort({ filters: CABLE_FILTERS })); }

  /** Open at a rate. signals: { dtr, rts } (update mode wants both low; the programming link both high). */
  async open(baud, signals = {}) {
    await this.port.open({ baudRate: baud, dataBits: 8, stopBits: 1, parity: 'none', flowControl: 'none', bufferSize: 8192 });
    this.open_ = true; this.baud = baud; this.error = null; this.chunks = [];
    try { await this.port.setSignals({ dataTerminalReady: !!signals.dtr, requestToSend: !!signals.rts }); } catch (e) { /* some drivers refuse */ }
    this.writer = this.port.writable.getWriter();
    this.loopDone = this.loop();
  }
  /** Read until the port closes. A line error (a break, framing, parity or overrun error: likely while the radio is
   *  switched off and on with the cable in) ends only that stream: Chrome gives a new one, and reading goes on. */
  async loop() {
    while (this.open_ && this.port.readable) {
      this.reader = this.port.readable.getReader();
      try {
        while (true) {
          const { value, done } = await this.reader.read();
          if (done) return;
          if (value && value.length) { this.chunks.push({ bytes: value, at: performance.now() }); this.wake(); }
        }
      } catch (e) {
        if (!RECOVERABLE.has(e && e.name)) { this.error = e; this.wake(); return; }
        this.lineErrors = (this.lineErrors || 0) + 1;
        if (this.onLineError) this.onLineError(e.name);
      } finally {
        try { this.reader.releaseLock(); } catch (e) { /* closed */ }
      }
    }
    if (this.open_ && !this.port.readable) { this.error = new Error('the cable was unplugged'); this.wake(); }
  }
  wake() { const w = this.waiters; this.waiters = []; for (const f of w) f(); }
  async close() {
    if (!this.open_) return;
    this.open_ = false;
    try { await this.reader.cancel(); } catch (e) { /* gone */ }
    try { await this.loopDone; } catch (e) { /* gone */ }
    try { this.writer.releaseLock(); } catch (e) { /* gone */ }
    try { await this.port.close(); } catch (e) { /* gone */ }
  }

  now() { return performance.now(); }
  pause(ms) {
    return new Promise(res => {
      const end = performance.now() + ms;
      const ch = new MessageChannel();
      ch.port1.onmessage = () => { if (performance.now() >= end) { ch.port1.close(); res(); } else ch.port2.postMessage(0); };
      ch.port2.postMessage(0);
    });
  }
  async write(bytes) {
    if (this.error) throw this.error;
    await this.writer.write(bytes);
  }
  avail() { return this.chunks.reduce((s, c) => s + c.bytes.length, 0); }
  takeAll() {
    const out = new Uint8Array(this.avail()); let o = 0;
    for (const c of this.chunks) { out.set(c.bytes, o); o += c.bytes.length; }
    this.chunks = [];
    return out;
  }
  takeN(n) {
    const at = this.chunks.length ? this.chunks[this.chunks.length - 1].at : performance.now();
    const all = this.takeAll();
    if (all.length > n) this.chunks = [{ bytes: all.slice(n), at }];
    return all.slice(0, n);
  }
  /** The chunks that have arrived, each with its arrival time; waits up to ms for one (0: what is there now). */
  async readChunks(ms) {
    if (this.error && !this.chunks.length) throw this.error;
    if (!this.chunks.length && ms > 0) await this.waitData(ms);
    if (this.error && !this.chunks.length) throw this.error;
    const c = this.chunks; this.chunks = [];
    return c;
  }
  waitData(ms) {
    return new Promise(res => {
      let done = false;
      const id = setTimeout(() => { if (!done) { done = true; res(false); } }, ms);
      this.waiters.push(() => { if (!done) { done = true; clearTimeout(id); res(true); } });
    });
  }
  async read(ms) {
    if (this.error) throw this.error;
    if (!this.avail() && ms > 0) await this.waitData(ms);
    if (this.error && !this.avail()) throw this.error;
    return this.avail() ? this.takeAll() : null;
  }
  async readBytes(n, ms) {
    const end = performance.now() + ms;
    while (this.avail() < n) {
      if (this.error) throw this.error;
      const left = end - performance.now();
      if (left <= 0 || !await this.waitData(left)) break;
    }
    return this.avail() >= n ? this.takeN(n) : null;
  }
  async drain() { this.chunks = []; }
}
