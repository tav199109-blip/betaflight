// A WebUSB-like mock of the STM32F405 ROM DfuSe bootloader (AN3156), for tests.
const { DFU, parseDfuMemoryLayout, DEFAULT_F4_LAYOUT } = require('./flash_core.js');

class MockDfuSe {
  constructor({ transferSize = 2048, layout = DEFAULT_F4_LAYOUT } = {}) {
    this.layoutText = layout;
    this.layout = parseDfuMemoryLayout(layout);
    this.flash = new Uint8Array(this.layout.end - this.layout.start);
    // random old firmware, so that a missing erase gives a write error
    for (let i = 0; i < this.flash.length; i++) this.flash[i] = (i * 7 + 3) & 0xff;
    this.transferSize = transferSize;
    this.state = DFU.dfuIDLE; this.status = 0;
    this.pointer = this.layout.start;
    this.pending = null;     // command that runs at the next GETSTATUS
    this.opened = false; this.reset = false;
    this.stats = { erases: [], massErase: 0, writes: 0, uploads: 0 };
    this.configuration = {
      interfaces: [{ interfaceNumber: 0, alternates: [
        { alternateSetting: 0, interfaceClass: 0xfe, interfaceSubclass: 1, interfaceName: layout },
        { alternateSetting: 1, interfaceClass: 0xfe, interfaceSubclass: 1, interfaceName: '@Option Bytes  /0x1FFFC000/01*016 e' },
      ] }],
    };
  }

  alive() { if (this.reset) throw new Error('NetworkError: device disconnected'); }
  async open() { this.alive(); this.opened = true; }
  async close() { this.opened = false; }
  async selectConfiguration() { this.alive(); }
  async claimInterface() { this.alive(); }
  async selectAlternateInterface(i, a) { this.alive(); if (a !== 0) throw new Error('test: wrong alternate'); }

  fail(status) { this.status = status; this.state = DFU.dfuERROR; }

  async controlTransferOut(setup, data) {
    this.alive();
    const bytes = data ? new Uint8Array(data.buffer || data, data.byteOffset || 0, data.byteLength ?? data.length) : new Uint8Array(0);
    switch (setup.request) {
    case DFU.DNLOAD: {
      if (this.state !== DFU.dfuIDLE && this.state !== DFU.dfuDNLOAD_IDLE) { this.fail(0x0f); return { status: 'stall' }; }
      if (bytes.length === 0) { this.pending = { kind: 'manifest' }; this.state = DFU.dfuMANIFEST_SYNC; return { status: 'ok' }; }
      if (setup.value === 0) {
        this.pending = { kind: 'command', bytes: Uint8Array.from(bytes) };
      } else if (setup.value >= 2) {
        if (bytes.length > this.transferSize) { this.fail(0x0f); return { status: 'stall' }; }
        this.pending = { kind: 'write', block: setup.value, bytes: Uint8Array.from(bytes) };
      } else { this.fail(0x0f); return { status: 'stall' }; }
      this.state = DFU.dfuDNLOAD_SYNC;
      return { status: 'ok' };
    }
    case DFU.CLRSTATUS: this.status = 0; this.state = DFU.dfuIDLE; return { status: 'ok' };
    case DFU.ABORT: this.state = DFU.dfuIDLE; this.pending = null; return { status: 'ok' };
    default: return { status: 'stall' };
    }
  }

  run(p) {
    if (p.kind === 'command') {
      const b = p.bytes;
      const addr = b.length >= 5 ? (b[1] | (b[2] << 8) | (b[3] << 16) | (b[4] << 24)) >>> 0 : null;
      if (b[0] === DFU.CMD_SET_ADDRESS && addr !== null) { this.pointer = addr; return true; }
      if (b[0] === DFU.CMD_ERASE && b.length === 1) { this.flash.fill(0xff); this.stats.massErase++; return true; }
      if (b[0] === DFU.CMD_ERASE && addr !== null) {
        const s = this.layout.sectors.find(x => x.start === addr);
        if (!s) { this.fail(0x08); return false; }   // errADDRESS
        this.flash.fill(0xff, s.start - this.layout.start, s.start - this.layout.start + s.size);
        this.stats.erases.push(addr);
        return true;
      }
      this.fail(0x0f); return false;
    }
    if (p.kind === 'write') {
      const addr = this.pointer + (p.block - 2) * this.transferSize;
      const off = addr - this.layout.start;
      if (off < 0 || off + p.bytes.length > this.flash.length) { this.fail(0x08); return false; }
      for (let i = 0; i < p.bytes.length; i++) {
        if (this.flash[off + i] !== 0xff) { this.fail(0x06); return false; }   // errPROG: not erased
        this.flash[off + i] = p.bytes[i];
      }
      this.stats.writes++;
      return true;
    }
    return true;
  }

  async controlTransferIn(setup, length) {
    this.alive();
    if (setup.requestType === 'standard' && setup.request === 6) {
      // configuration descriptor with the DFU functional descriptor (0x21)
      const ts = this.transferSize;
      const d = Uint8Array.of(9, 2, 27, 0, 1, 1, 0, 0xc0, 50,  9, 4, 0, 0, 0, 0xfe, 1, 2, 4,  9, 0x21, 0x0b, 0xff, 0, ts & 0xff, ts >> 8, 0x1a, 0x01);
      return { status: 'ok', data: new DataView(d.buffer) };
    }
    if (setup.request === DFU.GETSTATUS) {
      if (this.busyFailures > 0) { this.busyFailures--; throw new Error('A transfer error has occurred.'); }
      if (this.state === DFU.dfuDNLOAD_SYNC && this.pending) {
        if (this.pending.kind === 'command' && this.pending.bytes[0] === DFU.CMD_ERASE) this.busyFailures = this.failAfterErase || 0;
        const p = this.pending; this.pending = null;
        if (this.run(p)) this.state = DFU.dfuDNBUSY;
        const out = Uint8Array.of(this.status, 3, 0, 0, this.state, 0);
        if (this.state === DFU.dfuDNBUSY) this.state = DFU.dfuDNLOAD_IDLE;
        return { status: 'ok', data: new DataView(out.buffer) };
      }
      if (this.state === DFU.dfuMANIFEST_SYNC) {
        this.state = DFU.dfuMANIFEST;
        const out = Uint8Array.of(0, 0, 0, 0, this.state, 0);
        this.reset = true; this.bootAddress = this.pointer;
        return { status: 'ok', data: new DataView(out.buffer) };
      }
      const out = Uint8Array.of(this.status, 0, 0, 0, this.state, 0);
      return { status: 'ok', data: new DataView(out.buffer) };
    }
    if (setup.request === DFU.UPLOAD) {
      if (this.state !== DFU.dfuIDLE && this.state !== DFU.dfuUPLOAD_IDLE) { this.fail(0x0f); return { status: 'stall' }; }
      const addr = this.pointer + (setup.value - 2) * this.transferSize;
      const off = addr - this.layout.start;
      this.state = DFU.dfuUPLOAD_IDLE; this.stats.uploads++;
      const out = this.flash.slice(off, off + length);
      return { status: 'ok', data: new DataView(out.buffer) };
    }
    return { status: 'stall' };
  }
}

module.exports = { MockDfuSe };
