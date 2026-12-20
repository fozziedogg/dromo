import test from "node:test";
import assert from "node:assert/strict";
import { countVisit } from "../count.mjs";

const at = Date.UTC(2026, 11, 20, 12), MIN = 60e3;
const page = (host = "fozziedogg.github.io") => {
    const kept = {}, hits = [], store = { getItem: (k) => kept[k] ?? null, setItem: (k, v) => { kept[k] = v; } };
    return { hits, go: (min) => countVisit({ host, store, now: at + min * MIN, hit: (k) => hits.push(k) }) };
};
test("a visit counts once; half an hour away, a new one", () => {
    const p = page(); p.go(0); p.go(5); p.go(34);
    assert.deepEqual(p.hits, ["visits", "visits-2026-12-20"]); p.go(65); assert.equal(p.hits.length, 4);
});
test("a copy elsewhere doesn't count, and no storage breaks nothing", () => {
    for (const h of ["127.0.0.1", "localhost", "", "someone.github.io"]) { const p = page(h); p.go(0); assert.equal(p.hits.length, 0); }
    const hits = []; countVisit({ host: "fozziedogg.github.io", store: { getItem() { throw new Error("no"); } }, now: at, hit: (k) => hits.push(k) }); assert.equal(hits.length, 0);
});
