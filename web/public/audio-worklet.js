// Ring-buffer sink for the SPU stream (44.1 kHz stereo int16). Gently steers its read speed to hold a target fill
// level, so a small clock mismatch between the page and the sound card never grows into a drift or a burst.
class PsxSink extends AudioWorkletProcessor {
  constructor() {
    super();
    this.cap = 1 << 15;                       // frames (0.74 s)
    this.l = new Float32Array(this.cap);
    this.r = new Float32Array(this.cap);
    this.w = 0;                               // total frames written
    this.pos = 0;                             // read position in frames (fractional)
    this.target = 6144;                       // ~139 ms: rides out short slow frames
    this.primed = false;
    this.underruns = 0; this.dropped = 0; this.adjust = 0; this.sent = 0;
    this.port.onmessage = (e) => {
      const m = e.data;
      if (m.reset) { this.w = 0; this.pos = 0; this.primed = false; this.underruns = this.dropped = 0; return; }
      if (m.target) this.target = m.target;
      if (!m.pcm) return;
      const pcm = m.pcm, n = pcm.length >> 1;
      let room = this.cap - 2 - Math.max(0, Math.floor(this.w - this.pos));
      if (n > room) {                         // never block the page: discard the oldest queued audio
        const drop = n - room; this.pos += drop; this.dropped += drop;
      }
      for (let i = 0; i < n; i++) {
        const k = (this.w + i) & (this.cap - 1);
        this.l[k] = pcm[2 * i] / 32768; this.r[k] = pcm[2 * i + 1] / 32768;
      }
      this.w += n;
      // After a burst, jump back to the target at once: the 2 % tempo steering would leave audio lagging for many seconds.
      const excess = Math.floor(this.w - this.pos) - this.target;
      if (excess > 2 * this.target) { this.pos += excess; this.dropped += excess; }
    };
  }
  process(inputs, outputs) {
    const out = outputs[0], L = out[0], R = out[1] || out[0], n = L.length;
    const buffered = this.w - this.pos;
    if (!this.primed) { if (buffered >= this.target) this.primed = true; }
    if (this.primed) {
      this.adjust = Math.max(-0.02, Math.min(0.02, (buffered - this.target) / this.target * 0.02));
      const step = (44100 / sampleRate) * (1 + this.adjust), mask = this.cap - 1;
      if (buffered < n * step + 2) { this.underruns++; this.primed = false; }
      else {
        for (let i = 0; i < n; i++) {
          const i0 = Math.floor(this.pos), f = this.pos - i0, a = i0 & mask, b = (i0 + 1) & mask;
          L[i] = this.l[a] * (1 - f) + this.l[b] * f; R[i] = this.r[a] * (1 - f) + this.r[b] * f;
          this.pos += step;
        }
      }
    }
    if (!this.primed) { L.fill(0); R.fill(0); }
    if ((this.sent += n) >= sampleRate / 10) {
      this.sent = 0;
      this.port.postMessage({ buffered: Math.max(0, Math.floor(this.w - this.pos)), underruns: this.underruns, dropped: this.dropped, adjust: this.adjust });
    }
    return true;
  }
}
registerProcessor('psx-sink', PsxSink);
