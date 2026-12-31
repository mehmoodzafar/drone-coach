// node --test test/core.test.js
const test = require("node:test"), assert = require("node:assert/strict"), C = require("../docs/core.js");
const cents = (a, b) => 1200 * Math.log2(a / b);
for (const sr of [44100, 48000, 96000]) test(`strings are in tune at ${sr} Hz`, () => {
  for (const hz of [65.4, 98, 146.83, 220, 311.1, 440]) {
    const s = new C.String_(sr); let r = 3; s.pluck(hz, 0.5, () => (r = (r * 16807) % 2147483647) / 2147483647);
    const x = new Float32Array(Math.round(sr * 0.12)); for (let i = 0; i < sr * 0.3; i++) s.next(); for (let i = 0; i < x.length; i++) x[i] = s.next();
    const p = C.pitch(x, sr, 50); assert.ok(p, hz + " no pitch"); assert.ok(Math.abs(cents(p.hz, hz)) < 3, `${hz} Hz is ${cents(p.hz, hz).toFixed(2)} cents off`);
  }
});
test("the coach reads a sung note to 1.5 cents", () => {
  for (const sr of [44100, 48000]) for (const hz of [82.4, 110, 196, 261.6, 440, 880]) for (const off of [-30, 0, 12]) {
    const f = hz * 2 ** (off / 1200), x = Float32Array.from({ length: 2048 }, (_, i) => 0.3 * Math.sin(2 * Math.PI * f * i / sr) + 0.18 * Math.sin(4 * Math.PI * f * i / sr) + 0.1 * Math.sin(6 * Math.PI * f * i / sr));
    const p = C.pitch(x, sr); assert.ok(p && Math.abs(cents(p.hz, f)) < 1.5, `${f} -> ${p && p.hz}`);
  }
});
test("noise and silence show no note", () => { let r = 9; const n = () => (r = (r * 16807) % 2147483647) / 2147483647 - 0.5; assert.equal(C.pitch(new Float32Array(2048), 48000), null); assert.equal(C.pitch(Float32Array.from({ length: 2048 }, n), 48000), null); });
test("intervals: pure 5th is 0 cents, tempered major 3rd is 14 sharp", () => {
  assert.deepEqual([C.against(330, 220).degree, Math.abs(Math.round(C.against(330, 220).cents))], [7, 0]);
  const t = C.against(220 * 2 ** (4 / 12), 220); assert.equal(t.degree, 4); assert.equal(Math.round(t.cents), 14);
  assert.equal(C.against(438, 220).degree, 0); assert.ok(C.against(438, 220).cents < 0);
});
for (const sr of [44100, 48000, 96000]) for (const block of [32, 128, 512]) test(`no clicks, ${sr} Hz, buffer ${block}`, () => {
  const r = C.selfTest(sr, block, 12, () => performance.now()); assert.ok(r.peak < 1 && r.peak > 0.1, "peak " + r.peak);
  if (sr === 48000 || r.found) console.log(sr, block, JSON.stringify(r)); assert.equal(r.found, 0);
});
test("the click finder does find a click", () => { const d = new C.Drone(48000), x = new Float32Array(96000); d.set({ play: 1 }); d.process(x); assert.equal(C.clicks(x, 48000).found, 0); for (let i = 50000; i < 96000; i++) x[i] += 0.05; assert.equal(C.clicks(x, 48000).found, 1); });
test("stop fades out and goes silent", () => { const d = new C.Drone(48000), o = new Float32Array(128); d.set({ play: 1 }); for (let i = 0; i < 1500; i++) d.process(o); d.set({ play: 0 }); for (let i = 0; i < 400; i++) d.process(o); assert.ok(o.every((v) => Math.abs(v) < 1e-3)); assert.ok(d.voices.every((v) => !v.on)); });
test("dragging the A4 knob does not click", () => { const d = new C.Drone(48000), x = new Float32Array(128 * 3750), b = new Float32Array(128); d.set({ play: 1 }); for (let i = 0; i < 3750; i++) { if (Math.floor(i / 375) % 2) d.set({ a4: 430 + i % 17 }); d.process(b); x.set(b, i * 128); } const c = C.clicks(x, 48000); assert.equal(c.found, 0, JSON.stringify(c)); });
test("the bass is as strong at 96 kHz as at 48 kHz", () => { const db = (sr) => { const d = new C.Drone(sr), x = new Float32Array(sr * 20); d.set({ play: 1, octave: 2, buzz: 0 }); d.process(x); let e = 0; for (const v of x) e += v * v; return 10 * Math.log10(e / x.length); }; const g = db(96000) - db(48000); assert.ok(Math.abs(g) < 2, g + " dB"); });
