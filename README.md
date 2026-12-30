# Palette

A stereo CLAP instrument for DriftOS on the TORAIZ SP-16. Open an SF2 program, an SFZ mapping or a built-in Study. Choose a paint to change the articulation, or assign paints to a repeating sequence of up to eight onsets.

![Palette sound gallery](docs/studio.png)

[Read the field guide](docs/README.md) for controls, installation, supported mappings and memory limits. This is a development build. Validate on hardware before relying on it in performance.

## Build

* **SP-16** — With the GCC 11 SP-16 toolchain image available, run `./build.sh`. The default Docker context is colima. Override DOCKER_CONTEXT on another machine. The wrapper builds ARMv7-A softfp with NEON, strips the module, checks symbol versions, exercises the stripped instrument under QEMU and packages the plug-in with its guide and licenses in dist/. Optionally place an ARM sp16plugins-check executable at build/sp16plugins-check for conformance testing.
* **Desktop** — Use CMake 3.16+, Python 3.8+ and a C++17 compiler. The macOS product is a bundle and the Linux product is a shared object. This instrument uses the sixteen screen extension in DriftOS. A generic CLAP host may show only the parameters.

```sh
cmake -S . -B build/host -DCMAKE_BUILD_TYPE=Release
cmake --build build/host -j2
python3 -B tests/fixtures.py
module="build/host/Palette.clap"
if [ -d "$module" ]; then module="$module/Contents/MacOS/Palette"; fi
build/host/probe "$module"
```

Fixtures use synthetic test signals. An installed flac encoder adds a compressed sample test. The probe checks sound, state, event timing, screen updates, failed loads and concurrent bank changes. Append a scene name and repeat count for a timed run, for example `dense 60`. Other scenes include solo, octet, unity, sf2, seam, sweep and split followed by an optional automation spacing. Compare the first output line for equal-length runs with and without `-DPALETTE_REFERENCE=ON`. Timing in a desktop process does not establish SP-16 capacity.

## Implementation

The audio callback uses fixed voice storage, per-key zone lists, 32.32 sample positions, a direct path for aligned unity playback and a 24-tap windowed-sinc interpolator. A 1,024-phase table has 17 cutoff choices. The loader prepares filtered octaves, assembles short windows across loop boundaries and indexes regions before handing off a bank. A three-slot exchange returns retired banks to the main thread. The callback performs no file reads, dynamic allocation or mutex locking. A sleeping instance wakes for note events and edits.

The reference build disables the sustained-span, repeated-value, sample-prefix, loop-window and settled-output shortcuts. The same resampler runs in both builds. The controls are one window over the full-width painting, and the screen redraws a small strip of it for the playhead. The embedded artwork is supplied ready for building. See [art provenance](art/README.md). Regenerating the packed artwork with tools/prepare-art.sh requires macOS, CoreText and a Python with NumPy and Pillow (set PYTHON to choose one).

Format references include the [SoundFont 2.04 specification](https://www.synthfont.com/sfspec24.pdf) and the SFZ definitions for [loop mode](https://sfzformat.com/opcodes/loopmode/) and [loop end](https://sfzformat.com/opcodes/loopend/). See [the project license](docs/LICENSE.txt) and the separate notices in docs for CLAP, sp16plugins, the SDK and dr_flac.
