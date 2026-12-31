// Drone Coach sound engine. Plain numbers in, plain numbers out: no browser calls,
// so the same code can move into a plug-in's audio callback line by line.
(function (root) {
  // Pure ("just") ratios above the drone note. A long drone makes equal-tempered thirds sound wrong.
  const RATIOS = [1, 16 / 15, 9 / 8, 6 / 5, 5 / 4, 4 / 3, 45 / 32, 3 / 2, 8 / 5, 5 / 3, 16 / 9, 15 / 8];
  const DEGREES = ["root", "minor 2nd", "major 2nd", "minor 3rd", "major 3rd", "4th", "tritone", "5th", "minor 6th", "major 6th", "minor 7th", "major 7th"];
  const NOTES = ["C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"];
  const keyHz = (key, octave, a4 = 440) => a4 * Math.pow(2, (key - 9) / 12 + (octave - 4));

  // One plucked string (Karplus-Strong). The allpass filter tunes the part of the delay smaller than one sample.
  class String_ {
    constructor(sr) { this.sr = sr; this.buf = new Float32Array(4096); this.noise = new Float32Array(4096); this.soft = new Float32Array(4096); this.on = false; this.age = 0; this.fade = 1; this.fadeStep = 0; }
    pluck(hz, vel, rand) {
      // decay: the root rings for about 5 seconds at any pitch
      this.loss = Math.pow(0.001, 1 / (hz * 5.5));
      const total = this.sr / hz - 0.5; // the averaging filter below adds half a sample
      this.len = Math.floor(total - 0.2); const d = total - this.len; this.ap = (1 - d) / (1 + d);
      this.pos = 0; this.age = 0; this.fade = 1; this.fadeStep = 0; this.on = true;
      // One loop of soft noise. It is filtered twice round so its end meets its start, then read back
      // at the true (fractional) period. Without both steps the string clicks once per cycle.
      const n = this.len, k = 1 - Math.exp(-2 * Math.PI * Math.min(2200, Math.max(500, hz * 5)) / this.sr), noise = this.noise, soft = this.soft;
      let lp = 0, lp2 = 0, mean = 0, peak = 1e-6;
      for (let i = 0; i < n; i++) noise[i] = rand() * 2 - 1;
      for (let i = 0; i < 2 * n; i++) { lp += k * (noise[i % n] - lp); lp2 += k * (lp - lp2); soft[i % n] = lp2; }
      for (let i = 0; i < n; i++) mean += soft[i] / n;
      for (let i = 0; i < n; i++) { soft[i] -= mean; peak = Math.max(peak, Math.abs(soft[i])); }
      const scale = n / (total + 0.5), at = (i) => {
        const t = i * scale, f = Math.floor(t), u = t - f, q = (j) => soft[(((f + j) % n) + n) % n], y0 = q(-1), y1 = q(0), y2 = q(1), y3 = q(2);
        return (vel / peak) * (y1 + 0.5 * u * (y2 - y0 + u * (2 * y0 - 5 * y1 + 4 * y2 - y3 + u * (3 * (y1 - y2) + y3 - y0))));
      };
      for (let i = 0; i < n; i++) this.buf[i] = at(i);
      this.last = this.apX = this.apY = at(-201); // the loop filters start as if the string had always been moving
      for (let i = -200; i < 0; i++) { const x = at(i), avg = 0.5 * (x + this.last) * this.loss; this.last = x; this.apY = this.ap * (avg - this.apY) + this.apX; this.apX = avg; }
      this.attack = Math.round(this.sr * 0.008);
    }
    release(sec) { if (this.on && !this.fadeStep) this.fadeStep = 1 / (sec * this.sr); }
    next() {
      if (!this.on) return 0;
      const x = this.buf[this.pos], avg = 0.5 * (x + this.last) * this.loss; this.last = x;
      const y = this.ap * (avg - this.apY) + this.apX; this.apX = avg; this.apY = y;
      this.buf[this.pos] = y; if (++this.pos >= this.len) this.pos = 0;
      let g = this.age < this.attack ? 0.5 - 0.5 * Math.cos(Math.PI * this.age / this.attack) : 1; this.age++;
      if (this.fadeStep) { this.fade -= this.fadeStep; if (this.fade <= 0) { this.on = false; return 0; } g *= this.fade * this.fade * (3 - 2 * this.fade); }
      return x * g;
    }
  }

  class Drone {
    constructor(sr, seed = 7) {
      this.sr = sr; this.s = seed; this.rand = () => { this.s = (this.s * 16807) % 2147483647; return this.s / 2147483647; };
      this.voices = Array.from({ length: 10 }, () => new String_(sr));
      this.p = { key: 2, octave: 3, second: 7, speed: 1.15, buzz: 0.35, level: 0.7, a4: 440, play: 0 };
      this.buzz = 0.35; this.level = 0; this.step = 0; this.wait = 0; this.dc = 0; this.dcX = 0; this.plucks = 0; this.dcR = Math.exp(-240 / sr); // 38 Hz at every sample rate
    }
    set(o) {
      const was = this.p; this.p = Object.assign({}, was, o);
      const retuned = ["key", "octave", "second", "a4"].some((k) => was[k] !== this.p[k]);
      if (retuned) { for (const v of this.voices) v.release(0.12); this.wait = 0; this.step = 0; }
      if (!was.play && this.p.play) { this.wait = 0; this.step = 0; }
      if (was.play && !this.p.play) for (const v of this.voices) v.release(0.5);
    }
    // the classic order: second string, root, root, low root
    pattern() { const r = keyHz(this.p.key, this.p.octave, this.p.a4); return [r * RATIOS[this.p.second] / 2, r, r, r / 2]; }
    // false when every string is still sounding: wait a moment, cutting one off would click
    pluck() {
      const v = this.voices.find((x) => !x.on);
      for (const o of this.voices) if (o.on && o.age > this.sr * this.p.speed * 5) o.release(0.4);
      if (!v) return false;
      v.pluck(this.pattern()[this.step], 0.5, this.rand); this.step = (this.step + 1) % 4; this.plucks++; return true;
    }
    process(out) {
      const k = 1 - Math.exp(-1 / (0.02 * this.sr)); // 20 ms smoothing: a moved knob never steps
      for (let i = 0; i < out.length; i++) {
        if (this.p.play && --this.wait <= 0) this.wait = Math.round(this.pluck() ? this.p.speed * this.sr * 0.8 : this.sr * 0.005);
        this.buzz += k * (this.p.buzz - this.buzz); this.level += k * (this.p.level - this.level);
        let x = 0; for (const v of this.voices) if (v.on) x += v.next();
        // the bridge buzz: louder strings get brighter, soft strings stay round
        const y = x * (1 - 0.5 * this.buzz) + this.buzz * 0.32 * Math.tanh(7 * x);
        this.dc = y - this.dcX + this.dcR * this.dc; this.dcX = y;
        out[i] = Math.tanh(this.dc * this.level * 0.75);
      }
      return out;
    }
  }

  // Pitch of one voice or instrument: normalised difference (McLeod). null = no clear note.
  function pitch(x, sr, lo = 65, hi = 1100) {
    const n = x.length, maxLag = Math.min(Math.floor(sr / lo), n >> 1), minLag = Math.floor(sr / hi), w = n - maxLag;
    let e = 0; for (let i = 0; i < n; i++) e += x[i] * x[i]; if (Math.sqrt(e / n) < 0.006) return null;
    const nsdf = new Float32Array(maxLag + 1);
    for (let l = minLag - 1; l <= maxLag; l++) { let ac = 0, m = 0; for (let i = 0; i < w; i++) { const a = x[i], b = x[i + l]; ac += a * b; m += a * a + b * b; } nsdf[l] = m ? (2 * ac) / m : 0; }
    let best = 0; for (let l = minLag; l < maxLag; l++) if (nsdf[l] > best) best = nsdf[l];
    if (best < 0.82) return null;
    for (let l = minLag; l < maxLag; l++) if (nsdf[l] > 0.9 * best && nsdf[l] >= nsdf[l - 1] && nsdf[l] > nsdf[l + 1]) {
      const a = nsdf[l - 1], b = nsdf[l], c = nsdf[l + 1], d = (a - c) / (2 * (a - 2 * b + c) || 1); return { hz: sr / (l + d), clear: b };
    }
    return null;
  }
  // Where that note sits against the drone: nearest pure interval and the error in cents.
  function against(hz, rootHz) {
    const c = ((1200 * Math.log2(hz / rootHz)) % 1200 + 1200) % 1200; let best = null;
    RATIOS.forEach((r, i) => { for (const o of [0, 1200]) { const e = c - (1200 * Math.log2(r) + (o && i === 0 ? 1200 : 0)); if (!best || Math.abs(e) < Math.abs(best.cents)) best = { degree: i, cents: e }; } });
    return best;
  }
  // A click is a corner in the wave that its neighbours do not have: second difference against the 4 ms around it.
  function clicks(x, sr, limit = 16) {
    const h = Math.round(sr * 0.002), n = x.length, d = new Float32Array(n); let found = 0, worst = 0, sum = 0, last = -sr;
    for (let i = 2; i < n; i++) d[i] = x[i] - 2 * x[i - 1] + x[i - 2];
    for (let i = 0; i < 2 * h && i < n; i++) sum += d[i] * d[i];
    for (let i = h; i < n - h - 1; i++) { let near = 0; for (let j = i - 2; j <= i + 2; j++) near += d[j] * d[j]; const r = Math.abs(d[i]) / Math.sqrt(Math.max(0, sum - near) / (2 * h - 5) + 1e-9); if (r > worst) worst = r; if (r > limit && i - last > sr * 0.01) { found++; last = i; } sum += d[i + h] * d[i + h] - d[i - h] * d[i - h]; }
    return { found, worst };
  }
  // The questions a plug-in must answer, measured on this computer while the knobs are being moved.
  function selfTest(sr, block, seconds, now) {
    const d = new Drone(sr), out = new Float32Array(block), blocks = Math.floor(sr * seconds / block), all = new Float32Array(blocks * block); d.set({ play: 1 });
    let moves = 0; const every = Math.floor(sr / block / 4), t = now();
    for (let b = 0; b < blocks; b++) {
      if (b && b % every === 0) { const j = moves++; d.set(j % 4 === 0 ? { key: (j * 5) % 12 } : j % 4 === 1 ? { buzz: (j % 3) / 2 } : j % 4 === 2 ? { level: j % 8 === 2 ? 0.2 : 0.9 } : { second: j % 8 === 3 ? 5 : 7 }); }
      d.process(out); all.set(out, b * block);
    }
    const ms = now() - t; let peak = 0; for (const v of all) { const a = Math.abs(v); if (!(a <= peak)) peak = a; }
    return { load: ms / (seconds * 10), ms, seconds, moves, peak, ...clicks(all, sr) };
  }
  const api = { RATIOS, DEGREES, NOTES, keyHz, Drone, String_, pitch, against, clicks, selfTest };
  if (typeof module !== "undefined" && module.exports) module.exports = api; else root.DroneCore = api;
})(typeof globalThis !== "undefined" ? globalThis : this);
