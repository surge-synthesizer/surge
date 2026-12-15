# AGENTS.md

Before doing anything else, read `libs/sst/sst-basic-blocks/doc/AGENTS-SHARED.md`
(or https://github.com/surge-synthesizer/sst-basic-blocks/blob/main/doc/AGENTS-SHARED.md
if it isn't checked out): the Surge Synth Team rules for agent-assisted contributions.

## This repo: Surge XT

- Threading in Surge is not cleanly separated. The UI reads and writes `SurgeStorage`
  and `SurgeSynthesizer` state that the audio thread also uses, and there are a few
  ad-hoc queues and mutexes to paper over it. We know. Our newer designs (Shortcircuit
  XT, Six Sines and the more recent plugins) separate the threads properly, and that is
  the direction for future work, not a retrofit of this codebase. Do not send PRs that
  overhaul Surge's threading or architecture. A specific race with a reproduction gets
  a narrow fix that uses the mechanisms already there.
- `src/common` is the engine: storage, patch streaming, DSP, modulation. It has no JUCE
  and no UI code, because Surge for VCV Rack builds it without JUCE
  (`SURGE_SKIP_JUCE_FOR_RACK`). Don't include JUCE headers there or add a JUCE
  dependency to `surge-common`.
- JUCE lives in `src/surge-xt` (the synth plugin and its UI, `Surge::GUI`,
  `Surge::Widgets`, `Surge::Overlays`), `src/surge-fx` and `src/platform/juce`.
- Many effects, filters, waveshapers and the basic DSP now live in the `sst-*`
  libraries under `libs/sst/`. A fix there is a PR to that library, not to Surge.
- We are keeping our parameter set fixed in Surge XT 1.x. That is a design decision, so
  don't send PRs that add, remove or reorder parameters.
- Saved state is versioned by `ff_revision` in `src/common/SurgeStorage.h`. A change to
  what a patch streams needs a revision bump, a load path for older revisions in
  `SurgePatch.cpp`, and a test that loads an old patch.
- UI colours, fonts and positions come from the skin engine (`SkinColors`, `SkinModel`).
  Don't hard-code them. New widgets need accessibility support like their neighbours;
  Surge is used with screen readers.
- Build: `cmake -S . -B ignore/build -GNinja -DCMAKE_BUILD_TYPE=Debug`, then
  `cmake --build ignore/build --target surge-testrunner` and run
  `ignore/build/src/surge-testrunner/surge-testrunner` from the repo root (it loads
  `resources/`). Plugin-layer tests are in `surge-xt-tests`.
- Warnings are errors. The format check covers `src/`.
- Surge XT is GPL3, with no CLA. Please add your human identity to `AUTHORS`.
- More detail: `doc/Developer Guide.md`, `doc/Surge Architecture.md`, and
  `doc/Adding an FX.md` / `doc/Adding a Filter.md` for those tasks.
