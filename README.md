# Dromo

A drum synth that runs in your browser: two oscillators, noise, a filter, eight steps and a patch bay,
with a delay and a spring reverb. Nothing to install, and nothing you play leaves your computer.

Dromo is one of the two synths inside [seque](https://github.com/fozziedogg/schwung-seque), a sequencer
for Ableton Move. This page runs the same engine, compiled to WebAssembly.

## Playing it

- **Play** (or Space) runs the eight steps. Keys 1 to 8, or the step buttons, strike one.
- The steps have a row for pitch and a row for velocity; a velocity at the bottom is a rest.
- Drag a knob or a bar up or down. Shift moves pitches from note to note and everything else finely; a
  double-click puts it back to zero or its starting value.
- The two rows of knobs at the top follow the order of Moog's DFAM, so its patches are easy to
  copy across.
- **Patch bay:** drag from a source to a destination, or click one and then the other. Click a plugged
  destination to pull its cable.
- **Classic / West**, beside Oscillators, picks the voice. West is a folded oscillator struck through a low-pass
  gate: Wavefold and its envelope, a modulating oscillator, the gate's mode and vactrol, and Body, a short
  resonant echo tuned to the note (Absorb darkens it). The West presets start with "West".
- **Kill**, by the volume, silences everything at once, for when a patch or the delay runs away.
- **Copy link** puts the whole sound in a link you can send.

## Playing along with a DAW

**Sync to DAW** follows MIDI clock: the DAW starts it, stops it and sets its tempo. Chrome, Edge and Firefox
can do this; Safari can't receive MIDI.

1. Give your computer a MIDI port of its own. On a Mac: Audio MIDI Setup > Window > Show MIDI Studio > IAC
   Driver > Device is online. On Windows: install
   [loopMIDI](https://www.tobias-erichsen.de/software/loopmidi.html), press + to add a port, and leave it running.
2. Have the DAW send clock to that port. In Ableton Live: Settings > Link, Tempo & MIDI, and turn on Sync for
   the port under Output Ports.
3. Press **Sync to DAW**, allow MIDI, and press play in the DAW.

If it sits slightly early or late, move the DAW's own clock delay for that port.

## Sending the sound into a DAW

In Chrome or Edge, with a virtual audio cable ([BlackHole](https://existential.audio/blackhole/) on a Mac,
[VB-CABLE](https://vb-audio.com/Cable/) on Windows): choose it under **Output** on the page, then as the DAW's
audio input. On Windows, pick CABLE Input on the page and CABLE Output in the DAW. The foot of the page has the
steps. The browser asks for the microphone only because that's how it
lets a page list outputs; it's switched off at once and nothing is recorded.

## The code: run it, change it

Download it (Code > Download ZIP) or clone it. It's a static page with nothing to install. From its folder:

    python3 -m http.server 8000

Then open http://127.0.0.1:8000.

- `synth.mjs`: the controls, presets and share links. `clock.mjs`: following MIDI clock. `app.mjs`: the page. `worklet.js`: the audio thread.
- `count.mjs`: an anonymous count of visits, on the live page only. A copy of yours doesn't count.
- `dromo.wasm`: the engine, compiled from the C in `engine/`. After a change there, `./engine/build.sh`
  rebuilds it (with Docker, or your own Emscripten: `EMCC=emcc ./engine/build.sh`).
- `engine/moono/dsp/dfam.c` is Dromo's voice, steps and patch bay; `moono_delay.c` and `moono_spring.c` its
  effects. `engine/moono` also holds Moono, seque's other synth, which shares the plugin.
- `node --test tests/*.test.mjs` runs the tests, every preset through the real engine included.

Inspired by analog percussion synths such as Moog's DFAM, whose manual's example patches were the starting point
for ten of the presets. Not affiliated with or endorsed by Moog Music or
Ableton. MIT licence.
