/* A small screen: the same controls on five pages, side by side, and nothing scrolls. A drag that starts on a control is
 * the control's; one that starts beside them turns the page, as the tabs do. A larger screen: everything back in place. */
const $ = (id) => document.getElementById(id);
const small = matchMedia("(max-width: 820px)"), calm = matchMedia("(prefers-reduced-motion: reduce)");
export const paged = () => document.body.classList.contains("paged");

/* ---- what's where: each page's sections; the rest in the top strip and the menu ---- */
const MOVES = [
    ...[["#seq, #panel .group", [0, 1]], ["#face .part", [0, 1]], ["#face .part", [2, 3]], ["#panel .group", [1, 2, 3]], ["#bay", [0]]]
        .map(([from, which], i) => [from, which, () => $("pages").children[i]]),
    ["#scope, #status", [0, 1], () => $("now")],
    ['#face .knob[aria-label="Amp Volume"]', [0], () => document.querySelector("header")],
    ["h1, #sync, #outfield, #share, .code, footer", [0, 1, 2, 3, 4, 5],     /* (.code: an older copy of the page had a link) */
        () => $("menubody")],
];
const places = [];                                  /* [node, the marker where it lives, its place on a small screen] */
function arrange() {
    if (!places.length) for (const [from, which, to] of MOVES) {
        const all = [...document.querySelectorAll(from)];
        for (const i of which) if (all[i]) { const mark = document.createComment(""); all[i].before(mark); places.push([all[i], mark, to()]); }
    }
    document.body.classList.toggle("paged", small.matches);
    for (const [x, mark, to] of places) if (small.matches) to.append(x); else mark.after(x);
    if (!small.matches && $("menu").open) $("menu").close();
    go(at, false);
}

/* ---- the pages ---- */
let at = 0;
const place = (x, moving) => { const p = $("pages"); p.style.transition = moving && !calm.matches ? "transform .22s ease-out" : "none"; p.style.transform = small.matches ? `translateX(${x})` : ""; };
function go(i, moving = true) {
    const all = [...$("pages").children]; at = Math.max(0, Math.min(all.length - 1, i)); place(-100 * at + "%", moving);
    all.forEach((x, k) => { x.inert = small.matches && k !== at; });
    document.querySelectorAll("#tabs button").forEach((b, k) => { if (k === at) b.setAttribute("aria-current", "page"); else b.removeAttribute("aria-current"); });
}
const CONTROL = "button, select, input, a, .knob, .bar, #dial, dialog";
function swipes() {
    let from = null, on = false, dx = 0;
    const end = (e) => {
        if (!from) return;
        const fast = Math.abs(dx) / Math.max(1, e.timeStamp - from[2]) > 0.3, turn = on && e.type === "pointerup" && (Math.abs(dx) > innerWidth / 4 || (fast && Math.abs(dx) > 20));
        from = null; if (on) go(at - (turn ? Math.sign(dx) : 0)); on = false;
    };
    addEventListener("pointerdown", (e) => { if (paged() && e.isPrimary && !e.button && !e.target.closest(CONTROL)) { from = [e.clientX, e.clientY, e.timeStamp]; on = false; dx = 0; } });
    addEventListener("pointermove", (e) => {
        if (!from || !e.isPrimary) return;
        dx = e.clientX - from[0];
        if (!on) { const dy = Math.abs(e.clientY - from[1]); if (Math.abs(dx) > 8 && Math.abs(dx) > dy) on = true; else { if (dy > 24) from = null; return; } }
        const last = $("pages").children.length - 1, edge = (at === 0 && dx > 0) || (at === last && dx < 0);
        place(`calc(${-100 * at}% + ${edge ? dx / 4 : dx}px)`, false);
    });
    for (const t of ["pointerup", "pointercancel"]) addEventListener(t, end);
    /* the browser's own scrolling and zooming, off; but the menu's, which is for reading */
    document.addEventListener("touchmove", (e) => { if (paged() && e.cancelable && !e.target.closest("dialog")) e.preventDefault(); }, { passive: false });
}

/* ---- what's being moved, large at the top (a finger covers the control itself) ---- */
let clearing = 0;
export function showNow(name, text) { if (!paged()) return; clearTimeout(clearing); $("nowname").textContent = name; $("nowval").textContent = text; $("now").classList.add("on"); }
export function doneNow() { clearTimeout(clearing); clearing = setTimeout(() => $("now").classList.remove("on"), 900); }

export function startPhone() {
    document.querySelectorAll("#tabs button").forEach((b, i) => { b.onclick = () => go(i); });
    $("openmenu").onclick = () => { $("menu").showModal(); $("menubody").scrollTop = 0; }; $("closemenu").onclick = () => $("menu").close();
    swipes(); small.addEventListener("change", arrange); arrange();
}
