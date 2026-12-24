/* Dromo's controls, values, presets and share links: no page and no audio in here, so it can be tested.
 * A sound is { p: { key: value }, pitch[8], vel[8], mute[8], cables[10] }. Knobs are 0..1 (two-way ones 0.5 in
 * the middle), switches an index. cables[source] = destination, or -1. */

const clamp = (x, a = 0, b = 1) => Math.max(a, Math.min(b, x));
const fix = (v, d) => (Math.round(v * 10 ** d) / 10 ** d).toFixed(d);
const pick = (list, x) => list[clamp(Math.floor(x * list.length), 0, list.length - 1)];
const NOTES = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"];

const hz = (h) => (h >= 1000 ? fix(h / 1000, 1) + " kHz" : h < 10 ? fix(h, 1) + " Hz" : Math.round(h) + " Hz");
const secs = (s) => (s < 1 ? Math.round(s * 1000) + " ms" : fix(s, 1) + " s");
const amount = (v) => fix(v * 10, 1);
const pct = (v) => Math.round(v * 100) + "%";
const twoWay = (v) => { const x = (v - 0.5) * 10; return Math.abs(x) < 0.05 ? "0" : (x > 0 ? "+" : "") + fix(x, 1); };
/* a frequency's note, when it is on one (within 5 cents) */
export function noteOf(h) {
    const m = 69 + 12 * Math.log2(h / 440), n = Math.round(m);
    return Math.abs(m - n) <= 0.05 ? NOTES[((n % 12) + 12) % 12] + (Math.floor(n / 12) - 1) : null;
}
const VCO_LOW = 2.133, VCO_OCTAVES = 10;            /* log2 Hz at the bottom, and the knob's reach */
export const vcoHz = (v) => 2 ** (VCO_LOW + VCO_OCTAVES * v);
const decay = (v) => 0.0243 * 2 ** (9.9658 * v);    /* seconds to silence */
const rangeOctaves = (v) => 1 + 9 * v;
const freeBpm = (v) => 0.7 * 2 ** (9.9658 * v) * 15; /* the free clock, a step being a 16th */
/* the free tempo's knob, some BPM on */
export const tempoStep = (v, by) => clamp(Math.log2(Math.max(1, Math.round(freeBpm(v)) + by) / 15 / 0.7) / 9.9658);
const lfoHz = (v) => 0.05 * 2 ** (9.3014 * v + (v > 0.72 ? 63.6 * (v - 0.72) ** 2 : 0));
const LFO_DIVS = ["4 bars", "2 bars", "1 bar", "1/2", "1/4", "1/4T", "1/8", "1/8T", "1/16", "1/16T", "1/32"];
const DLY_DIVS = ["1/32", "1/16T", "1/16", "1/8T", "1/16D", "1/8", "1/4T", "1/8D", "1/4", "1/2T", "1/4D", "1/2", "1/1T", "1/2D", "1 bar"];
const DLY_RATIOS = ["1/2", "2/3", "3/4", "Even", "4/3", "3/2", "2x"];

/* key: [name, kind, default, text or options, group colour]; a two-way knob's kind is "bip", a switch's "enum" */
export const PARAMS = {
    vco1_freq: ["Pitch", "dial", 0.5487, (v) => noteOf(vcoHz(v)) || hz(vcoHz(v))],
    vco1_eg: ["Env", "bip", 0.68, twoWay],
    vco1_wave: ["Wave", "enum", 0, ["Triangle", "Square"]],
    vco1_lvl: ["Level", "dial", 0.8, amount],
    vco2_freq: ["Pitch", "dial", 0.6367, (v) => noteOf(vcoHz(v)) || hz(vcoHz(v))],
    vco2_eg: ["Env", "bip", 0.5, twoWay],
    vco2_wave: ["Wave", "enum", 1, ["Triangle", "Square"]],
    vco2_lvl: ["Level", "dial", 0, amount],
    vco_decay: ["Pitch decay", "dial", 0.35, (v) => secs(Math.hypot(decay(v), 0.045))],
    fm: ["FM 1 to 2", "dial", 0, amount],
    sync: ["Hard sync", "enum", 0, ["Off", "On"]],
    noise: ["Noise", "dial", 0, amount],
    seq_pmod: ["Pitch mods", "enum", 1, ["Neither", "Both", "VCO 2"]],
    range: ["Step range", "dial", 1, (v) => fix(rangeOctaves(v), 1) + " oct"],
    cutoff: ["Cutoff", "dial", 0.575, (v) => hz(23.78 * 2 ** (10 * v))],
    res: ["Resonance", "dial", 0, amount],
    vcf_eg: ["Env", "bip", 0.7, twoWay],
    vcf_decay: ["Decay", "dial", 0.35, (v) => secs(decay(v))],
    vcf_mod: ["Noise mod", "dial", 0, amount],
    vcf_mode: ["Type", "enum", 0, ["Low-pass", "High-pass"]],
    vca_decay: ["Decay", "dial", 0.4, (v) => secs(decay(v))],
    vca_attack: ["Attack", "enum", 0, ["Fast", "Slow"]],
    drive: ["Drive", "dial", 0, (v) => Math.round(v * 100) + "%"],
    volume: ["Volume", "dial", 0.95, amount],
    clock: ["Clock", "enum", 0, ["Sync", "Free", "Locked"]],
    div: ["Step length", "enum", 2, ["1/4", "1/8", "1/16", "1/32", "1/8T", "1/16T", "1/32T"]],
    tempo: ["Free tempo", "dial", 0.5, (v) => fix(freeBpm(v), freeBpm(v) < 100 ? 1 : 0)],
    swing: ["Free swing", "dial", 0, (v) => (v <= 0.001 ? "Off" : Math.round(50 + 25 * v) + "%")],
    loop: ["Loop length", "enum", 1, ["1 beat", "2 beats", "1 bar", "2 bars"]],
    lfo_wave: ["Wave", "enum", 0, ["Triangle", "Saw", "Square", "Random"]],
    lfo_rate: ["Rate", "dial", 0.5, (v, p) => (p.lfo_sync ? pick(LFO_DIVS, v) : lfoHz(v) < 10 ? fix(lfoHz(v), 2) + " Hz" : hz(lfoHz(v)))],
    lfo_sync: ["Follows", "enum", 0, ["Time", "Tempo"]],
    lfo_amt: ["Amount", "dial", 0.5, amount],
    dly_time: ["Time", "dial", 0.5, (v, p) => (p.dly_sync ? pick(DLY_DIVS, v) : Math.round(35 * (2000 / 35) ** v) + " ms")],
    dly_fdbk: ["Feedback", "dial", 0.35, amount],
    dly_tone: ["Tone", "bip", 0.5, twoWay],
    dly_space: ["Left : right", "bip", 0.5, (v, p) => (p.dly_sync ? DLY_RATIOS[Math.round(v * 6)] : Math.abs(v - 0.5) <= 0.005 ? "Even" : (2 ** ((v - 0.5) * 2)).toFixed(2) + "x")],
    dly_mix: ["Mix", "dial", 0, amount],
    dly_sync: ["Follows", "enum", 1, ["Time", "Tempo"]],
    dly_ping: ["Ping-pong", "enum", 1, ["Off", "On"]],
    dly_mode: ["Mix is", "enum", 1, ["Blend", "Send"]],
    dly_type: ["Type", "enum", 1, ["Clean", "Dub"]],
    spr_mix: ["Spring", "dial", 0, amount],
    spr_type: ["Size", "enum", 0, ["Big", "Small"]],
    /* the West voice's own (added after the rest: KEYS' order is the share links') */
    dwest: ["Voice", "enum", 0, ["Classic", "West"]],
    timbre: ["Wavefold", "dial", 0.15, pct],
    wavemix: ["Fold blend", "dial", 0, pct],
    waveshape: ["Wave", "enum", 0, ["Triangle", "Square", "Pulse"]],
    w_cfine: ["Fine", "bip", 0.5, (v) => { const c = Math.round((v - 0.5) * 200); return (c > 0 ? "+" : "") + c + " ct"; }],
    fmam: ["Mod type", "enum", 0, ["FM", "AM"]],
    modwave: ["Mod wave", "enum", 0, ["Triangle", "Square", "Saw"]],
    lpg: ["Gate mode", "enum", 1, ["Low-pass", "Combo", "VCA"]],
    vactrol: ["Vactrol", "enum", 0, ["Fast", "Medium", "Slow", "Long"]],
    dw_body: ["Body", "dial", 0, pct],
    dw_absb: ["Damping", "dial", 0.4, pct],
    /* (share links version 3) */
    dw_meg: ["Mod env", "bip", 0.5, (v) => { const x = Math.round((v - 0.5) * 200); return (x > 0 ? "+" : "") + x + "%"; }],
    dw_lcv: ["Gate CV amount", "bip", 0.7, (v) => { const x = Math.round((v - 0.5) * 200); return (x > 0 ? "+" : "") + x + "%"; }],   /* (version 4) */
};
/* the West voice: what the shared knobs are called there, and how a few read */
export const WEST_NAMES = { vco1_freq: "Pitch", vco1_eg: "Pitch env", vco_decay: "Pitch decay", vco1_lvl: "Level", vco2_eg: "Fold env", vcf_decay: "Fold + mod decay",
    fm: "Mod level", vco2_freq: "Mod pitch", noise: "Noise", cutoff: "Gate at rest", vcf_mod: "Noise into gate", vca_decay: "Decay", vca_attack: "Attack" };
const WEST_TEXT = { cutoff: pct };
/* to West: its Init, as the Move's */
export const WEST_START = {cutoff: 0, res: 0, dw_body: 0, dw_absb: 0.4, dw_meg: 0.616, w_cfine: 0.5, vca_decay: 0.286, lpg: 1, vactrol: 1, timbre: 0.112, vco2_eg: 0.54, wavemix: 0, waveshape: 0, fmam: 0, vco1_lvl: 0.804, vco2_lvl: 0, noise: 0, drive: 0, sync: 0, seq_pmod: 1, vco1_eg: 0.5, vco_decay: 0.312, vcf_decay: 0.212, vcf_mod: 0, vca_attack: 0, vco1_freq: 0.4898, vco2_freq: 0.5903, range: 0.5556};
export const isWest = (p) => p.dwest === 1;
export const KEYS = Object.keys(PARAMS);
export const isSwitch = (key) => PARAMS[key][1] === "enum";
const isFx = (key) => /^(dly|spr)_/.test(key);
export function valueText(key, v, p) {
    const t = (p && isWest(p) && WEST_TEXT[key]) || PARAMS[key][3];
    return Array.isArray(t) ? t[clamp(Math.round(v), 0, t.length - 1)] : t(v, p);
}
/* where a double-click puts a knob: a two-way one at zero, the rest as they start */
export const resetValue = (key) => (PARAMS[key][1] === "bip" ? 0.5 : PARAMS[key][2]);
/* nothing comes through: a level at 0, an envelope amount in the middle */
export function isOff(key, v) {
    if (key === "dw_meg" || key === "dw_lcv") return Math.abs(v - 0.5) < 0.005;
    if (["fm", "noise", "vco1_lvl", "vco2_lvl", "vcf_mod", "res", "volume", "dw_body", "timbre", "wavemix", "lfo_amt", "drive", "dly_mix", "dly_fdbk", "spr_mix", "swing"].includes(key)) return v <= 0.001;
    return /_eg$/.test(key) && Math.abs(v - 0.5) < 0.005;
}
/* controls the chosen clock doesn't use */
export function isIdle(key, p) { return (key === "div" && p.clock !== 0) || ((key === "tempo" || key === "swing") && p.clock !== 1) || (key === "loop" && p.clock !== 2); }
/* a step's pitch: the frequency it gives, or semitones when the steps tune neither VCO */
export function stepText(x, p) {
    const oct = (x - 0.5) * rangeOctaves(p.range);
    if (p.seq_pmod === 0) return (oct >= 0 ? "+" : "") + fix(oct * 12, 0);
    const h = vcoHz(p.seq_pmod === 2 ? p.vco2_freq : p.vco1_freq) * 2 ** oct;
    return noteOf(h) || (h >= 1000 ? fix(h / 1000, 1) + "k" : String(Math.round(h)));
}

/* ---- on a note: a VCO's knob, or a step's. dir 0 the nearest, 1 / -1 the next one that way ---- */
function onNote(semis, dir, lo, hi) {
    const n = dir > 0 ? Math.floor(semis + 0.01) + 1 : dir < 0 ? Math.ceil(semis - 0.01) - 1 : Math.round(semis);
    return clamp(n, Math.ceil(lo - 1e-6), Math.floor(hi + 1e-6));
}
const A4 = Math.log2(440);
export function snapVco(v, dir = 0) {
    const at = (x) => (VCO_LOW + VCO_OCTAVES * x - A4) * 12;
    return (onNote(at(v), dir, at(0), at(1)) / 12 + A4 - VCO_LOW) / VCO_OCTAVES;
}
export function snapStep(x, p, dir = 0) {              /* (the steps tuning neither VCO: whole semitones) */
    const base = p.seq_pmod === 0 ? 0 : VCO_LOW + VCO_OCTAVES * (p.seq_pmod === 2 ? p.vco2_freq : p.vco1_freq) - A4, oct = rangeOctaves(p.range);
    const at = (y) => (base + (y - 0.5) * oct) * 12;
    return (onNote(at(x), dir, at(0), at(1)) / 12 - base) / oct + 0.5;
}

/* ---- the patch bay: in the engine's order ---- */
export const SOURCES = ["Amp out", "Amp env", "Filter env", "Pitch env", "VCO 1", "VCO 2", "Trigger", "Velocity", "Step pitch", "LFO"];
export const DESTS = ["Trigger", "Amp level", "Velocity", "Amp decay", "Audio in", "Filter decay", "Noise level", "Pitch decay",
    "Filter mod", "VCO 1 pitch", "FM amount", "VCO 2 pitch", "Tempo", "Run / stop", "Next step", "Drive", "Delay send", "Wavefold", "Mod env", "Body", "Gate at rest"];   /* (17-20: the West voice's) */
/* each voice's sockets, in the order they show: Classic's 0-16; West's as the Move's step buttons, each named after its knob */
export const CLASSIC_DESTS = Array.from({ length: 17 }, (_, i) => i);
export const WEST_DESTS = [9, 17, 10, 11, 18, 7, 5, 3, 19, 8, 20, 1, 12, 14, 0, 13, 2];
export const WEST_DEST_NAMES = { 9: "Pitch", 10: "Mod level", 11: "Mod pitch", 7: "Pitch decay", 5: "Fold + mod decay", 3: "Decay", 8: "Noise into gate" };
export const WEST_SOURCE_NAMES = { 2: "Fold + mod env", 4: "Main osc", 5: "Mod osc" };
export const destsOf = (p) => (isWest(p) ? WEST_DESTS : CLASSIC_DESTS);
export const canPatch = (s, d) => !((s === 6 && d === 0) || (s === 7 && d === 2));   /* (already wired that way inside) */
/* one cable a source, one a destination */
export function patch(cables, s, d) {
    if (d >= 0 && !canPatch(s, d)) return cables.slice();
    const c = cables.map((x) => (d >= 0 && x === d ? -1 : x)); c[s] = d; return c;
}

/* ---- presets: pitch in octaves from the VCO's own (knobs: the steps' bars as they are) ---- */
const PRESET_LIST = [
    { name: "INIT" },
    { name: "Kick", p: { volume: 0.89, drive: 0.25, vco1_freq: 0.355, vco1_eg: 0.75, vco_decay: 0.2, cutoff: 0.5, vcf_eg: 0.7, vcf_decay: 0.2, vca_decay: 0.38 },
      vel: [1, 0, 0, 0, 1, 0, 0, 0.5] },
    { name: "Deep Kick", p: { volume: 1, vco1_freq: 0.335, vco1_eg: 0.68, vco_decay: 0.22, cutoff: 0.4, vcf_eg: 0.65, vcf_decay: 0.25, vca_decay: 0.6 },
      vel: [1, 0, 0, 0, 0, 0, 0.8, 0] },
    { name: "Rumble", p: { volume: 0.94, drive: 0.1, vco1_freq: 0.345, vco1_eg: 0.72, vco_decay: 0.22, noise: 0.1, cutoff: 0.4, res: 0.1, vcf_eg: 0.65, vcf_decay: 0.25,
        vcf_mod: 0.25, vca_decay: 0.42, dly_sync: 1, dly_time: 0.17, dly_fdbk: 0.45, dly_tone: 0.2, dly_mix: 0.4, dly_type: 0, dly_ping: 0 }, vel: [1, 0, 0.3, 0.35, 1, 0, 0.3, 0.4] },
    { name: "Snare Throw", p: { volume: 0.82, vco1_freq: 0.535, vco2_freq: 0.622, vco1_lvl: 0.6, vco2_lvl: 0.45, vco2_wave: 0, vco1_eg: 0.6, vco2_eg: 0.6, vco_decay: 0.1,
        noise: 0.85, cutoff: 0.72, vcf_eg: 0.62, vcf_decay: 0.25, vca_decay: 0.32, dly_sync: 1, dly_time: 0.5, dly_fdbk: 0.5, dly_tone: 0.4, dly_mix: 0.5, dly_type: 0, dly_ping: 1 },
      vel: [0, 0, 0.12, 0, 1, 0, 0, 0.2], cables: [[7, 16]] },
    { name: "Metal Hats", p: { volume: 0.96, drive: 0.13, vco1_wave: 1, vco1_freq: 0.69, vco2_freq: 0.835, vco1_lvl: 0.15, vco2_lvl: 0.8, fm: 0.8, noise: 0.45, vco1_eg: 0.5,
        seq_pmod: 0, vcf_mode: 1, cutoff: 0.8, vcf_eg: 0.5, vca_decay: 0.16 }, vel: [0.8, 0.3, 0.6, 0.3, 0.8, 0.3, 1, 0.5] },
    { name: "Cowbell", p: { volume: 0.76, vco1_wave: 1, vco2_wave: 1, vco1_freq: 0.6945, vco2_freq: 0.7511, vco1_lvl: 0.7, vco2_lvl: 0.7, vco1_eg: 0.5,
        seq_pmod: 0, cutoff: 0.6, vcf_eg: 0.6, vcf_decay: 0.15, vca_decay: 0.3 }, vel: [1, 0, 0.6, 0, 0, 1, 0, 0.6] },
    { name: "Kick and Snare", knobs: [0.5, 0.95, 0.04, 0.5, 0.5, 0.5, 0.95, 0.5],
      p: { vco1_freq: 0.36, vco1_eg: 0.8, vco1_lvl: 0.95, vco2_freq: 0.72, vco2_eg: 0.57, vco2_wave: 0, vco2_lvl: 0.5,
        vco_decay: 0.25, fm: 0.5, sync: 1, noise: 0.05, seq_pmod: 2, range: 1, cutoff: 0.56, vcf_eg: 1, vcf_decay: 0.3,
        vca_decay: 0.6, volume: 0.69, tempo: 0.31 },
      vel: [0.65, 0.5, 0.95, 0.95, 0.4, 0.6, 0.8, 0.95], cables: [[8, 6]] },
    { name: "Rolling Toms", knobs: [0.8, 0.8, 0.65, 0.74, 0.8, 0.65, 0.8, 0.8],
      p: { vco1_freq: 0.395, vco1_eg: 0.64, vco1_lvl: 0.95, vco2_freq: 0.066, vco2_eg: 0.57, vco2_lvl: 0.05, vco_decay: 0.31,
        noise: 0.35, seq_pmod: 0, range: 1, cutoff: 0.4, vcf_eg: 0.8, vcf_decay: 0.5, vcf_mod: 0.2, vca_decay: 0.5,
        volume: 0.68, div: 1, tempo: 0.24 },
      vel: [0.95, 0.95, 0.05, 0.95, 0.95, 0.03, 0.95, 0.95], cables: [[5, 0], [8, 3]] },
    { name: "Bending Drum", knobs: [0.65, 0.65, 0.5, 0.57, 0.57, 0.65, 0.5, 0.5],
      p: { vco1_freq: 0.29, vco1_eg: 0.7, vco1_wave: 1, vco1_lvl: 0.95, vco2_freq: 0.76, vco2_lvl: 0.05, vco_decay: 0,
        sync: 1, noise: 0.05, seq_pmod: 2, range: 1, cutoff: 0.3, res: 0.29, vcf_eg: 0.64, vcf_decay: 0.44, vcf_mod: 0.5,
        vca_decay: 0.45, volume: 0.86, tempo: 0.32 },
      vel: [0.95, 0.65, 0.65, 0.95, 0.65, 0.65, 0.95, 0.65], cables: [[5, 8]] },
    { name: "Noise Hats", knobs: [0.34, 0.41, 0.43, 0.36, 0.42, 0.42, 0.65, 0.5],
      p: { vco1_freq: 0.21, vco1_eg: 0.69, vco1_lvl: 0.05, vco2_freq: 0.5, vco2_wave: 0, vco2_lvl: 0.05, vco_decay: 0.5,
        noise: 0.95, seq_pmod: 0, range: 1, cutoff: 0.6, vcf_eg: 0, vcf_decay: 0.5, vcf_mode: 1, vca_decay: 0.5,
        volume: 0.61, tempo: 0.37 },
      vel: [0.95, 0.5, 0.44, 0.43, 0.95, 0.5, 0.65, 0.5], cables: [[8, 3]] },
    { name: "Loose Swing", knobs: [0.5, 0.5, 0.63, 0.63, 0.6, 0.95, 0.95, 0.5],
      p: { vco1_freq: 0.37, vco1_eg: 0.7, vco1_lvl: 0.95, vco2_freq: 0.37, vco2_eg: 0.4, vco2_wave: 0, vco2_lvl: 0.35,
        vco_decay: 0.3, noise: 0.35, seq_pmod: 0, range: 1, cutoff: 0.5, vcf_decay: 0.53, vca_decay: 0.7, volume: 0.72,
        clock: 2, tempo: 0.24, loop: 2 },
      vel: [0.95, 0.95, 0.95, 0.95, 0.95, 0.03, 0.03, 0.95], cables: [[8, 12]] },
    { name: "Eight-Step Bass", knobs: [0.5, 0.5, 0.525, 0.5, 0.5, 0.5417, 0.5, 0.4833],
      p: { vco1_freq: 0.37, vco1_eg: 0.5, vco1_wave: 1, vco1_lvl: 0.65, vco2_freq: 0.37, vco2_lvl: 0.65, vco_decay: 0,
        noise: 0.05, range: 1, cutoff: 0.4, res: 0.3, vcf_decay: 0.37, vca_decay: 0.6, vca_attack: 1, volume: 0.7,
        tempo: 0.33 },
      vel: [0.95, 0.8, 0.95, 0.8, 0.95, 0.8, 0.95, 0.8] },
    { name: "Chimes", knobs: [0.34, 0.58, 0.6, 0.5, 0.61, 0.5, 0.5, 0.43],
      p: { vco1_freq: 0.75, vco1_eg: 0.5, vco1_lvl: 0.03, vco2_freq: 0.86, vco2_wave: 0, vco2_lvl: 0.8, vco_decay: 0,
        fm: 1, noise: 0.05, seq_pmod: 0, range: 1, cutoff: 0.58, vcf_decay: 0.4, vca_decay: 0.5, volume: 0.69,
        tempo: 0.37 },
      vel: [0.8, 0.8, 0.8, 0.8, 0.95, 0.95, 0.8, 0.8], cables: [[8, 9]] },
    { name: "Toy Robots", knobs: [0.2, 0.36, 0.4, 0.37, 0.45, 0.45, 0.5, 0.5],
      p: { vco1_freq: 0.5, vco1_eg: 0.5, vco1_lvl: 0.05, vco2_freq: 0.865, vco2_lvl: 0.05, vco_decay: 0, noise: 0.05,
        range: 1, cutoff: 0.3, res: 1, vcf_eg: 1, vcf_decay: 0, vcf_mod: 1, vca_decay: 0.5, volume: 0.42, div: 1,
        tempo: 0.28 },
      vel: [0.95, 0.95, 0.95, 0.95, 0.95, 0.95, 0.95, 0.95], cables: [[5, 8]] },
    { name: "Singing Filter", knobs: [0.39, 0.5, 0.57, 0.5, 0.45, 0.56, 0.5, 0.56],
      p: { vco1_freq: 0, vco1_eg: 0.5, vco1_lvl: 0.05, vco2_freq: 0.725, vco2_wave: 0, vco2_lvl: 0.05, vco_decay: 0,
        fm: 0.5, sync: 1, noise: 0.95, seq_pmod: 0, range: 1, cutoff: 0.3, res: 1, vcf_eg: 0.6, vcf_decay: 0.1,
        vcf_mod: 1, vca_decay: 1, volume: 0.64, div: 1, tempo: 0.29 },
      vel: [0.95, 0.95, 0.95, 0.95, 0.95, 0.95, 0.95, 0.95], cables: [[8, 8]] },
    { name: "Step Buzz", knobs: [0.05, 0.2, 0.5, 0.65, 0.89, 0.71, 0.45, 0.24],
      p: { vco1_freq: 0.62, vco1_eg: 0.5, vco1_wave: 1, vco1_lvl: 0.05, vco2_freq: 0.62, vco2_lvl: 0.05, vco_decay: 0.03,
        noise: 0.95, seq_pmod: 2, range: 1, cutoff: 1, vcf_eg: 0.5, vcf_decay: 0.01, vca_decay: 0.5, vca_attack: 1,
        volume: 0.86, tempo: 0.29 },
      vel: [0.95, 0.95, 0.95, 0.95, 0.95, 0.95, 0.95, 0.95], cables: [[4, 14], [8, 4]] },
    { name: "Zap", p: { volume: 0.94, vco1_eg: 0.9, vco_decay: 0.22, res: 0.41, vcf_eg: 0.9, vcf_decay: 0.2, cutoff: 0.4 }, pitch: [0, 0, 0.5, 0, 0, 1, 0, 0.25],
      vel: [1, 0, 0.7, 0, 1, 0.5, 0, 0.8] },
    { name: "FM Clang", p: { volume: 0.66, vco1_wave: 1, vco1_freq: 0.6147, vco2_freq: 0.7797, vco1_lvl: 0.25, vco2_lvl: 0.85, fm: 0.6, vca_decay: 0.36, cutoff: 0.695,
        vco1_eg: 0.6, vco2_eg: 0.6 }, pitch: [0, 0.6, 0, 1.2, 0, 0.3, 0.9, 0], vel: [1, 0, 0.9, 0.5, 0, 0.7, 0.6, 0.8] },
    { name: "Acid Bass", p: { volume: 0.63, drive: 0.4, vco1_wave: 1, vco1_freq: 0.365, vco1_eg: 0.5, cutoff: 0.28, res: 0.65, vcf_eg: 0.78, vcf_decay: 0.27,
        vca_decay: 0.32 }, pitch: [0, 0, 1, 0, 0.25, 0, 0.5833, 0.8333], vel: [0.8, 0.4, 1, 0.4, 0.6, 0, 1, 0.5] },
    { name: "Wobble", p: { volume: 0.76, vco1_wave: 1, vco1_freq: 0.365, vco2_freq: 0.366, vco2_lvl: 0.6, vco1_eg: 0.5, cutoff: 0.38, res: 0.35, vcf_eg: 0.55, vcf_mod: 0.6,
        vca_attack: 1, vca_decay: 0.7, div: 1, lfo_sync: 1, lfo_rate: 0.68, lfo_amt: 0.85 }, pitch: [0, 0, 0, 0.25, 0, 0, 0.4167, 0.25],
      vel: [1, 0, 0.7, 0.8, 1, 0, 0.8, 0.7], cables: [[9, 8]] },
    { name: "Sync Sweep", p: { volume: 0.78, vco1_freq: 0.4167, vco2_freq: 0.62, vco1_lvl: 0.2, vco2_lvl: 0.8, sync: 1, vco1_eg: 0.5, vco2_eg: 0.6, cutoff: 0.6, vcf_decay: 0.2,
        vca_decay: 0.3, vco_decay: 0.15, lfo_sync: 1, lfo_rate: 0.14 }, pitch: [0, 0, 1, 0.25, 0, 0.5833, 1.25, 0.8333],
      vel: [1, 0.4, 0.8, 0.5, 1, 0.5, 0.7, 0.8], cables: [[9, 11]] },
    { name: "Random", p: { volume: 1, drive: 0.1, vco1_freq: 0.5, vco1_eg: 0.5, seq_pmod: 2, fm: 0.35, vco2_freq: 0.62, vco2_lvl: 0.4, vco1_lvl: 0.6, cutoff: 0.5, res: 0.45,
        vcf_decay: 0.15, vca_decay: 0.3, lfo_wave: 3, lfo_sync: 1, lfo_rate: 0.77, lfo_amt: 0.6, dly_sync: 1, dly_time: 0.5, dly_fdbk: 0.35, dly_mix: 0.25, dly_type: 0, dly_ping: 1 },
      vel: [1, 0.4, 0.7, 0.5, 0.9, 0.4, 0.8, 0.6], cables: [[9, 9]] },
    /* the steps so fast that they're a tone: their small differences are its flutter */
    { name: "Drone", p: { volume: 0.89, drive: 0.25, clock: 1, tempo: 1, vco1_freq: 0.3509, vco1_eg: 0.5832, vco2_freq: 0.6021, vco2_eg: 0.5031, vco2_wave: 0, vco2_lvl: 0.2952,
        vco_decay: 0, cutoff: 0.5, vcf_decay: 0.2, vca_decay: 0.38, dly_mix: 0.5455, spr_mix: 0.6089 },
      knobs: [0.5, 0.5, 0.5, 0.5455, 0.4784, 0.5, 0.5, 0.5], vel: [0.6755, 0.2161, 0.5762, 0.6232, 0.5484, 0.5921, 0.5917, 0.5] },
    /* the West voice: a struck, folded sine through a low-pass gate (as the Move's, the same sounds) */
    { name: "West Init", p: {vco1_freq: 0.4898, vco1_eg: 0.5, vco1_lvl: 0.804, vco2_freq: 0.5903, vco2_eg: 0.54, vco_decay: 0.312, range: 0.5556, cutoff: 0, vcf_decay: 0.212, vca_decay: 0.286, dly_ping: 0, dly_type: 0, dwest: 1, timbre: 0.112, vactrol: 1, dw_meg: 0.616},
      knobs: [0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5], vel: [0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8] },
    { name: "West Bongo", p: {vco1_freq: 0.5065, vco1_eg: 0.56, vco1_lvl: 1, vco2_eg: 0.6, vco_decay: 0, fm: 0.324, range: 0.5556, cutoff: 0, vcf_decay: 0.02, vca_decay: 0.1, volume: 0.8, dly_ping: 0, dly_type: 0, dwest: 1, timbre: 0.094, wavemix: 0.012, fmam: 1, vactrol: 1, dw_body: 0.4, dw_absb: 0.55, dw_meg: 0.596},
      knobs: [0.5, 0.5, 0.4028, 0.5, 0.496, 0.4028, 0.4028, 0.5], vel: [1, 0.45, 0.9, 0.5, 0.8, 0.95, 0.6, 0.5] },
    { name: "West Log Drum", p: {vco1_freq: 0.393, vco1_eg: 0.618, vco1_lvl: 1, vco2_freq: 0.5295, vco2_eg: 0.552, vco_decay: 0.056, fm: 0.256, range: 0.5556, cutoff: 0, vcf_decay: 0, vcf_mod: 0.104, vca_decay: 0.158, volume: 0.8, dly_ping: 0, dly_type: 0, dwest: 1, timbre: 0.1, fmam: 1, dw_body: 0.49, dw_absb: 0.75, dw_meg: 0.712},
      knobs: [0.5, 0.5, 0.5972, 0.5, 0.6389, 0.5, 0.5972, 0.6667], vel: [1, 0.4, 0.8, 0.4, 0.9, 0.4, 0.7, 0.8], cables: [[7, 1]] },
    { name: "West Fold Bass", p: {vco1_freq: 0.3648, vco1_eg: 0.5, vco1_lvl: 1, vco2_eg: 0.65, vco_decay: 0.2, range: 0.5556, cutoff: 0, vcf_decay: 0.4, vca_decay: 0.35, dwest: 1, lpg: 0, vactrol: 1},
      knobs: [0.5, 0.5, 0.6667, 0.5, 0.5972, 0.5, 0.6389, 0.6667], vel: [1, 0.55, 0.8, 0.55, 0.95, 0.55, 0.75, 0.6] },
    { name: "West Glass Bell", p: {vco1_freq: 0.7778, vco1_eg: 0.5, vco1_lvl: 0.56, vco2_freq: 0.8834, vco2_eg: 0.552, vco_decay: 0, range: 0.5556, cutoff: 0, vcf_decay: 0.06, vca_decay: 0.074, drive: 0.004, volume: 0.9, div: 0, dly_time: 0.604, dly_fdbk: 0.47, dly_tone: 0.346, dly_space: 0.8, dly_mix: 0.598, dly_sync: 0, dly_type: 0, spr_mix: 0.792, spr_type: 1, dwest: 1, timbre: 0.064, vactrol: 3, dw_body: 0.588, dw_absb: 0.64, dw_meg: 0.682},
      knobs: [0.628, 0.5, 0.5972, 0.5, 0.6667, 0.5, 0.5556, 0.5], vel: [0.924, 0, 0.7, 0, 0.85, 0, 0.6, 0], cables: [[7, 10], [8, 11]] },
    { name: "West Temple Bell", p: {vco1_freq: 0.4898, vco1_eg: 0.5, vco1_lvl: 1, vco2_freq: 0.5392, vco2_eg: 0.572, vco_decay: 0.164, fm: 1, range: 0.5556, cutoff: 0.027, vcf_decay: 0.444, vca_decay: 0.168, volume: 0.9, div: 0, dly_time: 0.75, dly_fdbk: 0.45, dly_tone: 0.35, dly_space: 0.9, dly_mix: 0.25, dly_ping: 0, dly_type: 0, spr_mix: 0.6, dwest: 1, timbre: 0.088, wavemix: 0.004, fmam: 1, vactrol: 3, dw_body: 0.3, dw_absb: 0, dw_meg: 1},
      knobs: [0.5, 0.5, 0.5, 0.5, 0.4306, 0.5, 0.5, 0.5], vel: [1, 0, 0, 0, 0.75, 0, 0, 0] },
    { name: "West Body Kick", p: {vco1_freq: 0.3452, vco1_eg: 0.72, vco1_lvl: 1, vco_decay: 0.15, noise: 0.02, range: 0.5556, cutoff: 0, vcf_decay: 0.3, vcf_mod: 0.124, vca_decay: 0.35, dly_ping: 0, dly_type: 0, dwest: 1, timbre: 0, vactrol: 1, dw_body: 0.756, dw_absb: 0},
      knobs: [0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5], vel: [1, 0, 0, 0, 1, 0, 0, 0.5] },
    { name: "West Ring Tom", p: {vco1_freq: 0.4648, vco1_eg: 0.58, vco1_lvl: 1, vco2_eg: 0.55, vco_decay: 0.2, range: 0.5556, cutoff: 0, vcf_decay: 0.3, vca_decay: 0.15, dwest: 1, timbre: 0.05, vactrol: 1, dw_body: 0.6, dw_absb: 0.6},
      knobs: [0.5, 0.5, 0.5, 0.5, 0.5694, 0.5, 0.5417, 0.5], vel: [1, 0, 0, 0.7, 0.9, 0, 0.8, 0.5] },
    { name: "West Fold Wobble", p: {vco1_freq: 0.3648, vco1_eg: 0.5, vco1_lvl: 1, vco2_eg: 0.55, vco_decay: 0.2, range: 0.5556, cutoff: 0, vcf_decay: 0.4, vca_decay: 0.45, lfo_rate: 0.2, lfo_sync: 1, lfo_amt: 0.7, dwest: 1, timbre: 0.2, lpg: 0, vactrol: 1},
      knobs: [0.5, 0.5, 0.5, 0.6667, 0.5, 0.5, 0.6389, 0.5972], vel: [1, 0.6, 0.8, 0.6, 1, 0.6, 0.8, 0.7], cables: [[9, 17]] },
    { name: "West String Pluck", p: {vco1_freq: 0.5065, vco1_eg: 0.504, vco1_lvl: 1, vco2_eg: 0.592, vco_decay: 0.2, range: 0.5556, cutoff: 0, vcf_decay: 0.04, vca_decay: 0.03, volume: 0.8, dwest: 1, timbre: 0.406, dw_body: 0.686, dw_absb: 0.306},
      knobs: [0.5, 0.5972, 0.6667, 0.5972, 0.5417, 0.6389, 0.7083, 0.6389], vel: [1, 0.6, 0.8, 0.6, 0.9, 0.6, 0.8, 0.624] },
];
export const PRESETS = PRESET_LIST.map((x) => x.name);
export const OPENING = PRESETS.indexOf("Kick");      /* the sound the page opens with */
export function preset(i) {
    const x = PRESET_LIST[i], p = {};
    for (const k of KEYS) p[k] = x.p?.[k] ?? PARAMS[k][2];
    const cables = Array(SOURCES.length).fill(-1);
    for (const [s, d] of x.cables || []) cables[s] = d;
    return { p, pitch: x.knobs ? x.knobs.slice() : Array.from({ length: 8 }, (_, s) => clamp(0.5 + (x.pitch?.[s] || 0) / rangeOctaves(p.range))),
             vel: x.vel ? x.vel.slice() : Array(8).fill(0.8), mute: Array(8).fill(0), cables };
}

/* ---- the engine's words ---- */
const round = (v) => Math.round(v * 10000) / 10000;
/* one control as the engine takes it while playing (its effects count 0..10, or -5..5) */
export function wire(key, v) {
    if (!isFx(key)) return ["df_" + key, String(round(v))];
    const kind = PARAMS[key][1];
    return [key, String(round(kind === "enum" ? v : kind === "bip" ? (v - 0.5) * 10 : v * 10))];
}
/* a whole sound */
export function stateText(snd) {
    const parts = ["moono=9", "engine=dfam"];
    for (const k of KEYS) parts.push((isFx(k) ? "" : "df_") + k + "=" + round(snd.p[k]));
    for (let s = 0; s < 8; s++) parts.push(`df_p${s + 1}=${round(snd.pitch[s])}`, `df_v${s + 1}=${round(snd.vel[s])}`, `df_m${s + 1}=${snd.mute[s]}`);
    snd.cables.forEach((d, s) => { if (d >= 0) parts.push(`df_c${s}=${d}`); });
    return parts.join(";");
}

/* ---- share links: every value in two bytes, then the tempo, as URL-safe base64. KEYS' order is part of the
 * format: new controls need a new version ---- */
const VERSION = 4, V1_KEYS = KEYS.slice(0, KEYS.indexOf("dwest")), V2_KEYS = KEYS.slice(0, KEYS.indexOf("dw_meg")), V3_KEYS = KEYS.slice(0, KEYS.indexOf("dw_lcv"));   /* (version 1: before the West voice; 2: before its mod env) */
const count = (keys) => 2 + keys.length + 24 + SOURCES.length;
export function encode(snd, bpm) {
    const n = [VERSION, Math.round(bpm * 10), ...KEYS.map((k) => Math.round(isSwitch(k) ? snd.p[k] : snd.p[k] * 10000)),
        ...snd.pitch.map((v) => Math.round(v * 10000)), ...snd.vel.map((v) => Math.round(v * 10000)), ...snd.mute, ...snd.cables.map((d) => d + 1)];
    let s = ""; for (const x of n) s += String.fromCharCode(x >> 8, x & 255);
    return btoa(s).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
}
/* { snd, bpm }, or null when it isn't one of ours; every value held to its range */
export function decode(text) {
    let s; try { s = atob(text.replace(/-/g, "+").replace(/_/g, "/")); } catch { return null; }
    let at = 0; const next = () => { const x = s.charCodeAt(at) * 256 + s.charCodeAt(at + 1); at += 2; return x; };
    const knob = () => clamp(next() / 10000), row = (f) => Array.from({ length: 8 }, f);
    const version = next(), keys = version === 1 ? V1_KEYS : version === 2 ? V2_KEYS : version === 3 ? V3_KEYS : version === VERSION ? KEYS : null;
    if (!keys || s.length !== 2 * count(keys)) return null;
    const bpm = clamp(next() / 10, 40, 300), p = {};
    for (const k of KEYS) p[k] = PARAMS[k][2];
    for (const k of keys) p[k] = isSwitch(k) ? clamp(next(), 0, PARAMS[k][3].length - 1) : knob();
    const pitch = row(knob), vel = row(knob), mute = row(() => (next() ? 1 : 0));
    let cables = Array(SOURCES.length).fill(-1);
    for (let i = 0; i < SOURCES.length; i++) { const d = next() - 1; if (d >= 0 && d < DESTS.length) cables = patch(cables, i, d); }
    return { snd: { p, pitch, vel, mute, cables }, bpm };
}
