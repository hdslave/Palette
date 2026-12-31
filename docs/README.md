# Palette • Sound Gallery
### A field guide for DriftOS on the SP-16

![The control window beside the six labeled paints](studio.png)

Palette has been tested on a Mac and under ARM emulation. It has not run on a real SP-16 yet, so try it at home before you play it live.

**Start with a sound.** On an instrument track choose Palette and play a pad. The first sound is Ochre Keys. Touch the arrows beside its name to try the six built-in Studies. Touch the sound name or **Studies** to choose from the list. You can also turn and press the selector.

**Choose a paint.** The label on each paint says what it does. With **Sequence** unchecked, touch a paint or its label and play a new note to hear it. The yellow box in the window shows its name and effect. Tap that box or the marble bust to visit the Gallery Notes. Each card has a playing idea. Select **Use** to take that paint back to the palette. The **?** button opens the field guide. Tap the CD icon in the title bar for [**About Palette**](about.png).

![A gallery note for Impasto](impasto.png)

| Paint | Label | What you hear |
| --- | --- | --- |
| Ivory • white | Natural | The instrument without added paint. Use it to clear a step. |
| Impasto • red | Drive | Saturation that brings out an accent. |
| Stipple • yellow | Short | A short stroke. Turn Depth up for a tighter cutoff. |
| Sfumato • green | Swell | A slower attack. Hold the note. |
| Glaze • blue | Soft | A darker sound that starts a little way into the sample. |
| Reverse • violet | Reverse | Plays back from the end without looping. Start skips past silence at the tail. |

## Paint a rhythm

1. Choose a paint, then tap one or more of the eight numbers to apply it. Check **Sequence** to turn it on. The steps are grayed out while it is off.
2. Play a series of notes. Each new onset uses the next paint. Notes that start within 30 ms of the first one count as one chord and take one step. The same key struck again always takes the next one. Holding a note or leaving a rest keeps the same place.
3. Try a three-step pattern of Ivory, Stipple and Impasto against a four-hit phrase. Set **Steps** to 3. Listen to the accent shift with each repeat.
4. Use DriftOS MIDI FX for note generation and timing. The paints follow the resulting hits. Starting the song, going back to its beginning, a global note reset or switching the sequence off and back on returns to the first step.

With **Sequence** checked, the paint you pick edits the pattern. Uncheck it to play that paint directly. Depth at zero bypasses all paint effects. Reverse is either on or off.

![Sequence checked, with a paint on each of the eight steps](painted.png)

![Quick guide](guide.png)

## Two pages of encoders

Tap **Parameters** for the second set of six controls. The button stays pressed in while they are on the encoders. Tap it again to switch back. The editor remembers this choice when you return from the file browser. Changing pages leaves the preset, pattern and playing notes alone.

![The Parameters button pressed in](expression.png)

| Encoder | Palette | Expression |
| --- | --- | --- |
| 1 | **Paint** selects the articulation | **Attack** adds up to 800 ms |
| 2 | **Depth** sets paint strength | **Release** scales the sound's release from 5% to 500% |
| 3 | **Sequence** enables the pattern | **Tone** opens or darkens the sound |
| 4 | **Steps** sets the active length from 1 to 8 | **Vel color** darkens softer hits |
| 5 | **Start** skips up to 150 ms of source audio | **Pressure** adds gain and opens the tone as pressure rises |
| 6 | **Level** sets the output from −48 to +6 dB | **Shift** moves the played key by up to three octaves |

The parameters accept automation. Changes to pitch mapping, paint, start and envelope times affect new notes. Tone, pressure sensitivity and level also work on held notes. For expressive pads, take Tone down to 65%, add a little Vel color and try aftertouch. From a MIDI keyboard Palette also follows the sustain pedal and the mod wheel, which adds vibrato. Pressure, bend, pedal and wheel depend on the events the host sends. Lower Level for dense chords.

## Bring your own instruments

Extract the SP-16 ZIP. Copy the two items inside it, `Palette.clap` and the `Palette` folder, into your existing DriftOS `Plugins/` folder. Keep the folder beside the plug-in. There is no extra sound pack to install.

Put your .sf2 banks or .sfz instruments under `Samples/`. Preserve the layout of each kit, including its referenced samples and includes. For example, an instrument at `Samples/Pastel/Keys.sfz` with `sample=Waves/C4.wav` needs `Samples/Pastel/Waves/C4.wav`.

* **Browse** opens the plug-in's own file list. Tap a row or use the selector and Open. **Up** returns one level. A check mark identifies the loaded file. An app can offer its own file browser as well. Palette then shows a button with the app’s name, such as **DriftOS files**. DriftOS 0.0.7 has no such browser. If yours lists audio files only, open instruments with **Browse**.
* For a SoundFont, tap the name to see programs or use the arrows to step through them. The arrows skip a program that cannot be played. For an SFZ, tap its name to reopen the folder. **Studies** opens the list of built-in sounds. If a file was loaded, Ochre Keys plays until you choose another. Changing the sound this way preserves the paints. Loading a factory preset from the host resets the controls and pattern.
* When saving a project or preset, Palette remembers the instrument location, program index, settings and paint sequence. Keep the files in place. Stick paths are relative to the stick, so they can move with the project. A missing instrument recalls silently. Restore the files and tap the name to retry, or choose a replacement. A rejected file picked manually leaves the previous sound in place.

## Format and memory limits

This version implements a subset of both formats. It holds the selected instrument in RAM and loads on the main thread. A large instrument may pause the interface while opening. Changing instruments fades out the notes that are playing. The decoded PCM budget is 48 MiB per program, including filtered octaves and loop data. A 16-bit recording takes two bytes a frame. A finer one takes four, or two if the program would not fit otherwise. Switching programs temporarily needs additional RAM. Each instance has 16 sample voices. Every layer of a note takes one. The two mono halves of a stereo SF2 recording share a voice when they match in everything but their side. The player accepts up to 4,096 programs, 4,096 regions and 256 regions per key.

* **SoundFont 2** reads uncompressed 16-bit and 24-bit sample planes, preset and instrument zones, velocity and key ranges, pitch correction, tuning, attenuation, pan, volume envelopes, the resonant low-pass filter, the modulation envelope, both LFOs, exclusive classes and continuous or sustain loops. It also follows a file's own rules for velocity and key, such as harder notes that sound brighter. SF3, ROM samples, rules that follow a controller and effects sends are outside this version. Levels follow the common hardware reading of attenuation, which is gentler than the written one. Filter and envelope responses can still differ from other players.
* **SFZ** reads mono and stereo PCM WAV at 8, 16, 24 or 32 bits, float32 WAV and native FLAC. Supports control default_path, note and octave offsets, global, master, group, region, includes, simple defines, key and velocity mapping, velocity crossfades, key switches, random layers, round robin across all the keys that share the takes, velocity curves, gain, level by key, pan, tuning, delay, offset, end, forward loops with crossfades, one-shots, choke groups with their fast, normal and timed endings, the amplitude, filter and pitch envelopes, vibrato, filter and volume LFOs, and one filter per region: low-pass, high-pass or band-pass with resonance, keyboard and velocity tracking. Audio and includes have to be inside the Samples tree, or under the instrument's folder if that is somewhere else. A path may go into a folder and out of it again, also when that folder is not there. If a file is not where the instrument says, Palette looks for the last folders of its path beside the instrument and in the folders around it, so many kits that were moved, or that name a folder on another computer, still open. C4 is MIDI 60.
* **Partial SF2** or **Partial SFZ** means that some of the file could not be played and was left out, such as a sound whose sample is missing. The rest plays. Settings that Palette does not know are ignored. Conditions on controllers are read once, at the values the file starts with. Regions that wait for a key to be released or for a pedal are left silent. There is no disk streaming, scripting or external effects engine.
* A release is at least 8 ms long, a choke fades within 4 ms unless the file asks for longer, a note that makes room for a new one within 1.5 ms and a change of sound within about 17 ms, so none of them clicks.

## Explore the collection

The Gallery Notes draw on the [Mauritshuis on Vermeer](https://www.mauritshuis.nl/en/our-collection/artworks/670-girl-with-a-pearl-earring), [MoMA on Van Gogh](https://www.moma.org/audio/playlist/3/4289), [Art Institute of Chicago on Seurat](https://www.artic.edu/artworks/27992/a-sunday-on-la-grande-jatte-1884), [Louvre on Leonardo](https://www.louvre.fr/en/explore/the-palace/from-the-mona-lisa-to-the-wedding-feast-at-cana), [National Gallery on Van Eyck](https://www.nationalgallery.org.uk/paintings/catalogues/campbell-1998/the-arnolfini-portrait) and [the Met on woodcuts](https://www.metmuseum.org/perspectives/materials-and-techniques-printmaking-woodcut). The sounds, interpretations and performance tips are original.
