/* The page: the steps, the panel and the patch bay, over the engine in worklet.js. The sound lives here
 * (snd) and is sent on; the audio starts with the first Play or strike, as browsers ask. */
import { PARAMS, PRESETS, SOURCES, DESTS, preset, valueText, isOff, isIdle, isSwitch, stepText, canPatch, patch, wire, stateText, encode, decode } from "./synth.mjs";

const $ = (id) => document.getElementById(id);
const el = (tag, cls, parent, text) => { const x = document.createElement(tag); if (cls) x.className = cls; if (text !== undefined) x.textContent = text; parent?.append(x); return x; };
const clamp = (x, a = 0, b = 1) => Math.max(a, Math.min(b, x));
const GROUPS = [
    ["VCO 1", "vco1", ["vco1_lvl", "vco1_freq", "vco1_eg", "vco1_wave"]],
    ["VCO 2", "vco2", ["vco2_lvl", "vco2_freq", "vco2_eg", "vco2_wave"]],
    ["Noise and both VCOs", "pitch", ["noise", "vco_decay", "fm", "range", "sync", "seq_pmod"]],
    ["Filter", "filter", ["cutoff", "res", "vcf_eg", "vcf_decay", "vcf_mod", "vcf_mode"]],
    ["Amp", "amp", ["vca_decay", "drive", "volume", "vca_attack"]],
    ["Clock", "time", ["clock", "div", "loop", "tempo", "swing"]],
    ["LFO", "lfo", ["lfo_rate", "lfo_amt", "lfo_wave", "lfo_sync"]],
    ["Delay", "echo", ["dly_time", "dly_fdbk", "dly_tone", "dly_space", "dly_mix", "dly_sync", "dly_mode", "dly_type", "dly_ping"]],
    ["Spring reverb", "vco1", ["spr_mix", "spr_type"]],
];
const SOURCE_COLOURS = ["#ff5447", "#ff9d94", "#b6e13a", "#2cc7bd", "#ff8a2b", "#35d07f", "#ff7ac8", "#eef1ee", "#ffd52e", "#a784ff"];

let snd = preset(0), bpm = 120, playing = false;
const draws = [], redraw = () => draws.forEach((d) => d());
const say = (t) => { $("status").textContent = t; };

/* ---- the engine ---- */
let node = null, ctx = null, starting = null;
const pending = new Map();
function send(k, v) {
    if (!node) return;                              /* (not started: the whole sound goes when it does) */
    if (!pending.size) setTimeout(flush, 12);
    pending.set(k, v);
}
function flush() { if (pending.size) { node.port.postMessage({ set: [...pending] }); pending.clear(); } }
const sendTransport = () => node?.port.postMessage({ play: playing, bpm });
function sendSound() { pending.clear(); node?.port.postMessage({ set: [["state", stateText(snd)]] }); }
async function boot() {
    const Ctx = window.AudioContext;
    if (!Ctx || !window.AudioWorkletNode) throw new Error("this browser can't run it. Try a current Chrome, Firefox or Safari");
    ctx = new Ctx({ sampleRate: 44100, latencyHint: "interactive" });
    const running = ctx.resume();                   /* (asked for while the click still counts) */
    const [res] = await Promise.all([fetch("dromo.wasm"), ctx.audioWorklet.addModule("worklet.js")]);
    if (!res.ok) throw new Error("the synth didn't download");
    const wasm = await res.arrayBuffer();
    const n = new AudioWorkletNode(ctx, "dromo", { numberOfInputs: 0, outputChannelCount: [2] });
    await new Promise((ok, no) => {
        n.port.onmessage = ({ data: d }) => { if (d.ready) ok(); else if (d.error) no(new Error(d.error)); else if (d.step !== undefined) showStep(d.step); };
        n.onprocessorerror = () => { no(new Error("the synth stopped")); say("The synth stopped. Reload the page to start it again."); };
        n.port.postMessage({ wasm }, [wasm]);
    });
    const an = ctx.createAnalyser(); an.fftSize = 2048;
    n.connect(an).connect(ctx.destination);
    node = n; sendSound(); scope(an);
    await running;
}
async function ready() {
    try { if (!starting) { say("Starting…"); starting = boot(); starting.then(() => say(""), () => {}); } await starting; if (ctx.state !== "running") await ctx.resume(); return true; }
    catch (e) { starting = null; ctx?.close(); ctx = node = null; say("Couldn't start: " + e.message + "."); return false; }
}
async function setPlaying(on) {
    playing = on;
    $("play").textContent = on ? "Stop" : "Play"; $("play").setAttribute("aria-pressed", on);
    if (on && !(await ready())) { playing = false; $("play").textContent = "Play"; $("play").setAttribute("aria-pressed", false); return; }
    if (playing) node.port.postMessage({ set: [["df_start", "0"]] });
    flush(); sendTransport();
    if (!playing) showStep(-1);
}
/* a step struck: playing, the sequence jumps there; stopped, just heard */
async function strike(s) {
    if (!(await ready())) return;
    flush();
    node.port.postMessage({ set: [playing ? ["df_jump", String(s)] : ["df_strike", s + " " + (snd.vel[s] || 0.8)], ["df_v" + (s + 1), String(snd.vel[s])]] });
}

/* ---- knobs, bars and switches ---- */
function dragged(x, { get, set, reset, name, text, travel }) {
    x.tabIndex = 0; x.setAttribute("role", "slider"); x.setAttribute("aria-label", name); x.setAttribute("aria-orientation", "vertical");
    x.setAttribute("aria-valuemin", 0); x.setAttribute("aria-valuemax", 100);
    let y = 0;
    x.addEventListener("pointerdown", (e) => { x.setPointerCapture(e.pointerId); y = e.clientY; });
    x.addEventListener("pointermove", (e) => { if (!x.hasPointerCapture(e.pointerId)) return; const d = (y - e.clientY) / (travel * (e.shiftKey ? 8 : 1)); y = e.clientY; if (d) set(clamp(get() + d)); });
    x.addEventListener("dblclick", () => set(reset()));
    x.addEventListener("keydown", (e) => {
        const d = { ArrowUp: 0.01, ArrowRight: 0.01, ArrowDown: -0.01, ArrowLeft: -0.01, PageUp: 0.1, PageDown: -0.1 }[e.key];
        if (d) set(clamp(get() + d * (e.shiftKey ? 0.1 : 1))); else if (e.key === "Home") set(0); else if (e.key === "End") set(1); else if (e.key === "Delete" || e.key === "Backspace") set(reset()); else return;
        e.preventDefault();
    });
    return () => { x.setAttribute("aria-valuenow", Math.round(get() * 100)); x.setAttribute("aria-valuetext", text()); };
}
const point = (v, r) => { const a = (135 + 270 * v) * Math.PI / 180; return `${(28 + r * Math.cos(a)).toFixed(2)} ${(28 + r * Math.sin(a)).toFixed(2)}`; };
const arc = (a, b) => `M ${point(a, 23)} A 23 23 0 ${(b - a) * 270 > 180 ? 1 : 0} 1 ${point(b, 23)}`;
function change(key, v) { snd.p[key] = v; send(...wire(key, v)); edited(); redraw(); }
function knob(parent, key, group) {
    const [name, kind] = PARAMS[key], x = el("div", "knob", parent);
    el("div", "name", x, name);
    x.insertAdjacentHTML("beforeend", `<svg viewBox="0 0 56 50" aria-hidden="true"><path d="${arc(0, 1)}" fill="none" stroke="#3b4042" stroke-width="5" stroke-linecap="round"/><path class="v" fill="none" stroke="var(--c)" stroke-width="5" stroke-linecap="round"/><circle cx="28" cy="28" r="16" fill="#2d3133"/><path class="p" stroke="#fff" stroke-width="3" stroke-linecap="round"/></svg>`);
    const val = el("div", "val", x), v = x.querySelector(".v"), p = x.querySelector(".p"), text = () => valueText(key, snd.p[key], snd.p);
    const aria = dragged(x, { name: group + " " + name, text, travel: 220, get: () => snd.p[key], set: (n) => change(key, n), reset: () => PARAMS[key][2] });
    draws.push(() => {
        const f = snd.p[key], from = kind === "bip" ? 0.5 : 0, off = isOff(key, f);
        v.setAttribute("d", off || f === from ? "" : arc(Math.min(from, f), Math.max(from, f)));
        p.setAttribute("d", `M ${point(f, 7)} L ${point(f, 14)}`);
        val.textContent = text(); x.classList.toggle("off", off); x.classList.toggle("idle", isIdle(key, snd.p)); aria();
    });
}
function choice(parent, key, group) {
    const [name, , , opts] = PARAMS[key], x = el("div", "switch", parent);
    el("div", "name", x, name);
    const b = el("button", "", x);
    b.onclick = (e) => change(key, (snd.p[key] + (e.shiftKey ? opts.length - 1 : 1)) % opts.length);
    draws.push(() => { b.textContent = opts[snd.p[key]]; b.setAttribute("aria-label", `${group} ${name}: ${opts[snd.p[key]]}`); x.classList.toggle("idle", isIdle(key, snd.p)); });
}

/* ---- the steps ---- */
const stepEls = [];
function showStep(s) { stepEls.forEach((x, i) => x.classList.toggle("now", playing && i === s)); }
function bar(parent, s, row, key, name, colour, text) {
    const x = el("div", "bar" + (row === "pitch" ? " mid" : ""), parent), fill = el("i", "", x); x.style.setProperty("--c", `var(--${colour})`);
    const aria = dragged(x, { name: `Step ${s + 1} ${name}`, text, travel: 130, get: () => snd[row][s], reset: () => (row === "pitch" ? 0.5 : 0.8),
        set: (v) => { snd[row][s] = v; send(key + (s + 1), v.toFixed(4)); edited(); redraw(); } });
    draws.push(() => {
        const v = snd[row][s];
        if (row === "pitch") { fill.style.bottom = `calc(${Math.min(v, 0.5) * 100}% - 1px)`; fill.style.height = `calc(${Math.abs(v - 0.5) * 100}% + 3px)`; }
        else { fill.style.bottom = 0; fill.style.height = v * 100 + "%"; }
        aria();
    });
}
function buildSteps() {
    for (let s = 0; s < 8; s++) {
        const x = el("div", "step", $("steps")); stepEls.push(x);
        const pad = el("button", "pad", x, s + 1); pad.setAttribute("aria-label", `Strike step ${s + 1}`);
        pad.addEventListener("pointerdown", (e) => { if (e.button === 0) strike(s); });
        pad.addEventListener("click", (e) => { if (e.detail === 0) strike(s); });   /* (from the keyboard) */
        const bars = el("div", "bars", x), pitch = () => stepText(snd.pitch[s], snd.p), vel = () => (snd.vel[s] <= 0.001 ? "rest" : String(Math.round(snd.vel[s] * 100)));
        bar(bars, s, "pitch", "df_p", "pitch", "pitch", pitch); bar(bars, s, "vel", "df_v", "velocity", "plain", vel);
        const read = el("div", "read", x), a = el("span", "", read), b = el("span", "v", read);
        const mute = el("button", "mute", x, "Mute"); mute.setAttribute("aria-label", `Mute step ${s + 1}`);
        mute.onclick = () => { snd.mute[s] ^= 1; send("df_m" + (s + 1), String(snd.mute[s])); edited(); redraw(); };
        draws.push(() => { a.textContent = pitch(); b.textContent = vel(); x.classList.toggle("muted", !!snd.mute[s]); mute.setAttribute("aria-pressed", !!snd.mute[s]); });
    }
}

/* ---- the patch bay ---- */
const srcEls = [], dstEls = [];
let held = -1, dragTo = null;
function plug(s, d) {
    const before = snd.cables; snd.cables = patch(before, s, d);
    snd.cables.forEach((x, i) => { if (x !== before[i]) send("df_c" + i, String(x)); });
    hold(-1); edited(); redraw();
}
function hold(s) {
    held = s; dragTo = null;
    srcEls.forEach((x, i) => { x.classList.toggle("held", i === s); x.setAttribute("aria-pressed", i === s); });
    dstEls.forEach((x, d) => { x.classList.toggle("can", s >= 0 && canPatch(s, d)); x.classList.toggle("no", s >= 0 && !canPatch(s, d)); });
    drawCables();
}
function drawCables() {
    const svg = $("cables"), box = svg.getBoundingClientRect(); svg.replaceChildren();
    const at = (x) => { const r = x.querySelector("b").getBoundingClientRect(); return [r.x + r.width / 2 - box.x, r.y + r.height / 2 - box.y]; };
    const draw = ([x0, y0], [x1, y1], c) => {
        const sag = 30 + Math.abs(x1 - x0) * 0.12, p = document.createElementNS("http://www.w3.org/2000/svg", "path");
        p.setAttribute("d", `M ${x0} ${y0} C ${x0} ${y0 + sag + 30}, ${x1} ${y1 - 30 + sag}, ${x1} ${y1}`); p.setAttribute("stroke", c); svg.append(p);
    };
    snd.cables.forEach((d, s) => { if (d >= 0) draw(at(srcEls[s]), at(dstEls[d]), SOURCE_COLOURS[s]); });
    if (held >= 0 && dragTo) draw(at(srcEls[held]), [dragTo[0] - box.x, dragTo[1] - box.y], SOURCE_COLOURS[held]);
}
function buildBay() {
    SOURCES.forEach((name, s) => {
        const x = el("button", "jack", $("sources")); el("b", "", x); el("span", "", x, name); x.style.setProperty("--c", SOURCE_COLOURS[s]); srcEls.push(x);
        let from = null, was = false;
        x.addEventListener("pointerdown", (e) => { x.setPointerCapture(e.pointerId); from = [e.clientX, e.clientY]; was = held === s; hold(s); });
        x.addEventListener("pointermove", (e) => { if (from && Math.hypot(e.clientX - from[0], e.clientY - from[1]) > 8 || dragTo) { dragTo = [e.clientX, e.clientY]; drawCables(); } });
        x.addEventListener("pointerup", (e) => {
            const moved = dragTo; from = null;
            if (!moved) { if (was) hold(-1); return; }
            const d = dstEls.indexOf(document.elementFromPoint(e.clientX, e.clientY)?.closest(".jack"));
            if (d >= 0 && canPatch(s, d)) plug(s, d); else hold(-1);
        });
        x.addEventListener("pointercancel", () => { from = null; hold(-1); });
        x.addEventListener("click", (e) => { if (e.detail === 0) hold(held === s ? -1 : s); });
        draws.push(() => { const d = snd.cables[s]; x.setAttribute("aria-label", `Source ${name}` + (d >= 0 ? `, into ${DESTS[d]}` : "")); });
    });
    DESTS.forEach((name, d) => {
        const x = el("button", "jack", $("dests")); el("b", "", x); el("span", "", x, name); dstEls.push(x);
        x.onclick = () => { const s = snd.cables.indexOf(d); if (held >= 0) { if (canPatch(held, d)) plug(held, d); } else if (s >= 0) plug(s, -1); };
        draws.push(() => { const s = snd.cables.indexOf(d); x.style.setProperty("--c", s >= 0 ? SOURCE_COLOURS[s] : "#8b9391"); x.setAttribute("aria-label", `Destination ${name}` + (s >= 0 ? `, from ${SOURCES[s]}` : "")); });
    });
    draws.push(drawCables);
    new ResizeObserver(drawCables).observe($("bay"));
}

/* ---- the picture of what's heard ---- */
function scope(an) {
    const c = $("scope"), g = c.getContext("2d"), buf = new Float32Array(an.fftSize);
    (function frame() {
        if (an.context.state === "closed") return;
        an.getFloatTimeDomainData(buf);
        let at = 0; for (let i = 1; i < 1024; i++) if (buf[i - 1] < 0 && buf[i] >= 0) { at = i; break; }
        g.clearRect(0, 0, c.width, c.height); g.strokeStyle = "#ff8a2b"; g.lineWidth = 3; g.beginPath();
        for (let x = 0; x < c.width; x += 2) g.lineTo(x, c.height / 2 * (1 - 0.9 * buf[at + Math.floor(x / c.width * 1024)]));
        g.stroke(); requestAnimationFrame(frame);
    })();
}

/* ---- sounds and links ---- */
function edited() { if (location.hash) history.replaceState(null, "", location.pathname + location.search); }
function setBpm(v) { bpm = clamp(Math.round((+v || 120) * 10) / 10, 40, 300); $("bpm").value = bpm; sendTransport(); }
function use(sound) { snd = sound; sendSound(); hold(-1); redraw(); }
function fromLink() {
    const m = /^#s=([\w-]+)$/.exec(location.hash); if (!m) return false;
    const x = decode(m[1]); if (!x) { say("That link's sound couldn't be read."); return false; }
    $("preset").value = "link"; $("preset").querySelector("[value=link]").hidden = false; setBpm(x.bpm); use(x.snd); return true;
}

for (const [name, colour, keys] of GROUPS) {
    const g = el("section", "group", $("panel")); g.style.setProperty("--c", `var(--${colour})`); el("h2", "", g, name);
    const c = el("div", "controls", g);
    for (const key of keys) (isSwitch(key) ? choice : knob)(c, key, name);
}
buildSteps(); buildBay();
PRESETS.forEach((n, i) => { el("option", "", $("preset"), n).value = i; });
{ const o = el("option", "", $("preset"), "From a link"); o.value = "link"; o.hidden = true; }
$("preset").onchange = (e) => { if (e.target.value !== "link") { edited(); use(preset(+e.target.value)); say(""); } };
$("bpm").onchange = (e) => { setBpm(e.target.value); edited(); };
$("play").onclick = () => setPlaying(!playing);
$("share").onclick = async () => {
    const url = location.origin + location.pathname + "#s=" + encode(snd, bpm);
    history.replaceState(null, "", url);
    try { await navigator.clipboard.writeText(url); say("Link copied."); } catch { say("The link is in the address bar."); }
};
addEventListener("keydown", (e) => {
    if (e.metaKey || e.ctrlKey || e.altKey || e.repeat || /^(INPUT|SELECT)$/.test(e.target.tagName)) return;
    if (e.code === "Space") { e.preventDefault(); if (e.target.tagName !== "BUTTON" || e.target.id === "play") setPlaying(!playing); else e.target.click(); }
    else if (e.key === "Escape") hold(-1);
    else if (/^[1-8]$/.test(e.key)) strike(+e.key - 1);
});
addEventListener("keyup", (e) => { if (e.code === "Space" && e.target.tagName === "BUTTON") e.preventDefault(); });
addEventListener("hashchange", fromLink);
if (!fromLink()) redraw();
