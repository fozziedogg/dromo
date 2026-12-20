/* The audio thread: dromo.wasm, a block at a time. In: { wasm, state } once, { set: [[key, value]] }, { play, bpm },
 * { kill } (silence now),
 * { follow: { bpm, beat, at } } (a DAW's clock: that beat is at that moment of the audio clock).
 * Out: { ready }, { error }, and { step } when the playing step changes. */
import { nudge } from "./clock.mjs";

class Dromo extends AudioWorkletProcessor {
    constructor() {
        super();
        this.queue = []; this.playing = 0; this.bpm = 120; this.step = -1; this.blocks = 0;
        this.port.onmessage = (e) => this.message(e.data);
    }
    put(ptr, s) {
        const m = new Uint8Array(this.x.memory.buffer);
        for (let i = 0; i < s.length; i++) m[ptr + i] = s.charCodeAt(i) & 127;
        m[ptr + s.length] = 0;
    }
    set(k, v) { this.put(this.x.web_key(), k); this.put(this.x.web_val(), v); this.x.web_set(); }
    get(k) {
        this.put(this.x.web_key(), k);
        const n = this.x.web_get(), m = new Uint8Array(this.x.memory.buffer, this.x.web_got(), n);
        return String.fromCharCode(...m);
    }
    async load(wasm, state) {
        const clock_time_get = (_id, _precision, ptr) => {
            new DataView(this.x.memory.buffer).setBigUint64(ptr, BigInt(Math.round(currentTime * 1e9)), true); return 0;
        };
        const { instance } = await WebAssembly.instantiate(wasm, { wasi_snapshot_preview1: { clock_time_get } });
        this.x = instance.exports;
        this.x._initialize?.();
        if (!this.x.web_init()) throw new Error("the synth didn't start");
        /* a hit played to nobody: the browser's compiler warms up here, not on the first note (that can stutter) */
        const run = (n) => { for (let i = 0; i < n; i++) this.x.web_render(128, 120, 0); };
        this.set("state", state); run(2); this.set("df_strike", "0 1"); run(200); this.x.web_kill(); run(180);
        this.set("state", state);
        for (const d of this.queue.splice(0)) this.message(d);
        this.ready = true;
        this.port.postMessage({ ready: 1 });
    }
    message(d) {
        if (d.wasm) { this.load(d.wasm, d.state).catch((e) => this.port.postMessage({ error: String(e.message || e) })); return; }
        if (!this.x) { this.queue.push(d); return; }
        if (d.kill) this.x.web_kill();
        for (const [k, v] of d.set || []) this.set(k, v);
        if (d.follow) { this.follow = d.follow; this.playing = 1; this.bpm = d.follow.bpm; }
        else if (d.bpm) { this.follow = null; this.playing = d.play ? 1 : 0; this.bpm = d.bpm; }
    }
    process(_in, [out]) {
        if (!this.ready) return true;
        const n = out[0].length;
        if (this.follow) {
            const { bpm, beat, at } = this.follow, want = beat + (currentTime - at) * bpm / 60, have = this.x.web_beat();
            const move = have < 0 ? null : nudge(want - have, n / sampleRate * bpm / 60);
            this.x.web_seek(move === null ? want : have + move);
        }
        this.x.web_render(n, this.bpm, this.playing);
        const b = new Float32Array(this.x.memory.buffer, this.x.web_out(), 2 * n);
        for (let i = 0; i < n; i++) { out[0][i] = b[2 * i]; if (out[1]) out[1][i] = b[2 * i + 1]; }
        if (++this.blocks % 6 === 0) {
            const step = +this.get("df_pos");
            if (step !== this.step) { this.step = step; this.port.postMessage({ step }); }
        }
        return true;
    }
}
registerProcessor("dromo", Dromo);
