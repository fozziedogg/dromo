/* The page: the steps, the panel and the patch bay, over the engine in worklet.js. The sound lives here
 * (snd) and is sent on; the audio starts with the first Play or strike, as browsers ask. */
import { PARAMS, PRESETS, SOURCES, DESTS, preset, valueText, resetValue, isOff, isIdle, isSwitch, stepText, snapVco, snapStep, tempoStep, canPatch, patch, wire, stateText, encode, decode } from "./synth.mjs";
import { createClock } from "./clock.mjs";

const $ = (id) => document.getElementById(id);
const el = (tag, cls, parent, text) => { const x = document.createElement(tag); if (cls) x.className = cls; if (text !== undefined) x.textContent = text; parent?.append(x); return x; };
const clamp = (x, a = 0, b = 1) => Math.max(a, Math.min(b, x));
/* the main panel, in a DFAM's order: each section's columns, then its top and bottom row: [key, whose, colour];
 * "kill" the button, null a gap. The mixer is one column, three high */
const FACE = [
    ["Oscillators", "pitch", 5, [["vco_decay", "", "pitch"], ["seq_pmod", "", "pitch"], ["vco1_eg", "VCO 1", "vco1"], ["vco1_freq", "VCO 1", "vco1"], ["vco1_wave", "VCO 1", "vco1"],
        ["fm", "", "pitch"], ["sync", "", "pitch"], ["vco2_eg", "VCO 2", "vco2"], ["vco2_freq", "VCO 2", "vco2"], ["vco2_wave", "VCO 2", "vco2"]]],
    ["Mixer", "plain", 1, [["vco1_lvl", "VCO 1", "vco1"], ["noise", "", "plain"], ["vco2_lvl", "VCO 2", "vco2"]]],
    ["Filter", "filter", 3, [["vcf_mode"], ["cutoff"], ["res"], ["vcf_decay"], ["vcf_eg"], ["vcf_mod"]]],
    ["Amp", "amp", 3, [["vca_attack"], "kill", ["volume", "", "plain"], ["vca_decay"], null, ["drive"]]],
];
/* what the DFAM hasn't: under the steps */
const GROUPS = [
    ["Clock and steps", "time", ["clock", "div", "loop", "tempo", "swing", "range"]],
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
const sendTransport = () => { if (!daw) node?.port.postMessage({ play: playing, bpm }); };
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
    if (daw) { say("Your DAW starts and stops it. Press Sync to DAW again to let go."); return; }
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

/* ---- a DAW's MIDI clock: it starts, stops and sets the tempo ---- */
let daw = null;                                     /* { clock, port: the input the clock comes from, midi } */
function showPlaying(on) { playing = on; $("play").textContent = on ? "Stop" : "Play"; $("play").setAttribute("aria-pressed", on); if (!on) showStep(-1); }
/* the audio clock's moment that is heard at a time of the page's */
function heardAt(ms) {
    const t = ctx.getOutputTimestamp?.();
    return t?.performanceTime ? t.contextTime + (ms - t.performanceTime) / 1000 : ctx.currentTime - (ctx.outputLatency || 0) + (ms - performance.now()) / 1000;
}
function onMidi(e) {
    const [b, lo, hi] = e.data, { clock } = daw || {};
    if (!clock || !(b === 0xf2 || b >= 0xf8)) return;
    if (daw.port && daw.port !== e.target) return;      /* (the first port to send a clock has it) */
    if (b === 0xf8) {
        daw.port = e.target;
        const was = clock.bpm, at = clock.tick(e.timeStamp);
        if (clock.bpm && clock.bpm !== was) { bpm = clamp(clock.bpm, 20, 400); showBpm(); say("Following your DAW."); }
        if (at) node.port.postMessage({ follow: { bpm: at.bpm, beat: at.beat, at: heardAt(at.time) } });
    }
    else if (b === 0xfa || b === 0xfb) {
        if (b === 0xfa) clock.start(); else clock.resume();
        daw.port = e.target; node.port.postMessage({ set: [["df_start", "0"]] }); showPlaying(true);
    }
    else if (b === 0xfc) { clock.stop(); node.port.postMessage({ play: false, bpm }); showPlaying(false); }
    else if (b === 0xf2) clock.seek(lo + hi * 128);
}
function listen() { for (const i of daw.midi.inputs.values()) i.onmidimessage = onMidi; if (daw.port?.state === "disconnected") { daw.port = null; node.port.postMessage({ play: false, bpm }); showPlaying(false); say("The MIDI port went away."); } }
async function setSync(on) {
    if (on && !navigator.requestMIDIAccess) { say("This browser can't receive MIDI. Chrome, Edge and Firefox can."); return; }
    if (on) {
        if (!(await ready())) return;
        let midi; try { midi = await navigator.requestMIDIAccess(); } catch { say("The browser didn't allow MIDI, so it can't hear your DAW."); return; }
        if (daw) return;
        flush(); node.port.postMessage({ play: false, bpm }); showPlaying(false);
        daw = { midi, clock: createClock(), port: null }; midi.onstatechange = () => daw && listen(); listen();
        say(midi.inputs.size ? "Waiting for your DAW's clock." : "No MIDI ports found. Turn one on and it's picked up here.");
    } else {
        for (const i of daw.midi.inputs.values()) i.onmidimessage = null;
        daw.midi.onstatechange = null; daw = null; showPlaying(false); setBpm(bpm); say("");
    }
    $("sync").setAttribute("aria-pressed", on); for (const id of ["play", "bpm"]) $(id).disabled = on; dial.classList.toggle("idle", on);
}

/* ---- knobs, bars and switches ---- */
/* snap: what Shift does to a pitch (note to note); without one, Shift is fine */
function dragged(x, { get, set, reset, name, text, travel, snap, arrow }) {
    x.tabIndex = 0; x.setAttribute("role", "slider"); x.setAttribute("aria-label", name); x.setAttribute("aria-orientation", "vertical");
    x.setAttribute("aria-valuemin", 0); x.setAttribute("aria-valuemax", 100);
    let y = 0, v = 0;
    x.addEventListener("pointerdown", (e) => { x.setPointerCapture(e.pointerId); y = e.clientY; v = get(); });
    x.addEventListener("pointermove", (e) => { if (!x.hasPointerCapture(e.pointerId)) return; const d = (y - e.clientY) / (travel * (!e.shiftKey ? 1 : snap ? 4 : 8)); y = e.clientY; if (!d) return; v = clamp(v + d); set(e.shiftKey && snap ? snap(v) : v); });
    x.addEventListener("dblclick", () => set(reset()));
    x.addEventListener("keydown", (e) => {
        const d = { ArrowUp: 0.01, ArrowRight: 0.01, ArrowDown: -0.01, ArrowLeft: -0.01, PageUp: 0.1, PageDown: -0.1 }[e.key];
        if (d && arrow) set(arrow(get(), Math.sign(d) * (Math.abs(d) > 0.05 ? 10 : 1)));
        else if (d && e.shiftKey && snap) set(snap(get(), Math.sign(d))); else if (d) set(clamp(get() + d * (e.shiftKey ? 0.1 : 1))); else if (e.key === "Home") set(0); else if (e.key === "End") set(1); else if (e.key === "Delete" || e.key === "Backspace") set(reset()); else return;
        e.preventDefault();
    });
    return () => { x.setAttribute("aria-valuenow", Math.round(get() * 100)); x.setAttribute("aria-valuetext", text()); };
}
const point = (v, r) => { const a = (135 + 270 * v) * Math.PI / 180; return `${(28 + r * Math.cos(a)).toFixed(2)} ${(28 + r * Math.sin(a)).toFixed(2)}`; };
const arc = (a, b) => `M ${point(a, 23)} A 23 23 0 ${(b - a) * 270 > 180 ? 1 : 0} 1 ${point(b, 23)}`;
function change(key, v) { snd.p[key] = v; send(...wire(key, v)); edited(); redraw(); }
/* (a control names its VCO where the section doesn't) */
const shownName = (name, group) => (/^VCO/.test(group) ? group + " " + name.toLowerCase() : name);
function knob(parent, key, group) {
    const [name, kind] = PARAMS[key], x = el("div", "knob" + (/^vco[12]_freq$/.test(key) ? " notes" : ""), parent);
    el("div", "name", x, shownName(name, group));
    x.insertAdjacentHTML("beforeend", `<svg viewBox="0 0 56 50" aria-hidden="true"><path d="${arc(0, 1)}" fill="none" stroke="#3b4042" stroke-width="5" stroke-linecap="round"/><path class="v" fill="none" stroke="var(--c)" stroke-width="5" stroke-linecap="round"/><circle cx="28" cy="28" r="16" fill="#2d3133"/><path class="p" stroke="#fff" stroke-width="3" stroke-linecap="round"/></svg>`);
    const val = el("div", "val", x), v = x.querySelector(".v"), p = x.querySelector(".p"), text = () => valueText(key, snd.p[key], snd.p);
    const aria = dragged(x, { name: group + " " + name, text, travel: 220, snap: /^vco[12]_freq$/.test(key) ? snapVco : undefined, arrow: key === "tempo" ? tempoStep : undefined, get: () => snd.p[key], set: (n) => change(key, n), reset: () => resetValue(key) });
    draws.push(() => {
        const f = snd.p[key], from = kind === "bip" ? 0.5 : 0, off = isOff(key, f);
        v.setAttribute("d", off || f === from ? "" : arc(Math.min(from, f), Math.max(from, f)));
        p.setAttribute("d", `M ${point(f, 7)} L ${point(f, 14)}`);
        val.textContent = text(); x.classList.toggle("off", off); x.classList.toggle("idle", isIdle(key, snd.p)); aria();
    });
}
function choice(parent, key, group) {
    const [name, , , opts] = PARAMS[key], x = el("div", "switch", parent);
    el("div", "name", x, shownName(name, group));
    const b = el("button", "", x);
    b.onclick = (e) => change(key, (snd.p[key] + (e.shiftKey ? opts.length - 1 : 1)) % opts.length);
    draws.push(() => { b.textContent = opts[snd.p[key]]; b.setAttribute("aria-label", `${group} ${name}: ${opts[snd.p[key]]}`); x.classList.toggle("idle", isIdle(key, snd.p)); });
}

/* ---- the steps: the pads, then a row for pitch and a row for velocity ---- */
const pads = [];
function showStep(s) { pads.forEach((x, i) => x.classList.toggle("now", playing && i === s)); }
function row(which, title, colour, key, reset, text, snap) {
    const h = el("h2", "", $("steps"), title); if (snap) el("small", "", h, "Hold Shift to move by notes"); h.style.setProperty("--c", `var(--${colour})`);
    const bars = Array.from({ length: 8 }, () => el("div", "bar" + (which === "pitch" ? " mid" : ""), $("steps")));
    bars.forEach((x, s) => {
        const fill = el("i", "", x), read = el("div", "read" + (snap ? " notes" : ""), $("steps")), say = () => text(snd[which][s]); x.style.setProperty("--c", `var(--${colour})`);
        const aria = dragged(x, { name: `Step ${s + 1} ${title.toLowerCase()}`, text: say, travel: 160, snap, get: () => snd[which][s], reset: () => reset,
            set: (v) => { snd[which][s] = v; send(key + (s + 1), v.toFixed(4)); edited(); redraw(); } });
        draws.push(() => {
            const v = snd[which][s];
            if (which === "pitch") { fill.style.bottom = `calc(${Math.min(v, 0.5) * 100}% - 1px)`; fill.style.height = `calc(${Math.abs(v - 0.5) * 100}% + 3px)`; }
            else { fill.style.bottom = 0; fill.style.height = v * 100 + "%"; }
            read.textContent = say(); for (const y of [x, read]) y.classList.toggle("muted", !!snd.mute[s]); aria();
        });
    });
}
function buildSteps() {
    for (let s = 0; s < 8; s++) {
        const pad = el("button", "pad", $("steps"), s + 1); pads.push(pad); pad.setAttribute("aria-label", `Strike step ${s + 1}`);
        pad.addEventListener("pointerdown", (e) => { if (e.button === 0) strike(s); });
        pad.addEventListener("click", (e) => { if (e.detail === 0) strike(s); });   /* (from the keyboard) */
    }
    row("pitch", "Pitch", "pitch", "df_p", 0.5, (v) => stepText(v, snd.p), (v, dir) => snapStep(v, snd.p, dir));
    row("vel", "Velocity", "plain", "df_v", 0.8, (v) => (v <= 0.001 ? "rest" : String(Math.round(v * 100))));
    for (let s = 0; s < 8; s++) {
        const mute = el("button", "mute", $("steps"), "Mute"); mute.setAttribute("aria-label", `Mute step ${s + 1}`);
        mute.onclick = () => { snd.mute[s] ^= 1; send("df_m" + (s + 1), String(snd.mute[s])); edited(); redraw(); };
        draws.push(() => mute.setAttribute("aria-pressed", !!snd.mute[s]));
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
function setBpm(v) { bpm = clamp(Math.round((+v || 120) * 10) / 10, 40, 300); showBpm(); sendTransport(); }
function use(sound) { snd = sound; sendSound(); hold(-1); redraw(); }
function fromLink() {
    const m = /^#s=([\w-]+)$/.exec(location.hash); if (!m) return false;
    const x = decode(m[1]); if (!x) { say("That link's sound couldn't be read."); return false; }
    $("preset").value = "link"; $("preset").querySelector("[value=link]").hidden = false; if (!daw) setBpm(x.bpm); use(x.snd); return true;
}

for (const [title, colour, cols, items] of FACE) {
    const g = el("section", "part", $("face")); g.style.setProperty("--c", `var(--${colour})`); g.style.setProperty("--n", cols);
    const h = el("h2", "", g, title), c = el("div", "spots" + (cols === 1 ? " stack" : ""), g);
    if (title === "Oscillators") el("small", "", h, "Shift + pitch moves by notes");
    for (const x of items) {
        if (x === "kill") { const b = el("button", "", c, "Kill"); b.id = "kill"; b.title = "Silence everything now"; continue; }
        if (!x) { el("span", "", c); continue; }
        const [key, who, hue] = x; (isSwitch(key) ? choice : knob)(c, key, who || title);
        if (hue) c.lastElementChild.style.setProperty("--c", `var(--${hue})`);
    }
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
/* the tempo's knob: whole BPM, tenths with Shift; the number beside it, a click selects it to type over */
const BPM_LOW = 40, BPM_SPAN = 260;
let tenths = false;
const dial = $("dial"), dialAria = dragged(dial, { name: "Tempo", text: () => bpm + " BPM", travel: 520, get: () => (bpm - BPM_LOW) / BPM_SPAN, reset: () => (120 - BPM_LOW) / BPM_SPAN,
    snap: (v) => { tenths = true; return v; }, arrow: (v, by) => v + by / BPM_SPAN,
    set: (v) => { const x = BPM_LOW + v * BPM_SPAN, fine = tenths; tenths = false; if (!daw) { setBpm(fine ? x : Math.round(x)); edited(); } } });
dial.querySelector(".t").setAttribute("d", arc(0, 1));
function showBpm() {
    const f = clamp((bpm - BPM_LOW) / BPM_SPAN); $("bpm").value = bpm;
    dial.querySelector(".v").setAttribute("d", f > 0.002 ? arc(0, f) : ""); dial.querySelector(".p").setAttribute("d", `M ${point(f, 7)} L ${point(f, 14)}`); dialAria();
}
$("bpm").addEventListener("pointerdown", (e) => { if (document.activeElement !== e.target) { e.preventDefault(); e.target.focus(); } });
$("bpm").addEventListener("mousedown", (e) => { if (e.detail === 1 && !e.target.dataset.typing) e.preventDefault(); });
$("bpm").addEventListener("focus", (e) => e.target.select());
$("bpm").addEventListener("input", (e) => { e.target.dataset.typing = 1; });
$("bpm").addEventListener("blur", (e) => { delete e.target.dataset.typing; showBpm(); });
$("bpm").addEventListener("keydown", (e) => {
    if (e.key === "Enter") e.target.blur();
    const d = { ArrowUp: 1, ArrowDown: -1 }[e.key];
    if (d) { e.preventDefault(); setBpm((+e.target.value || bpm) + d); edited(); e.target.select(); }
});
/* Shift held: the pitches that will move by notes show it */
const shifted = (on) => document.body.classList.toggle("shift", on);
addEventListener("keydown", (e) => { if (e.key === "Shift") shifted(true); });
addEventListener("keyup", (e) => { if (e.key === "Shift") shifted(false); });
addEventListener("blur", () => shifted(false));
$("play").onclick = () => setPlaying(!playing);
/* stopped and silent, echoes too; with a DAW, until it next starts */
$("kill").onclick = () => { if (!node) return; flush(); if (!daw) node.port.postMessage({ play: false, bpm }); node.port.postMessage({ kill: 1 }); showPlaying(false); };
$("sync").onclick = () => setSync(!daw);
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
showBpm();
if (!fromLink()) redraw();
