/* How many visits, and how many of them pressed Play: plain numbers, a total and one for each day (UTC). Nothing
 * about who: no cookies, no name, and the counter isn't told which page asked. A visit ends after half an hour
 * away. Only the live page counts, not a copy. */
const LIVE = "fozziedogg.github.io", COUNTER = "https://abacus.jasoncameron.dev/hit/3e5a5d84ab6fcef5/", AWAY = 30 * 60e3;
const add = (key) => fetch(COUNTER + key, { mode: "no-cors", credentials: "omit", referrerPolicy: "no-referrer", keepalive: true }).catch(() => {});

/* what: "visits" or "plays"; each once a visit */
export function count(what, { host = location.hostname, store = globalThis.localStorage, now = Date.now(), hit = add } = {}) {
    if (host !== LIVE) return;
    try {
        const seen = JSON.parse(store.getItem("dromo-visit") || "{}"), same = now - seen.at < AWAY, v = same ? seen : {};
        if (!v[what]) { hit(what); hit(what + "-" + new Date(now).toISOString().slice(0, 10)); }
        store.setItem("dromo-visit", JSON.stringify({ ...v, [what]: 1, at: now }));
    } catch { /* (no storage here: not counted, rather than counted each time) */ }
}
