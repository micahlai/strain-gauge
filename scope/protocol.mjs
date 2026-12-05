const MAGIC = [0x41, 0x44, 0x43];
const RATES_BY_TAG = { 0x31: 4000, 0x32: 2000, 0x33: 1000, 0x34: 8000, 0x35: 250 };
const RECORD_BYTES = 32;
export const STREAM_RATE = 4000;
export const MAX_STREAM_RATE = 8000;
export const SNAPSHOT_RATE = 4;
export const CAN_RATE = RATES_BY_TAG[0x35];
export const CHANNEL_COUNT = 8;
export const MV_PER_CODE = 1200 / 2 ** 23;

export class SerialDecoder {
  #pending = new Uint8Array();
  #mode = null;
  #line = '';
  #decoder = new TextDecoder();

  constructor(onFrame, onMessage) {
    this.onFrame = onFrame;
    this.onMessage = onMessage;
  }

  feed(chunk) {
    if (this.#mode !== 'scope') this.#readText(chunk);
    if (this.#mode === 'bench') return;

    const bytes = new Uint8Array(this.#pending.length + chunk.length);
    bytes.set(this.#pending);
    bytes.set(chunk, this.#pending.length);
    const view = new DataView(bytes.buffer);
    let offset = 0;
    while (offset <= bytes.length - RECORD_BYTES) {
      const rate = RATES_BY_TAG[bytes[offset + MAGIC.length]];
      if (!rate || !MAGIC.every((byte, i) => bytes[offset + i] === byte)) {
        offset++;
        continue;
      }
      this.#mode = 'scope';
      const sequence = view.getUint32(offset + 4, true);
      const samples = Array.from({ length: CHANNEL_COUNT }, (_, ch) => {
        const index = offset + 8 + 3 * ch;
        const raw = (bytes[index] << 16) | (bytes[index + 1] << 8) | bytes[index + 2];
        return (raw << 8) >> 8;
      });
      this.onFrame(samples, rate, sequence);
      offset += RECORD_BYTES;
    }
    this.#pending = bytes.slice(offset);
  }

  #readText(chunk) {
    const lines = (this.#line + this.#decoder.decode(chunk, { stream: true })).split('\n');
    this.#line = lines.pop().slice(-1024);
    for (const line of lines) {
      const trimmed = line.trim();
      if (/^-?\d+(,-?\d+){7}$/.test(trimmed)) {
        this.#mode = 'bench';
        this.onFrame(trimmed.split(',').map(Number), SNAPSHOT_RATE);
      } else if (trimmed.startsWith('ERROR ')) {
        this.onMessage(trimmed);
      }
    }
  }
}
