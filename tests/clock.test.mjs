import test from "node:test";
import assert from "node:assert/strict";
import { createClock, nudge } from "../clock.mjs";
let seed = 7; const rnd = () => ((seed = (seed * 16807) % 2147483647) / 2147483647 - 0.5);
/* ticks at a tempo, each up to `jitter` ms out; gives [last answer, true time of the last tick] */
function run(c, t, count, bpm, jitter = 0) { let r; const ms = 2500 / bpm; for (let i = 0; i < count; i++) { t += ms; r = c.tick(t + rnd() * 2 * jitter); } return [r, t]; }
test("finds the tempo and the beat through a jittery clock", () => {
    for (const bpm of [60, 120, 174]) {
        const c = createClock(); run(c, 0, 48, bpm, 2); c.start();
        const [r, t] = run(c, 48 * 2500 / bpm, 97, bpm, 2);
        assert.ok(Math.abs(r.bpm - bpm) < 0.5, `${r.bpm} for ${bpm}`); assert.equal(r.beat, 4); assert.ok(Math.abs(r.time - t) < 2);
    }
});
test("a tempo change is followed within a beat", () => {
    const c = createClock(); c.start(); const [, t] = run(c, 0, 96, 120, 1), [r] = run(c, t, 24, 90, 1); assert.ok(Math.abs(r.bpm - 90) < 1.5, String(r.bpm));
});
test("start, stop, carry on, and a song position", () => {
    const c = createClock(); let [r, t] = run(c, 0, 24, 120); assert.equal(r, null);
    c.start(); [r, t] = run(c, t, 1, 120); assert.equal(r.beat, 0); [r, t] = run(c, t, 12, 120); assert.equal(r.beat, 0.5);
    c.stop(); [r, t] = run(c, t, 6, 120); assert.equal(r, null); c.resume(); [r, t] = run(c, t, 1, 120); assert.equal(r.beat, 13 / 24);
    c.seek(16); [r] = run(c, t, 1, 120); assert.equal(r.beat, 4);
});
test("a small error closes smoothly, never backwards; a large one jumps", () => {
    const step = 0.0058; assert.equal(nudge(1, step), null);
    for (const e0 of [0.1, -0.1]) { let e = e0; for (let i = 0; i < 700; i++) { const d = nudge(e, step); assert.ok(step + d > 0); e -= d; } assert.ok(Math.abs(e) < 0.002); }
});
