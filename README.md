# Palette

A stereo CLAP instrument for [DriftOS](https://github.com/hdslave/DriftOS) on the TORAIZ SP-16. Open an SF2 program, an SFZ mapping or a built-in Study. Choose a paint to change the articulation, or assign paints to a repeating sequence of up to eight onsets.

https://github.com/user-attachments/assets/2764c15f-0444-4669-b6fd-e37b78118c86

Every instrument in the film’s song is Palette. The machine is a 3D model, and its screens were recorded from DriftOS in emulation.

![Palette sound gallery](docs/studio.png)

Download the SP-16 ZIP from [Releases](https://github.com/hdslave/Palette/releases). [Read the field guide](docs/README.md) for controls, installation, supported mappings and memory limits.

Tested on a Mac and under ARM emulation. Physical SP-16 testing is still pending, so try it at home before you play it live.

## Build

* **SP-16** — Run `./build.sh` with Docker and an image that holds GCC 11.4 for the SP-16. sp16plugins has a [recipe](https://github.com/PimpMySP16/sp16plugins/blob/main/toolchain/Dockerfile) for such an image. Set SP16_IMAGE to its name and DOCKER_CONTEXT to yours, which is colima by default. The wrapper builds ARMv7-A softfp with NEON, strips the module, checks symbol versions, exercises the stripped instrument under QEMU and packages the plug-in with its guide and licenses in dist/. Optionally place an ARM sp16plugins-check executable at build/sp16plugins-check for conformance testing.
* **Desktop** — Use CMake 3.16+, Python 3.8+ and a C++17 compiler. The macOS product is a bundle and the Linux product is a shared object. This instrument uses the sixteen screen extension in DriftOS. A generic CLAP host may show only the parameters.

```sh
cmake -S . -B build/host -DCMAKE_BUILD_TYPE=Release
cmake --build build/host -j2
python3 -B tests/fixtures.py
module="build/host/Palette.clap"
if [ -d "$module" ]; then module="$module/Contents/MacOS/Palette"; fi
build/host/probe "$module"
```

Fixtures use synthetic test signals. An installed flac encoder adds a compressed sample test. The probe checks sound, state, event timing, screen updates, damaged and unusual files, decays, filters, a SoundFont's velocity rules, takes that alternate, samples that run out, kits that were moved, loop crossfades, MIDI controllers, failed loads and concurrent bank changes. Append a scene name and repeat count for a timed run, for example `dense 60`. Other scenes include solo, octet, unity, sf2, seam, sweep, filter and split followed by an optional automation spacing. Compare the first output line for equal-length runs with and without `-DPALETTE_REFERENCE=ON`. Timing in a desktop process does not establish SP-16 capacity.

## Implementation

The audio callback uses fixed voice storage, per-key zone lists, 32.32 sample positions, a direct path for aligned unity playback and a 24-tap windowed-sinc interpolator. Its table has 17 cutoff choices with 32 phases each, and a sample between two phases is a blend of both. The phases are shaped so that the blend’s error cancels out. The loader keeps 16-bit recordings in 16 bits, prepares filtered octaves, lays out every loop as one piece with octaves of its own, joins the two mono halves of a stereo SoundFont recording and indexes regions before handing off a bank. A three-slot exchange returns retired banks to the main thread. LFOs and the envelopes of pitch and filter are read every 32 samples counted from the start of each note, and the filter moves in a straight line in between, so the size of the host’s blocks makes no difference to the sound. The callback performs no file reads, dynamic allocation or mutex locking. A sleeping instance wakes for note events and edits.

The reference build computes every sample on the general path, frame by frame. The fast one works through whole stretches that stay in one stage of the envelope, on the SP-16 with a hand-written sum. Both add up the same windows in the same order and sound the same to the last bit. The controls are one window over the full-width painting, and the screen redraws a small strip of it for the playhead. The embedded artwork is supplied ready for building. See [art provenance](art/README.md). Regenerating the packed artwork with tools/prepare-art.sh requires macOS, CoreText and a Python with NumPy and Pillow (set PYTHON to choose one).

Format references include the [SoundFont 2.04 specification](https://www.synthfont.com/sfspec24.pdf) and the SFZ definitions for [loop mode](https://sfzformat.com/opcodes/loopmode/) and [loop end](https://sfzformat.com/opcodes/loopend/).

## Donate

If Palette is useful to you, you can support its development at <https://ko-fi.com/hdslave>.

## hdslave plug-in license

Palette's own code, sounds and artwork use the [hdslave Plug-in License](docs/LICENSE.txt). The parts by others keep their notices in `docs/`: [CLAP](docs/MIT-CLAP.txt), [sp16plugins](docs/MIT-sp16plugins.txt), the [SP-16 screen headers](docs/MIT-freesp16-sdk.txt) and [dr_flac](docs/MIT-0-dr-flac.txt).

"TORAIZ" and "SP-16" are names of their owners' products. Palette is an independent project.
