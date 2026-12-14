# Filter and resonator prototypes (not wired into the patch)

Offline prototypes for swappable filter families and resonator types, plus the
renderer used to compare them with the current blocks. Nothing here is included
by `Oneiroi.h`: the two options that were picked (formant filter, modal
resonator) now live in `Filter.h` and `Resonator.h`. The renderer drives those
with `family=0|1` (SVF / formant) and `rtype=0|1` (comb / modal); both accept
automation like `family=0:0:1:1:0:0` to test switching mid-render.

- `FilterAlt.h`: `LadderFilter` (4-pole ZDF ladder, LP24/LP12/BP/HP24),
  `FormantFilter` (vowel morph), `SvfExtra` (SVF notch and peak).
- `ResonatorAlt.h`: `ModalResonator` (12 modes, harmonic -> stiff -> bar),
  `SympatheticStrings` (6 strings tuned to a chord picked by Dissonance).
- `render.cpp` + `build.sh`: host renderer that runs the real Filter, Resonator,
  Echo and Ambience with the prototypes. Needs OwlProgram cloned to `$OWL`
  (default `/tmp/src/owlprogram`).
- `gen_inputs.py`, `render_all.py`, `spectro.py`, `page_template.html`: make
  the test material, all comparison clips (level-matched MP3), spectrograms and
  the listening page.

```
git clone --depth 1 https://github.com/RebelTechnology/OwlProgram /tmp/src/owlprogram
proto/build.sh
python3 proto/gen_inputs.py /tmp/renders/in
python3 proto/render_all.py /tmp/protobuild/render /tmp/renders/in /tmp/renders/out
python3 proto/spectro.py /tmp/renders/out
```
