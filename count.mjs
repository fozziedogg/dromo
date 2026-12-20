/* How many visits: plain numbers, a total and one for each day (UTC). Nothing
 * about who: no cookies, no name, and the counter isn't told which page asked. A visit ends after half an hour
 * away. Only the live page counts, not a copy. */
const LIVE = "fozziedogg.github.io", COUNTER = "https://abacus.jasoncameron.dev/hit/3e5a5d84ab6fcef5/", AWAY = 30 * 60e3;
const add = (key) => fetch(COUNTER + key, { mode: "no-cors", credentials: "omit", referrerPolicy: "no-referrer", keepalive: true }).catch(() => {});

export function countVisit({ host = location.hostname, store = globalThis.localStorage, now = Date.now(), hit = add } = {}) {
    if (host !== LIVE) return;
    try {
        const { at } = JSON.parse(store.getItem("dromo-visit") || "{}");
        store.setItem("dromo-visit", JSON.stringify({ at: now }));
        if (!(now - at < AWAY)) { hit("visits"); hit("visits-" + new Date(now).toISOString().slice(0, 10)); }
    } catch { /* (no storage here: not counted, rather than counted each time) */ }
}
