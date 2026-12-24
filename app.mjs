/* The page: the steps, the panel and the patch bay, over the engine in worklet.js. The sound lives here
 * (snd) and is sent on; the audio starts with the first Play or strike, as browsers ask. */
import { destsOf, WEST_DEST_NAMES, WEST_SOURCE_NAMES } from "./synth.mjs";
import { PARAMS, WEST_NAMES, WEST_START, isWest, PRESETS, OPENING, SOURCES, DESTS, preset, valueText, resetValue, isOff, isIdle, isSwitch, stepText, snapVco, snapStep, tempoStep, canPatch, patch, wire, stateText, encode, decode } from "./synth.mjs";
import { createClock } from "./clock.mjs";
import { countVisit } from "./count.mjs";
import { paged, showNow, doneNow, startPhone } from "./phone.mjs";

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
/* the West voice's face, section by section (null: the classic one stays): the note, its fold, the modulator; the gate */
const WEST_FACE = [   /* (as the Move's OSC page: the main osc, a sine, its fold the wave's shape; the modulator) */
    ["Oscillators", 5, [["vco1_lvl", "", "vco1"], ["vco1_freq", "", "vco1"], ["w_cfine", "", "vco1"], ["vco1_eg", "", "vco1"], ["vco_decay", "", "vco1"],
        ["timbre", "", "vco1"], ["vco2_eg", "", "vco1"], ["vcf_decay", "", "fold"], null, ["noise", "", "plain"],
        ["fm", "", "vco2"], ["fmam", "", "vco2"], ["vco2_freq", "", "vco2"], ["modwave", "", "vco2"], ["dw_meg", "", "vco2"]]],
    null,
    ["Gate", 3, [["cutoff"], ["dw_lcv"], ["vcf_mod"], ["lpg"], ["vactrol"], null, ["dw_body", "", "body"], ["dw_absb", "", "body"], null]],   /* (Gate CV amount: a cable into Gate at rest, as the Move's cvLP) */
    null,
];
/* what the DFAM hasn't: under the steps */
const GROUPS = [
    ["Clock and steps", "time", ["clock", "div", "loop", "tempo", "swing", "range"]],
    ["LFO", "lfo", ["lfo_rate", "lfo_amt", "lfo_wave", "lfo_sync"]],
    ["Delay", "echo", ["dly_time", "dly_fdbk", "dly_tone", "dly_space", "dly_mix", "dly_sync", "dly_mode", "dly_type", "dly_ping"]],
    ["Spring reverb", "vco1", ["spr_mix", "spr_type"]],
];
const SOURCE_COLOURS = ["#ff5447", "#ff9d94", "#b6e13a", "#2cc7bd", "#ff8a2b", "#35d07f", "#ff7ac8", "#eef1ee", "#ffd52e", "#a784ff"];

let snd = preset(OPENING), bpm = 120, playing = false;
const draws = [], redraw = () => draws.forEach((d) => d());
/* (a phone: a message shows over the tabs a while) */
let saying = 0;
const say = (t) => { $("status").textContent = t; clearTimeout(saying); $("now").classList.toggle("msg", !!t); if (t) saying = setTimeout(() => $("now").classList.remove("msg"), 3500); };

/* ---- the engine ---- */
let node = null, ctx = null, starting = null, master = null;
let cold = true;                                    /* the audio has been off: wake it silent (wake) */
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
    if (outId) await ctx.setSinkId(outId).catch(() => { outId = ""; $("out").value = ""; });
    const [res] = await Promise.all([fetch("dromo.wasm"), ctx.audioWorklet.addModule("worklet.js")]);
    if (!res.ok) throw new Error("the synth didn't download");
    const wasm = await res.arrayBuffer();
    const n = new AudioWorkletNode(ctx, "dromo", { numberOfInputs: 0, outputChannelCount: [2] });
    await new Promise((ok, no) => {
        n.port.onmessage = ({ data: d }) => { if (d.ready) ok(); else if (d.error) no(new Error(d.error)); else if (d.step !== undefined) showStep(d.step); };
        n.onprocessorerror = () => { no(new Error("the synth stopped")); say("The synth stopped. Reload the page to start it again."); };
        n.port.postMessage({ wasm, state: stateText(snd) }, [wasm]);
    });
    const an = ctx.createAnalyser(); an.fftSize = 4096;
    master = ctx.createGain(); master.gain.value = 0;
    n.connect(an).connect(master).connect(ctx.destination);
    ctx.onstatechange = () => { if (ctx && ctx.state !== "running") cold = true; };
    node = n; sendSound(); scope(an);
    await running;
}
/* back from being off: whatever was still ringing is emptied, unheard, and the sound let in once the audio runs steadily */
function fade(to, s) { const g = master.gain, t = ctx.currentTime; g.cancelScheduledValues(t); g.setValueAtTime(g.value, t); g.linearRampToValueAtTime(to, t + s); }
async function wake() {
    cold = false; master.gain.cancelScheduledValues(0); master.gain.value = 0;
    if (!playing || !daw) node.port.postMessage({ kill: 1 });
    const from = ctx.currentTime, gaveUp = performance.now() + 1000;
    while (ctx.currentTime < from + 0.06 && performance.now() < gaveUp) await new Promise((ok) => setTimeout(ok, 10));
    fade(1, 0.008);
}
/* left: playing, it plays on in the background; stopped, the audio goes off. The page gone: always off */
let leaving = 0;
function rest() {
    if (!node || ctx.state !== "running") return;
    fade(0, 0.05); cold = true; clearTimeout(leaving);
    leaving = setTimeout(() => { if (cold) ctx?.suspend(); }, 120);
}
document.addEventListener("visibilitychange", () => { if (document.hidden && !playing && !daw) rest(); });
addEventListener("pagehide", () => { if (!node) return; if (daw) setSync(false); else if (playing) { showPlaying(false); sendTransport(); } rest(); });
async function ready() {
    clearTimeout(leaving);
    try { if (!starting) { say("Starting…"); starting = boot(); starting.then(() => say(""), () => {}); } await starting; if (ctx.state !== "running") await ctx.resume(); if (cold) await wake(); return true; }
    catch (e) { starting = null; ctx?.close(); ctx = node = master = null; cold = true; say("Couldn't start: " + e.message + "."); return false; }
}
async function setPlaying(on) {
    if (daw) { say("Your DAW starts and stops it. Press Sync to DAW again to let go."); return; }
    playing = on;
    playButtons();
    if (on && !(await ready())) { playing = false; playButtons(); return; }
    if (playing) node.port.postMessage({ set: [["df_start", "0"]] });
    flush(); sendTransport();
    if (!playing) showStep(-1);
}
/* a step struck: playing, the sequence jumps there; stopped, just heard */
async function strike(s) {
    if (!(await ready())) return;
    flush();
    if (playing) { node.port.postMessage({ set: [["df_jump", String(s)]] }); return; }
    const v = "df_v" + (s + 1), m = "df_m" + (s + 1);             /* (a rest or a muted step is heard too, and stays one) */
    node.port.postMessage({ set: [[m, "0"], ["df_strike", s + " " + (snd.vel[s] || 0.8)], [v, String(snd.vel[s])], [m, String(snd.mute[s])]] });
}

/* ---- a DAW's MIDI clock: it starts, stops and sets the tempo ---- */
let daw = null;                                     /* { clock, port: the input the clock comes from, midi } */
function playButtons() { for (const b of document.querySelectorAll(".play")) { b.textContent = playing ? "Stop" : "Play"; b.setAttribute("aria-pressed", playing); } }
function showPlaying(on) { playing = on; playButtons(); if (!on) showStep(-1); }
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
        say(midi.inputs.size ? "Waiting for your DAW's clock. Not set up yet? " + (paged() ? "The menu shows how." : "See the foot of the page.") : "No MIDI ports found. The " + (paged() ? "menu" : "foot of the page") + " shows how to turn one on.");
    } else {
        for (const i of daw.midi.inputs.values()) i.onmidimessage = null;
        daw.midi.onstatechange = null; daw = null; showPlaying(false); setBpm(bpm); say("");
    }
    $("sync").setAttribute("aria-pressed", on); for (const id of ["play", "bpm"]) $(id).disabled = on; dial.classList.toggle("idle", on);
}

/* ---- knobs, bars and switches ---- */
/* snap: what Shift does to a pitch (note to note); without one, Shift is fine */
/* (grab: the part a finger takes hold of where the page scrolls: style.css; on a phone's pages, all of it) */
function dragged(x, { get, set, reset, name, text, travel, snap, arrow, grab = x }) {
    x.tabIndex = 0; x.setAttribute("role", "slider"); x.setAttribute("aria-label", name); x.setAttribute("aria-orientation", "vertical");
    x.setAttribute("aria-valuemin", 0); x.setAttribute("aria-valuemax", 100);
    let y = 0, v = 0, held = false, tapped = -1e9, moved = 0;
    const put = (n) => { set(n); showNow(name, text()); };
    x.addEventListener("pointerdown", (e) => {
        const finger = e.pointerType === "touch"; if (held || (finger && !paged() && !grab.contains(e.target))) return;
        x.setPointerCapture(e.pointerId); y = e.clientY; held = true; moved = 0;
        if (finger && e.timeStamp - tapped < 350) { tapped = -1e9; put(reset()); } else tapped = e.timeStamp;      /* (a double tap: not every phone says so itself) */
        v = get(); showNow(name, text());
    });
    x.addEventListener("pointermove", (e) => {
        if (!held || !x.hasPointerCapture(e.pointerId)) return;
        const px = y - e.clientY, d = px / ((paged() && x.clientHeight > 120 ? x.clientHeight : travel) * (!e.shiftKey ? 1 : snap ? 4 : 8)); y = e.clientY; if (!d) return;
        moved += Math.abs(px); if (moved > 8) tapped = -1e9;
        v = clamp(v + d); put(e.shiftKey && snap ? snap(v) : v);
    });
    for (const t of ["pointerup", "pointercancel", "lostpointercapture"]) x.addEventListener(t, () => { if (held) doneNow(); held = false; });
    x.addEventListener("touchmove", (e) => { if (held && e.cancelable) e.preventDefault(); }, { passive: false });   /* (held: the page stays put, whatever the browser makes of touch-action) */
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
function change(key, v) {
    if (key === "dwest" && v === 1 && snd.p.dwest !== 1) for (const [k, x] of Object.entries(WEST_START)) { snd.p[k] = x; send(...wire(k, x)); }   /* (to West: its Init, as the Move) */
    if (key === "dwest" && v !== snd.p.dwest) { const to = destsOf({ dwest: v }); snd.cables.forEach((d, s) => { if (d >= 0 && !to.includes(d)) { snd.cables[s] = -1; send("df_c" + s, "-1"); } }); }   /* (a socket the other voice hasn't: its cable out) */
    snd.p[key] = v; send(...wire(key, v)); edited(); redraw();
}
/* (a control names its VCO where the section doesn't) */
const shownName = (name, group) => (/^VCO/.test(group) ? group + " " + name.toLowerCase() : name);
function knob(parent, key, group, west) {
    const [name0, kind] = PARAMS[key], name = (west && WEST_NAMES[key]) || name0, x = el("div", "knob" + (/^vco[12]_freq$/.test(key) ? " notes" : ""), parent);
    el("div", "name", x, shownName(name, group));
    x.insertAdjacentHTML("beforeend", `<svg viewBox="0 0 56 50" aria-hidden="true"><path d="${arc(0, 1)}" fill="none" stroke="#3b4042" stroke-width="5" stroke-linecap="round"/><path class="g" fill="none" stroke="var(--c)" stroke-width="10" stroke-linecap="round"/><path class="v" fill="none" stroke="var(--c)" stroke-width="5" stroke-linecap="round"/><circle cx="28" cy="31" r="21" fill="url(#shade)"/><circle cx="28" cy="28" r="17" fill="url(#rim)"/><circle cx="28" cy="28" r="15" fill="url(#cap)"/><path class="p" stroke="#fff" stroke-width="3" stroke-linecap="round"/></svg>`);
    const val = el("div", "val", x), v = x.querySelector(".v"), glow = x.querySelector(".g"), p = x.querySelector(".p"), text = () => valueText(key, snd.p[key], snd.p);
    const aria = dragged(x, { grab: x.querySelector("svg"), name: group + " " + name, text, travel: 220, snap: /^vco[12]_freq$/.test(key) ? snapVco : undefined, arrow: key === "tempo" ? tempoStep : undefined, get: () => snd.p[key], set: (n) => change(key, n), reset: () => resetValue(key) });
    draws.push(() => {
        const f = snd.p[key], from = kind === "bip" ? 0.5 : 0, off = isOff(key, f);
        const lit = off || f === from ? "" : arc(Math.min(from, f), Math.max(from, f)); v.setAttribute("d", lit); glow.setAttribute("d", lit);
        p.setAttribute("d", `M ${point(f, 7)} L ${point(f, 14)}`);
        val.textContent = text(); x.classList.toggle("off", off); x.classList.toggle("idle", isIdle(key, snd.p)); aria();
    });
}
function choice(parent, key, group, west) {
    const [name0, , , opts] = PARAMS[key], name = (west && WEST_NAMES[key]) || name0, x = el("div", "switch", parent);
    el("div", "name", x, shownName(name, group));
    const b = el("button", "", x);
    b.onclick = (e) => { change(key, (snd.p[key] + (e.shiftKey ? opts.length - 1 : 1)) % opts.length); showNow(group + " " + name, opts[snd.p[key]]); doneNow(); };
    draws.push(() => { b.textContent = opts[snd.p[key]]; b.setAttribute("aria-label", `${group} ${name}: ${opts[snd.p[key]]}`); x.classList.toggle("idle", isIdle(key, snd.p)); });
}

/* ---- the steps: the pads, then a row for pitch and a row for velocity ---- */
const pads = [];
/* the playhead: one lit column over the pad, its pitch and its velocity */
let stepAt = -1;
function placeHead() {
    const head = $("playhead"), at = pads[stepAt]; head.hidden = !playing || !at;
    if (!head.hidden) { head.style.width = at.offsetWidth + 10 + "px"; head.style.transform = `translateX(${at.offsetLeft - 5}px)`; }
}
function showStep(s) {
    pads.forEach((x, i) => x.classList.toggle("now", playing && i === s));
    stepAt = s; placeHead();
    if (playing && s >= 0) pads[s].style.setProperty("--hit", snd.mute[s] ? 0 : snd.vel[s]);       /* (as bright as it is loud) */
}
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
        /* struck as it's touched; but a finger can only start the audio by letting go, so then at the click (the keyboard's too) */
        let struck = false;
        pad.addEventListener("pointerdown", (e) => { struck = e.button === 0 && (e.pointerType !== "touch" || ctx?.state === "running"); if (struck) strike(s); });
        pad.addEventListener("pointercancel", () => { struck = false; });
        pad.addEventListener("click", () => { if (!struck) strike(s); struck = false; });
    }
    row("pitch", "Pitch", "pitch", "df_p", 0.5, (v) => stepText(v, snd.p), (v, dir) => snapStep(v, snd.p, dir));
    row("vel", "Velocity", "plain", "df_v", 0.8, (v) => (v <= 0.001 ? "rest" : String(Math.round(v * 100))));
    for (let s = 0; s < 8; s++) {
        const mute = el("button", "mute", $("steps"), "Mute"); mute.setAttribute("aria-label", `Mute step ${s + 1}`); mute.title = "Takes this step out of the loop";
        mute.onclick = () => { snd.mute[s] ^= 1; send("df_m" + (s + 1), String(snd.mute[s])); edited(); redraw(); };
        draws.push(() => mute.setAttribute("aria-pressed", !!snd.mute[s]));
    }
}

/* ---- the patch bay ---- */
const srcEls = [], dstEls = [];
let held = -1, dragTo = null, target = -1;
const HINT = $("bayhint").textContent;
function aim(d) { target = d; dstEls.forEach((x, i) => x.classList.toggle("aim", i === d)); }
/* the socket a cable let go here goes into: the closest within reach, or -1 */
function nearest(s, x, y) {
    let best = -1, reach = 44;
    dstEls.forEach((j, d) => { const r = j.querySelector("b").getBoundingClientRect(), m = Math.hypot(r.x + r.width / 2 - x, r.y + r.height / 2 - y); if (!j.hidden && m < reach && canPatch(s, d)) { best = d; reach = m; } });
    return best;
}
function plug(s, d) {
    const before = snd.cables; snd.cables = patch(before, s, d);
    snd.cables.forEach((x, i) => { if (x !== before[i]) send("df_c" + i, String(x)); });
    hold(-1); edited(); redraw();
}
function hold(s) {
    held = s; dragTo = null; aim(-1);
    $("bayhint").textContent = s < 0 ? HINT : `${SOURCES[s]}: now choose where it goes. ${paged() ? "Tap it again" : "Esc"} to cancel.`;
    srcEls.forEach((x, i) => { x.classList.toggle("held", i === s); x.setAttribute("aria-pressed", i === s); });
    dstEls.forEach((x, d) => { x.classList.toggle("can", s >= 0 && canPatch(s, d)); x.classList.toggle("no", s >= 0 && !canPatch(s, d)); });
    drawCables();
}
function drawCables() {
    const svg = $("cables"), box = svg.getBoundingClientRect(); svg.replaceChildren();
    const at = (x) => { const r = x.querySelector("b").getBoundingClientRect(); return [r.x + r.width / 2 - box.x, r.y + r.height / 2 - box.y]; };
    const draw = ([x0, y0], [x1, y1], c) => {
        const sag = 14 + Math.abs(y1 - y0) * 0.06, out = 34 + Math.abs(y1 - y0) * 0.12, p = document.createElementNS("http://www.w3.org/2000/svg", "path");
        p.setAttribute("d", `M ${x0} ${y0} C ${x0 + out} ${y0 + sag}, ${x1 - out} ${y1 + sag}, ${x1} ${y1}`); p.setAttribute("stroke", c);
        for (const cls of ["under", "shine"]) { const q = p.cloneNode(); q.removeAttribute("stroke"); q.setAttribute("class", cls); cls === "under" ? svg.append(q, p) : svg.append(q); }
    };
    snd.cables.forEach((d, s) => { if (d >= 0) draw(at(srcEls[s]), at(dstEls[d]), SOURCE_COLOURS[s]); });
    if (held >= 0 && dragTo) draw(at(srcEls[held]), target >= 0 ? at(dstEls[target]) : [dragTo[0] - box.x, dragTo[1] - box.y], SOURCE_COLOURS[held]);
}
function buildBay() {
    SOURCES.forEach((name, s) => {
        const x = el("button", "jack", $("sources")); el("b", "", x); const label = el("span", "", x, name); x.style.setProperty("--c", SOURCE_COLOURS[s]); srcEls.push(x);
        draws.push(() => { label.textContent = (isWest(snd.p) && WEST_SOURCE_NAMES[s]) || name; });
        /* a drag: the cable follows, and jumps to the nearest socket it can go in; let go anywhere else, it's gone */
        let from = null, was = false, moved = false; let finger = false, ring = true;
        const end = (plugIt) => {
            if (!from) return;
            const d = target; from = null;
            if (plugIt && moved && d >= 0) plug(s, d); else if (moved || !plugIt || was) hold(-1);
        };
        x.addEventListener("pointerdown", (e) => { if (e.button) return; finger = e.pointerType === "touch"; ring = !finger || e.target.tagName === "B"; x.setPointerCapture(e.pointerId); from = [e.clientX, e.clientY]; was = held === s; moved = false; hold(s); });
        x.addEventListener("pointermove", (e) => {
            if (!from) return;
            if (!e.buttons) { end(false); return; }                  /* (let go where the page couldn't see it) */
            if (!ring) return;                                       /* (a finger on the name: a tap, or the page scrolls) */
            if (!moved && Math.hypot(e.clientX - from[0], e.clientY - from[1]) <= 8) return;
            moved = true; dragTo = [e.clientX, e.clientY]; aim(nearest(s, e.clientX, e.clientY)); drawCables();
        });
        x.addEventListener("pointerup", () => end(true));
        x.addEventListener("touchmove", (e) => { if (from && ring && e.cancelable) e.preventDefault(); }, { passive: false });
        for (const t of ["pointercancel", "lostpointercapture"]) x.addEventListener(t, () => end(false));
        x.addEventListener("contextmenu", (e) => { if (finger) e.preventDefault(); else end(false); });   /* (a finger held still: not a menu) */
        x.addEventListener("click", (e) => { if (e.detail === 0) hold(held === s ? -1 : s); });
        draws.push(() => { const d = snd.cables[s]; x.setAttribute("aria-label", `Source ${name}` + (d >= 0 ? `, into ${DESTS[d]}` : "")); });
    });
    DESTS.forEach((name, d) => {
        const x = el("button", "jack", $("dests")); el("b", "", x); const label = el("span", "", x, name); dstEls.push(x);
        draws.push(() => { const list = destsOf(snd.p), at = list.indexOf(d); x.hidden = at < 0; x.style.order = String(at); label.textContent = (isWest(snd.p) && WEST_DEST_NAMES[d]) || name; });
        x.onclick = () => { const s = snd.cables.indexOf(d); if (held >= 0) { if (canPatch(held, d)) plug(held, d); } else if (s >= 0) plug(s, -1); };
        draws.push(() => { const s = snd.cables.indexOf(d); x.style.setProperty("--c", s >= 0 ? SOURCE_COLOURS[s] : "#8b9391"); x.setAttribute("aria-label", `Destination ${name}` + (s >= 0 ? `, from ${SOURCES[s]}` : "")); });
    });
    addEventListener("blur", () => { if (dragTo) hold(-1); });
    document.addEventListener("pointerdown", (e) => { if (held >= 0 && !e.target.closest?.(".jack")) hold(-1); });
    draws.push(drawCables);
    new ResizeObserver(drawCables).observe($("bay"));
}

/* ---- the picture of what's heard: the wave, and a light behind the panel that swells with its low end ---- */
const still = matchMedia("(prefers-reduced-motion: reduce)");
function scope(an) {
    const c = $("scope"), g = c.getContext("2d"), glow = $("glow"), buf = new Float32Array(an.fftSize);
    const span = 2600, k = 1 - Math.exp(-2 * Math.PI * 110 / an.context.sampleRate), dpr = window.devicePixelRatio || 1;
    const fit = () => { c.width = Math.round(c.clientWidth * dpr); c.height = Math.round(c.clientHeight * dpr); };
    new ResizeObserver(fit).observe(c); fit();
    let low = 0;
    (function frame() {
        if (an.context.state === "closed") return;
        an.getFloatTimeDomainData(buf);
        let lp = 0, e = 0; for (let i = buf.length / 2; i < buf.length; i++) { lp += (buf[i] - lp) * k; e += lp * lp; }
        const now = Math.min(1, 3 * Math.sqrt(2 * e / buf.length)); low += (now - low) * (now > low ? 0.6 : 0.09);   /* (up at once, down slowly) */
        if (!still.matches) { glow.style.opacity = 0.25 + 0.75 * low; glow.style.transform = `scale(${1 + 0.035 * low})`; }
        let at = 0; for (let i = 1; i < buf.length - span; i++) if (buf[i - 1] < 0 && buf[i] >= 0) { at = i; break; }
        const W = c.width, H = c.height, mid = Math.round(H / 2) + 0.5;
        g.clearRect(0, 0, W, H); g.lineWidth = 1; g.strokeStyle = "#22282a"; g.beginPath();      /* (a scope's faint graticule) */
        for (let i = 1; i < 16; i++) { const x = Math.round(W * i / 16) + 0.5; g.moveTo(x, 0); g.lineTo(x, H); }
        g.moveTo(0, mid); g.lineTo(W, mid); g.stroke();
        g.strokeStyle = "#c3cbc8"; g.lineWidth = 1.25 * dpr; g.lineJoin = "round"; g.beginPath();
        for (let x = 0; x <= W; x++) g.lineTo(x, H / 2 * (1 - 0.9 * buf[at + Math.floor(x / W * (span - 1))]));
        g.stroke();
        requestAnimationFrame(frame);
    })();
}

/* ---- where the sound goes: the browser names the outputs only once it has been allowed the microphone ---- */
let outId = "";
async function setOut(id) {
    try { if (ctx) await ctx.setSinkId(id); outId = id; return true; }
    catch { $("out").value = outId; say("That output couldn't be opened, so the sound stays where it was."); return false; }
}
async function listOuts() {
    const list = (await navigator.mediaDevices.enumerateDevices()).filter((d) => d.kind === "audiooutput" && d.label && !["default", "communications"].includes(d.deviceId));
    const sel = $("out"); sel.querySelectorAll("[data-device]").forEach((o) => o.remove());
    for (const d of list) { const o = el("option", "", null, d.label); o.value = d.deviceId; o.dataset.device = 1; sel.lastElementChild.before(o); }
    sel.lastElementChild.hidden = list.length > 0;
    if (outId && !list.some((d) => d.deviceId === outId)) { if (await setOut("")) say("That output went away, so the sound is back on the default one."); }
    sel.value = outId;
    return list.length;
}
async function findOuts() {
    say("Allow the microphone to see your outputs. Nothing is recorded.");
    try { (await navigator.mediaDevices.getUserMedia({ audio: true })).getTracks().forEach((t) => t.stop()); }
    catch { $("out").value = outId; say("Without that permission the browser won't list your outputs."); return; }
    say(await listOuts() ? "Now pick an output from the list." : "The browser found no other outputs.");
}
if (window.AudioContext?.prototype.setSinkId && navigator.mediaDevices?.enumerateDevices) {
    $("outfield").hidden = false;
    $("out").onchange = async (e) => { const id = e.target.value; if (id === "?") { e.target.value = outId; await findOuts(); } else if (await setOut(id)) say(""); };
    navigator.mediaDevices.addEventListener("devicechange", () => { if ($("out").querySelector("[data-device]")) listOuts(); });
    listOuts();                                    /* (allowed on an earlier visit: the list is there already) */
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

const spots = (g, cols, items, group, west) => {
    const c = el("div", "spots" + (cols === 1 ? " stack" : ""), g); c.style.setProperty("--n", cols);
    for (const x of items) {
        if (x === "kill") { const b = el("button", "", c, "Kill"); b.id = "kill"; b.title = "Silence everything now"; continue; }
        if (!x) { el("span", "", c); continue; }
        const [key, who, hue] = x; (isSwitch(key) ? choice : knob)(c, key, who || group, west);
        if (hue) c.lastElementChild.style.setProperty("--c", `var(--${hue})`);
    }
    return c;
};
FACE.forEach(([title, colour, cols, items], i) => {
    const g = el("section", "part", $("face")); g.style.setProperty("--c", `var(--${colour})`); g.style.setProperty("--n", cols);
    const h = el("h2", "", g), name = el("span", "", h, title);
    if (title === "Oscillators") el("small", "", h, "Shift + pitch moves by notes");
    const classic = spots(g, cols, items, title), w = WEST_FACE[i];
    const west = w && spots(g, w[1], w[2], w[0], true);
    draws.push(() => {
        const on = isWest(snd.p); name.textContent = on && w ? w[0] : title;
        if (title === "Filter") document.querySelectorAll("#tabs button")[2].textContent = on ? "Gate" : "Filter";
        if (west) { classic.hidden = on; west.hidden = !on; }
        else if (title === "Mixer") g.hidden = on;   /* (West: VCO 1's level and the noise are with the oscillators) */
    });
});
for (const [name, colour, keys] of GROUPS) {
    const g = el("section", "group", $("panel")); g.style.setProperty("--c", `var(--${colour})`); el("h2", "", g, name);
    const c = el("div", "controls", g);
    for (const key of keys) (isSwitch(key) ? choice : knob)(c, key, name);
}
/* the voice, at the top: Classic or West. A phone: one Mode button, in the voice's colour, its choice under it */
const modeOpen = (on) => { $("voicefield").classList.toggle("open", on); $("mode").setAttribute("aria-expanded", on); };
$("mode").onclick = (e) => { e.stopPropagation(); modeOpen(!$("voicefield").classList.contains("open")); };
addEventListener("pointerdown", (e) => { if (!e.target.closest("#voicefield")) modeOpen(false); });
draws.push(() => { $("mode").dataset.west = isWest(snd.p) ? 1 : 0; $("mode").setAttribute("aria-label", "Mode: " + (isWest(snd.p) ? "West" : "Classic")); });
for (const b of document.querySelectorAll("#voice button")) {
    b.title = b.dataset.v === "1" ? "West: a folded oscillator struck through a low-pass gate" : "Classic: the DFAM's voice";
    b.onclick = () => { modeOpen(false); change("dwest", +b.dataset.v); showNow("Voice", PARAMS.dwest[3][snd.p.dwest]); doneNow(); };
    draws.push(() => b.setAttribute("aria-pressed", String(+b.dataset.v === (isWest(snd.p) ? 1 : 0))));
}
buildSteps(); buildBay();
new ResizeObserver(placeHead).observe($("steps"));
PRESETS.forEach((n, i) => { el("option", "", $("preset"), n).value = i; }); $("preset").value = OPENING;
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
/* a phone: the number is in the knob; a tap there (no drag) types a tempo */
{ let from = null; dial.addEventListener("pointerdown", (e) => { from = [e.clientX, e.clientY]; });
  dial.addEventListener("pointerup", (e) => { if (paged() && from && Math.hypot(e.clientX - from[0], e.clientY - from[1]) < 6 && !$("bpm").disabled) $("bpm").focus(); from = null; }); }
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
    if (e.metaKey || e.ctrlKey || e.altKey || e.target.tagName === "INPUT") return;
    /* Space plays and stops whatever was clicked last, a menu or a button too (Enter presses those) */
    if (e.code === "Space") { e.preventDefault(); if (!e.repeat) setPlaying(!playing); return; }
    if (e.repeat) return;
    else if (e.key === "Escape") hold(-1);
    else if (/^[1-8]$/.test(e.key)) { e.preventDefault(); strike(+e.key - 1); }
});
addEventListener("keyup", (e) => { if (e.code === "Space" && e.target.tagName === "BUTTON") e.preventDefault(); });
addEventListener("hashchange", fromLink);
showBpm();
startPhone();
if (!fromLink()) redraw();
countVisit();
