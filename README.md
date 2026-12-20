# Dromo

A drum synth that runs in your browser: two oscillators, noise, a filter, eight steps and a patch bay,
with a delay and a spring reverb. Nothing to install, and nothing you play leaves your computer.

Dromo is one of the two synths inside [seque](https://github.com/fozziedogg/schwung-seque), a sequencer
for Ableton Move. This page runs the same engine, compiled to WebAssembly.

## Playing it

- **Play** (or Space) runs the eight steps. Keys 1 to 8, or the step buttons, strike one.
- Each step has a yellow bar for its pitch and a white one for how hard it hits.
- Drag a knob up or down; Shift is finer, and a double-click puts it back.
- **Patch bay:** drag from a source to a destination, or click one and then the other. Click a plugged
  destination to pull its cable.
- **Copy link to this sound** puts the whole sound in a link you can send.

## Running it yourself

It's a static page. From this folder:

    python3 -m http.server 8000

Then open http://127.0.0.1:8000.

- `synth.mjs`: the controls, presets and share links. `app.mjs`: the page. `worklet.js`: the audio thread.
- `dromo.wasm`: the engine. `engine/build.sh` rebuilds it from seque's source (needs Docker).
- `node --test tests/*.test.mjs` runs the tests, every preset through the real engine included.

Inspired by analog percussion synths such as Moog's DFAM. Not affiliated with or endorsed by Moog Music or
Ableton. MIT licence.
