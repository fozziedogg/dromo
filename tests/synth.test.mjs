/* node --test tests/*.test.mjs : the sound model, and every preset through the real engine */
import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import { nudge } from "../clock.mjs";
import { WEST_START, KEYS, PARAMS, PRESETS, OPENING, SOURCES, DESTS, preset, valueText, stateText, wire, encode, decode, patch, tempoStep, snapVco, snapStep, stepText } from "../synth.mjs";

async function engine() {
    const { instance } = await WebAssembly.instantiate(fs.readFileSync(new URL("../dromo.wasm", import.meta.url)), { wasi_snapshot_preview1: { clock_time_get: () => 0 } });
    const x = instance.exports; x._initialize?.(); assert.ok(x.web_init());
    const put = (p, s) => { const m = new Uint8Array(x.memory.buffer); for (let i = 0; i < s.length; i++) m[p + i] = s.charCodeAt(i); m[p + s.length] = 0; };
    return {
        set(k, v) { put(x.web_key(), k); put(x.web_val(), v); x.web_set(); },
        get(k) { put(x.web_key(), k); const n = x.web_get(); return Buffer.from(new Uint8Array(x.memory.buffer, x.web_got(), n)).toString(); },
        x,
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
    const e = await engine(); e.set("state", stateText(preset(OPENING)));
    const snd = preset(OPENING); for (const k of KEYS) { const t = PARAMS[k][3]; snd.p[k] = Array.isArray(t) ? t.length - 1 : 0.73; e.set(...wire(k, snd.p[k])); }
    snd.cables = patch(snd.cables, 9, 8); e.set("df_c9", "8"); holds(e, snd, "turned");
});
test("stopped, a strike is heard; left alone, silence", async () => {
    const e = await engine(); e.set("state", stateText(preset(OPENING))); e.peak(0.1, 0);
    assert.ok(e.peak(0.5, 0) < 0.001); e.set("df_strike", "0 1"); assert.ok(e.peak(0.5, 0) > 0.1);
});
test("a link brings the sound back, and a bad one is refused", () => {
    PRESETS.forEach((_, i) => {
        const a = preset(i), { snd: b, bpm } = decode(encode(a, 97.5)); assert.equal(bpm, 97.5);
        for (const k of KEYS) assert.ok(Math.abs(a.p[k] - b.p[k]) < 1e-4, k);
        assert.deepEqual(b.cables, a.cables); a.pitch.forEach((v, s) => assert.ok(Math.abs(v - b.pitch[s]) < 1e-4));
    });
    for (const x of ["", "abc", "!!", encode(preset(OPENING), 120).slice(4)]) assert.equal(decode(x), null);
    const wild = decode(btoa("\0\x04" + "\xff".repeat(2 * (KEYS.length + 1 + 24 + SOURCES.length)))).snd;
    for (const k of KEYS) { assert.ok(wild.p[k] >= 0); assert.ok(valueText(k, wild.p[k], wild.p)); }
});
test("the patch bay: one cable a destination, none where it's already wired", () => {
    let c = Array(SOURCES.length).fill(-1); c = patch(c, 9, 8); c = patch(c, 5, 8);
    assert.equal(c[9], -1); assert.equal(c[5], 8); assert.deepEqual(patch(c, 6, 0), c); assert.equal(patch(c, 5, -1)[5], -1); assert.equal(DESTS.length, 21);
});
test("the presets' text has no blanks", () => { PRESETS.forEach((_, i) => { const { p } = preset(i); for (const k of KEYS) assert.ok(!/undefined|NaN/.test(valueText(k, p[k], p)), k); }); });
test("Shift lands pitches on notes, one at a time, and stays on one at the ends", () => {
    const { p } = preset(OPENING), note = (v) => valueText("vco1_freq", v, p), isNote = /^[A-G]#?-?\d+$/;
    let v = snapVco(p.vco1_freq); for (let i = 0; i < 12; i++) v = snapVco(v, 1);
    assert.equal(parseInt(note(v).match(/-?\d+$/)[0]), parseInt(note(snapVco(p.vco1_freq)).match(/-?\d+$/)[0]) + 1);
    for (const x of [0, 0.3, 1]) for (const d of [-1, 0, 1]) { const y = snapVco(x, d); assert.ok(y >= 0 && y <= 1 && isNote.test(note(y)), note(y)); const z = snapStep(x, p, d); assert.ok(z >= 0 && z <= 1 && isNote.test(stepText(z, p))); }
    const q = { ...p, seq_pmod: 0 }; assert.equal(stepText(snapStep(0.5, q, 1), q), "+1");
});
test("following a clock: the steps fall on the DAW's sixteenths, joined late and drifting", async () => {
    const e = await engine(), block = 128 / 44100, beats = block * 120 / 60; e.set("state", stateText(preset(OPENING)));
    let daw = 0.06, seen = [], last = -1; e.x.web_seek(daw);
    for (let i = 0; i < 4000; i++) {
        const have = e.x.web_beat(), move = have < 0 ? null : nudge(daw - have, beats);
        e.x.web_seek(move === null ? daw : have + move); e.x.web_render(128, 120, 1);
        daw += beats * 1.0005; const pos = +e.get("df_pos"); if (pos !== last) { seen.push([pos, daw]); last = pos; }
    }
    assert.equal(seen[0][0], 0);
    seen.slice(1).forEach(([pos, at], i) => { assert.equal(pos, (i + 1) % 8); assert.ok(Math.abs(at - (i + 1) * 0.25) < 0.015, `step ${pos} at beat ${at}`); });
    assert.ok(seen.length > 80);
});
test("Kill silences a runaway at once, stopped or under a running clock, and it plays again after", async () => {
    const e = await engine(), snd = preset(PRESETS.indexOf("Snare Throw")); snd.cables = patch(snd.cables, 7, -1);
    Object.assign(snd.p, { dly_fdbk: 1, dly_mix: 1, dly_mode: 0, spr_mix: 1, res: 1 }); snd.cables = patch(snd.cables, 5, 0);
    for (const playing of [0, 1]) {
        e.set("state", stateText(snd)); e.peak(0.05, 0); assert.ok(e.peak(5, 1) > 0.2);
        e.x.web_kill(); e.peak(0.01, playing); const pk = e.peak(10, playing); assert.ok(pk < 0.001, `left: ${pk}`);
        e.x.web_kill(); e.peak(0.02, 0); assert.ok(e.peak(1, 1) > 0.1, "plays straight after");
        e.x.web_kill(); e.peak(0.02, 0); e.set("df_strike", "0 1"); assert.ok(e.peak(0.8, 0) > 0.1, "strikes straight after");
    }
});
test("the free tempo's arrows go a BPM at a time", () => {
    let v = 0.5; const a = +valueText("tempo", tempoStep(v, 1), {}); for (let i = 0; i < 10; i++) v = tempoStep(v, 1);
    assert.equal(+valueText("tempo", v, {}), a + 9); assert.equal(tempoStep(1, 1), 1); assert.equal(tempoStep(0, -1), 0);
});
test("the West voice: its presets differ from Classic's, a link from before it still opens", async () => {
    const e = await engine(), i = PRESETS.indexOf("West Bongo"), snd = preset(i);
    assert.equal(snd.p.dwest, 1); assert.ok(Object.keys(WEST_START).every((k) => KEYS.includes(k)));
    const play = (s) => { e.set("state", stateText(s)); e.peak(0.05, 0); e.set("df_strike", "0 1"); let sum = 0; for (let n = 0; n < 0.3 * 44100 / 128; n++) { e.x.web_render(128, 120, 0); for (const v of new Float32Array(e.x.memory.buffer, e.x.web_out(), 256)) sum += v * v; } return sum; };
    const west = play(snd), classic = play({ ...snd, p: { ...snd.p, dwest: 0 } });
    assert.ok(west > 0 && classic > 0 && Math.abs(west - classic) / Math.max(west, classic) > 0.1, `${west} ${classic}`);
    const old = preset(OPENING), V1 = KEYS.slice(0, KEYS.indexOf("dwest"));
    const n = [1, 1200, ...V1.map((k) => Math.round(PARAMS[k][1] === "enum" ? old.p[k] : old.p[k] * 10000)), ...old.pitch.map((v) => Math.round(v * 10000)), ...old.vel.map((v) => Math.round(v * 10000)), ...old.mute, ...old.cables.map((d) => d + 1)];
    let b = ""; for (const x of n) b += String.fromCharCode(x >> 8, x & 255);
    const got = decode(btoa(b)); assert.ok(got); assert.equal(got.snd.p.dwest, 0); for (const k of V1) assert.ok(Math.abs(got.snd.p[k] - old.p[k]) < 1e-4, k);
});
