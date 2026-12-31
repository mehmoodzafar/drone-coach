// Runs on the browser's audio thread. core.js is loaded first into the same scope.
class DroneNode extends AudioWorkletProcessor {
  constructor() { super(); this.d = new DroneCore.Drone(sampleRate); this.seen = 0; this.port.onmessage = (e) => this.d.set(e.data); }
  process(_, outputs) {
    const ch = outputs[0]; this.d.process(ch[0]); for (let c = 1; c < ch.length; c++) ch[c].set(ch[0]);
    if (this.d.plucks !== this.seen) { this.seen = this.d.plucks; this.port.postMessage((this.d.step + 3) % 4); }
    return true;
  }
}
registerProcessor("drone", DroneNode);
