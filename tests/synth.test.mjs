/* node --test tests/*.test.mjs : the sound model, and every preset through the real engine */
import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import { KEYS, PARAMS, PRESETS, SOURCES, DESTS, preset, valueText, stateText, wire, encode, decode, patch } from "../synth.mjs";

async function engine() {
    const { instance } = await WebAssembly.instantiate(fs.readFileSync(new URL("../dromo.wasm", import.meta.url)), { wasi_snapshot_preview1: { clock_time_get: () => 0 } });
    const x = instance.exports; x._initialize?.(); assert.ok(x.web_init());
    const put = (p, s) => { const m = new Uint8Array(x.memory.buffer); for (let i = 0; i < s.length; i++) m[p + i] = s.charCodeAt(i); m[p + s.length] = 0; };
    return {
        set(k, v) { put(x.web_key(), k); put(x.web_val(), v); x.web_set(); },
        get(k) { put(x.web_key(), k); const n = x.web_get(); return Buffer.from(new Uint8Array(x.memory.buffer, x.web_got(), n)).toString(); },
        peak(seconds, playing) { let pk = 0; for (let i = 0; i < seconds * 44100 / 128; i++) { x.web_render(128, 120, playing); for (const v of new Float32Array(x.memory.buffer, x.web_out(), 256)) { assert.ok(Number.isFinite(v)); pk = Math.max(pk, Math.abs(v)); } } return pk; },
    };
}
const holds = (e, snd, what) => {
    for (const k of KEYS) { const [w, v] = wire(k, snd.p[k]); assert.ok(Math.abs(+e.get(w) - +v) < 0.002, `${what} ${k}: ${e.get(w)} for ${v}`); }
    for (let s = 0; s < 8; s++) { assert.ok(Math.abs(+e.get("df_p" + (s + 1)) - snd.pitch[s]) < 0.001); assert.ok(Math.abs(+e.get("df_v" + (s + 1)) - snd.vel[s]) < 0.001); }
    snd.cables.forEach((d, s) => assert.equal(+e.get("df_c" + s), d, `${what} cable ${s}`));
};
test("every preset loads as written, sounds, and stays under full", async () => {
    const e = await engine();
    for (let i = 0; i < PRESETS.length; i++) {
        const snd = preset(i); e.set("state", stateText(snd)); holds(e, snd, PRESETS[i]);
        const pk = e.peak(3, 1); assert.ok(pk > 0.1 && pk <= 1, `${PRESETS[i]} peak ${pk}`); e.peak(0.2, 0);
    }
});
test("one control at a time reaches the engine as the whole sound does", async () => {
    const e = await engine(); e.set("state", stateText(preset(0)));
    const snd = preset(0); for (const k of KEYS) { const t = PARAMS[k][3]; snd.p[k] = Array.isArray(t) ? t.length - 1 : 0.73; e.set(...wire(k, snd.p[k])); }
    snd.cables = patch(snd.cables, 9, 8); e.set("df_c9", "8"); holds(e, snd, "turned");
});
test("stopped, a strike is heard; left alone, silence", async () => {
    const e = await engine(); e.set("state", stateText(preset(0))); e.peak(0.1, 0);
    assert.ok(e.peak(0.5, 0) < 0.001); e.set("df_strike", "0 1"); assert.ok(e.peak(0.5, 0) > 0.1);
});
test("a link brings the sound back, and a bad one is refused", () => {
    PRESETS.forEach((_, i) => {
        const a = preset(i), { snd: b, bpm } = decode(encode(a, 97.5)); assert.equal(bpm, 97.5);
        for (const k of KEYS) assert.ok(Math.abs(a.p[k] - b.p[k]) < 1e-4, k);
        assert.deepEqual(b.cables, a.cables); a.pitch.forEach((v, s) => assert.ok(Math.abs(v - b.pitch[s]) < 1e-4));
    });
    for (const x of ["", "abc", "!!", encode(preset(0), 120).slice(4)]) assert.equal(decode(x), null);
    const wild = decode(btoa("\0\x01" + "\xff".repeat(2 * (KEYS.length + 1 + 24 + SOURCES.length)))).snd;
    for (const k of KEYS) { assert.ok(wild.p[k] >= 0); assert.ok(valueText(k, wild.p[k], wild.p)); }
});
test("the patch bay: one cable a destination, none where it's already wired", () => {
    let c = Array(SOURCES.length).fill(-1); c = patch(c, 9, 8); c = patch(c, 5, 8);
    assert.equal(c[9], -1); assert.equal(c[5], 8); assert.deepEqual(patch(c, 6, 0), c); assert.equal(patch(c, 5, -1)[5], -1); assert.equal(DESTS.length, 17);
});
test("the presets' text has no blanks", () => { PRESETS.forEach((_, i) => { const { p } = preset(i); for (const k of KEYS) assert.ok(!/undefined|NaN/.test(valueText(k, p[k], p)), k); }); });
