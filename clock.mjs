/* Following a DAW's MIDI clock (24 ticks a beat): the ticks' jitter smoothed into a tempo and a beat.
 * Times in ms. tick() gives { bpm, beat, time } while it plays: that beat fell at that time. */
const PER_BEAT = 24, WINDOW = 48, LATE_MS = 12;
export function createClock() {
    let ticks = [], n = 0, next = 0, off = 0, playing = false, bpm = 0;
    /* the straight line through the last ticks: { ms a tick, when the newest should have been } */
    function line() {
        const k = ticks.length, last = ticks[k - 1], mx = (k - 1) / 2; let mt = 0, a = 0, b = 0;
        for (const t of ticks) mt += (t - last) / k;
        ticks.forEach((t, i) => { a += (i - mx) * (t - last - mt); b += (i - mx) ** 2; });
        const ms = a / b; return { ms, time: last + mt + ms * mx };
    }
    return {
        get playing() { return playing; },
        get bpm() { return bpm; },
        start() { next = 0; playing = true; },
        resume() { playing = true; },
        stop() { playing = false; },
        seek(sixteenths) { next = sixteenths * 6; },
        tick(time) {
            const gap = ticks.length ? time - ticks[ticks.length - 1] : 0;
            if (gap > 250 || gap < 0) { ticks = []; off = 0; }          /* (a pause: start the measuring again) */
            if (ticks.length >= 6) {                                     /* (a new tempo: several ticks off the line) */
                const l = line(); off = Math.abs(time - l.time - l.ms) > LATE_MS ? off + 1 : 0;
                if (off >= 3) { ticks = ticks.slice(-3); off = 0; bpm = 0; }
            }
            ticks.push(time); if (ticks.length > WINDOW) ticks.shift();
            n = next; if (playing) next++;
            if (ticks.length < 4) return playing && bpm ? { bpm, beat: n / PER_BEAT, time } : null;
            const l = line(), now = 60000 / PER_BEAT / l.ms;
            if (Math.abs(now - bpm) > (ticks.length < WINDOW ? 0.05 : 0.15)) bpm = Math.round(now * 10) / 10;   /* (held steady: synced echoes would waver) */
            return playing ? { bpm, beat: n / PER_BEAT, time: l.time } : null;
        },
    };
}
/* how far to move the beat in one block: toward the DAW's, a little at a time; null = jump there */
export function nudge(error, step) { return Math.abs(error) > 0.25 ? null : Math.max(-step / 4, Math.min(step / 4, error * 0.03)); }
