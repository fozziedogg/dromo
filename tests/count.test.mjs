import test from "node:test";
import assert from "node:assert/strict";
import { count } from "../count.mjs";

const at = Date.UTC(2026, 11, 20, 12), MIN = 60e3;
const page = (host = "fozziedogg.github.io") => {
    const kept = {}, hits = [], store = { getItem: (k) => kept[k] ?? null, setItem: (k, v) => { kept[k] = v; } };
    return { hits, go: (what, min) => count(what, { host, store, now: at + min * MIN, hit: (k) => hits.push(k) }) };
};
test("a visit counts once, its first Play once; half an hour away, a new one", () => {
    const p = page(); p.go("visits", 0); p.go("visits", 5); p.go("plays", 6); p.go("plays", 7);
    assert.deepEqual(p.hits, ["visits", "visits-2026-12-20", "plays", "plays-2026-12-20"]);
    p.go("visits", 36); assert.equal(p.hits.length, 4); p.go("visits", 67); p.go("plays", 68); assert.equal(p.hits.length, 8);
});
test("a copy elsewhere doesn't count, and no storage breaks nothing", () => {
    for (const h of ["127.0.0.1", "localhost", "", "someone.github.io"]) { const p = page(h); p.go("visits", 0); assert.equal(p.hits.length, 0); }
    const hits = []; count("visits", { host: "fozziedogg.github.io", store: { getItem() { throw new Error("no"); } }, now: at, hit: (k) => hits.push(k) }); assert.equal(hits.length, 0);
});
