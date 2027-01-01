<div align="center">

# 🥁 DrumGroover

**A drum groove generator and TR-808 / TR-909 style drum synth, as a VST3 plugin.**

![Version](https://img.shields.io/badge/version-0.9.0%20beta-orange.svg)
![Platform](https://img.shields.io/badge/platform-Windows%2011-blue.svg)
![Format](https://img.shields.io/badge/format-VST3-green.svg)
![License](https://img.shields.io/badge/license-MIT-lightgrey.svg)

Built with [iPlug2](https://github.com/iPlug2/iPlug2)

</div>

It is a groove generator. A drum loop is made of several parts: a verse, a chorus, a turnaround, breaks, an intro and an outro.

It is a sequencer. You arrange the song parts in order.

It is a randomizer. You can randomize every instrument.

It is a drum VST. The 808 engine is a TR-808 clone based on the circuit of the [Yocto V2.0](https://github.com/e-licktronic/Yocto-V2.0) hardware clone, the 909 engine a TR-909 clone based on the circuit of the [Nava](https://github.com/e-licktronic/Nava-v1.0).

And it plays nice with your DAW. Export the song or single parts as MIDI, or drag them straight into your project.

 ⚠️ **Beta (first beta release).** Feature complete; bugs are still possible. VST3 only: Windows 11, 64 bit, and macOS (untested in a DAW); see [Status](#-status).

## 📸 Preview

| Note Editor | Song Generator |
| :---: | :---: |
| ![Note Editor](img/dg_note_editor.png) | ![Song Generator](img/dg_song_generator.png) |

| Mixer | Drum Engine |
| :---: | :---: |
| ![Mixer](img/dg_mixer.png) | ![Drum Engine](img/dg_drum_engine.png) |

## 🔊 Sound examples

| Engine | Listen |
| :--- | :--- |
| 808 | https://haizytiles.reinerstilesets.de/audio/example_808.mp3 |
| 909 | https://haizytiles.reinerstilesets.de/audio/example_909.mp3 |
| Lo-Fi | https://haizytiles.reinerstilesets.de/audio/example_lofi.mp3 |

## 🎛️ What it does

- **Groove generator.** Six instrument groups plus custom percussion, each with knobs for density, variation and grid. Turn a knob and the pattern regenerates; 🎲 rerolls it.
- **Edit by hand.** Click, paint and drag notes in the note editor. A group you edit is locked, so rerolling leaves it alone.
- **Blocks and timeline.** Verse, chorus, bridge, breaks, fills, intro and outro. The song generator arranges them into a full song, or you drag them onto the timeline yourself.
- **Plays with your DAW.** Follows the host transport and tempo, or plays on its own. MIDI notes play the kit.
- **Three sound engines.** A TR-808 clone based on the Yocto V2.0 circuit, a TR-909 clone based on the Nava circuit, and a simpler Lo-Fi engine.
- **Mixer.** Faders, pan, effects, reverb and delay, a master limiter, and auto gain.
- **MIDI export.** Export the song or single blocks as `.mid`, or drag them into your DAW.
- **Everything is saved in your project.**

<details>
<summary><b>All the details</b></summary>

- **Groove generator.** Six instrument groups (kick, snare, hi-hat, ride, toms, cymbals) plus extra percussion on custom tracks (high conga, claves, hand clap, maracas, cowbell, PC-2, 909 hand clap, 909 floor tom 3). Each group has its own knobs: *Subdiv* sets the grid the pattern is generated on, from 8th notes up to 64ths, *Dens* decides how many of the steps get a hit, and *Var* is the chance of an alternate articulation such as a rim shot, an open hi-hat or a ride bell. The snare also has *Ghost* for quiet notes between the main hits. The pattern regenerates while you turn a knob, and the 🎲 button rerolls a group with a new random seed. Every instrument has its own phrase length, so kick, hi-hat and percussion can loop against each other.
- **Edit by hand.** Click, paint, select and drag notes in the note editor, edit velocities in their own lane, copy and paste, and mark ranges that play triplets instead of straight notes. A group you edit by hand is locked, so rerolling and the knobs leave it alone until you hand it back.
- **Blocks and timeline.** Patterns live in blocks: verse, chorus, bridge, breaks, fills, intro and outro. Every block has its own length, feel (straight, swing or half-time), knob values and an optional turnaround fill every N bars. The song generator arranges your blocks into a complete structure such as 12 bar, AABA, ABAB, ABCABC or standard pop, or you drag the blocks onto the timeline yourself. Every clip shows a preview of its notes, and you can set a loop range.
- **Song export.** *808 Export* and *909 Export* (Edit → Preferences) choose per engine what a DAW export plays: *Cached* (default) is the same samples as the playback, *Live* computes that engine anew, so every hit is new. The 909 is slow that way: up to several seconds per hit.
- **Playback.** The plugin follows your DAW's transport and takes the tempo from it. It also has its own Play button. Edits are picked up while it plays. MIDI notes sent to the plugin play the matching instrument, so you can play the kit from a keyboard.
- **Three sound engines.**
  - *808*: the drum voices are models of the TR-808 circuits, based on the [Yocto V2.0](https://github.com/e-licktronic/Yocto-V2.0), simulated in NGSpice ([yocto_tr808_ngspice](https://github.com/ReinerBforartists/yocto_tr808_ngspice)) and calibrated against recordings of the Yocto 2. Kick, snare, rim shot, claves, hand clap, maracas, toms and congas, cowbell, PC-2 percussion, hi-hat, ride and cymbals. Every instrument has the knobs of its circuit (tone, decay, level and so on), some have a morph pad that blends between four presets, and the hi-hat, ride and cymbals play one of several cached variants, picked at random, so repeated hits do not sound identical.
  - *909*: a TR-909 clone based on the circuit of the [Nava](https://github.com/e-licktronic/Nava-v1.0), with instrument accent and Total Accent. Hi-hat, crash and ride play generated 6 bit data through the circuit (see [909 hi-hat and cymbal data](#909-hi-hat-and-cymbal-data)).
  - *Lo-Fi*: a simpler synthesis engine without circuit controls.
- **Mixer.** One channel per instrument with fader, pan, mute and solo, a level meter and four effect slots (EQ, compressor, saturation, transient shaper or limiter). Reverb and delay buses with a send per channel, a kit gain, and a master with EQ and look-ahead limiter. *Auto gain* plays the song and sets the faders so the peaks land on a target level. Mixer presets save the whole mixer.
- **MIDI export.** Export the song as one `.mid` file, or every block as its own file. Or drag a clip or block from the timeline directly into your DAW's playlist.
- **Project state.** Patterns, song, sound settings and mixer are saved inside the host project. You can also save and load the project as a separate `.json` file.

</details>

## 💡 How it came about

It started as a small HTML tool that randomized drum patterns for Superior Drummer. Then it became a VST plugin. Since there was a plugin anyway, I put a drum kit on top of it: a TR-808 clone based on the circuit of the Yocto V2.0. I simulated the circuit in NGSpice, tuned it against recordings of the Yocto 2, and rebuilt it in C++. The NGSpice simulation is published as its own repository, [yocto_tr808_ngspice](https://github.com/ReinerBforartists/yocto_tr808_ngspice): the full circuit as one self-contained netlist, with example renders. It is the reference the C++ voices are checked against. In the 808, everything runs in real time except the hi-hat, ride and cymbals, which were too slow; they are rendered ahead of time and played from a cache.

The 909 followed the same way: a TR-909 clone based on the circuit of the Nava, simulated in NGSpice and rebuilt in C++. Its NGSpice simulation has its own repository as well, [nava_tr909_ngspice](https://github.com/ReinerBforartists/nava_tr909_ngspice): the whole machine as one netlist, plus one netlist per voice. Computing this circuit is too slow for real time, so the bass drum, snare, toms, hand clap, hi-hats, crash and ride are rendered ahead of time and played from a cache; the rim shot is computed live.

## 📋 Requirements

- Windows 11, 64 bit, and a VST3 host. Windows 10 is not supported. Or macOS 10.15 or later (Intel or Apple Silicon); see [Status](#-status).
- On Windows the Microsoft Edge WebView2 Runtime (included with Windows 11; if it is missing, the plugin says so and offers the download page). The user interface is a web page shown in a WebView2 control; it is compiled into the plugin DLL, so no files besides the `.vst3` are needed.
- A CPU with AVX2 is not required. A build with `-DDGG_AVX2=ON` is faster at baking.

## 💾 Installation

Download the zip for your system from the [Releases](https://github.com/ReinerBforartists/Drumgroover/releases) page and unpack it.

**Windows**

1. Copy `DrumGroover.vst3` to `C:\Program Files\Common Files\VST3` (needs administrator rights).
2. Start the DAW, or let it rescan its VST3 plugins.

**macOS**

1. Copy `DrumGroover.vst3` to `~/Library/Audio/Plug-Ins/VST3`.
2. The plugin is not notarised by Apple, so remove the quarantine mark once:

   ```bash
   xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/VST3/DrumGroover.vst3
   ```

3. Start the DAW, or let it rescan its VST3 plugins.

To update, close the DAW and replace the old `DrumGroover.vst3`.

## 🚀 First start

Hi-hat, ride and cymbal sounds are rendered once and cached in `%APPDATA%\DrumGroover\Cache` (macOS: `~/Library/Application Support/DrumGroover/Cache`). The first start shows a short "Preparing the sound cache" dialog. On a recent desktop CPU this takes a few seconds. The cache size limit is set in the Drum Engine tab (Cache panel).

## 🔨 Building from source

DrumGroover is built with [iPlug2](https://github.com/iPlug2/iPlug2), which CMake downloads on the first configure (unmodified, pinned to the revision DrumGroover is built against, kept out of this repository). Everything that differs from stock iPlug2 lives in this repository (`source/platform/DggWebView_win.cpp`, replacing iPlug2's Windows WebView backend via `CMakeLists.txt`).

```bash
git clone https://github.com/ReinerBforartists/Drumgroover
cd Drumgroover
```

git must be installed; the first `cmake` run needs a network connection to fetch iPlug2 into `iPlug2/`.

Get the VST3 SDK for iPlug2 as described in iPlug2's documentation (`iPlug2/Dependencies/IPlug/download-iplug-sdks.sh`, or place the SDK in `iPlug2/Dependencies/IPlug/VST3_SDK`). Then, with Visual Studio 2022 and CMake 3.16 or newer:

```bash
mkdir build
cd build
cmake -G "Visual Studio 17 2022" -A x64 ..
cmake --build . --config Release
```

The first configure downloads the WebView2 SDK and WIL (header only), so it needs internet access.

### Profile-guided build (optional)

Sound baking gets about 4 % faster with identical output. All commands run in `build/`; `cmake` remembers the option, so set it back to `OFF` for a normal build.

1. Instrumented build:

   ```bash
   cmake -DDGG_PGO=INSTRUMENT ..
   cmake --build . --config Release
   ```

2. The instrumented plugin needs `pgort140.dll` (in the Visual Studio folder `VC\Tools\MSVC\<version>\bin\Hostx64\x64`). Copy it next to the `DrumGroover.vst3` DLL that your host loads (folder `Contents\x86_64-win` of the plugin bundle; the build deploys a copy to `%LOCALAPPDATA%\Programs\Common\VST3`). If the host still cannot load the plugin, add that Visual Studio folder to `PATH` before starting the host.
3. Training run. Code that is not executed here is optimised for size and can end up slower, so use as much of the plugin as possible: open it in the host, press **Clear Default Cache** in the Drum Engine tab and wait until all sounds are baked again; then play every instrument of every engine (including accents, edited controls and the mixer effects). Close the host normally: the counts are written to `build/pgo/*.pgc` when the plugin is unloaded. The instrumented plugin is noticeably slower.
4. Optimised build:

   ```bash
   cmake -DDGG_PGO=OPTIMIZE ..
   cmake --build . --config Release
   ```

   The link step reports how many functions were covered by the profile. Remove the copied `pgort140.dll` afterwards. After changes to the DSP code, repeat all steps.

The web view's developer tools (right-click, Inspect) are off by default; switch them on with Edit > Preferences > Developer Tools.

During development you can point the plugin to the web files on disk instead of the embedded copy: set the environment variable `DGG_WEB_ROOT` to the `resources/web` folder, then JavaScript, CSS and HTML changes take effect without a rebuild.

## 📁 Repository layout

| Path | Content |
| --- | --- |
| `source/` | Plugin class (`DrumGroover.cpp/.h`), schedulers, groove generator, MIDI export |
| `source/dsp/` | Drum voices, mixer and the sound cache |
| `source/platform/` | Windows WebView2 backend, macOS file dialogs |
| `resources/web/` | The user interface (HTML, CSS, JavaScript) |
| `cmake/` | Build helper that embeds the web files into the DLL |
| `iPlug2/` | iPlug2 framework (fetched by CMake, not part of the repository) |

The NGSpice simulation of the circuit that the 808 engine is based on is not part of this repository. It lives in [yocto_tr808_ngspice](https://github.com/ReinerBforartists/yocto_tr808_ngspice) (one netlist, a script that converts the simulation output to WAV, and example renders). You do not need it to build or use the plugin; it is the physical reference for the voice models in `source/dsp/` and the place to look if you want to see or change the circuit itself.

The NGSpice simulation behind the 909 engine has its own repository as well: [nava_tr909_ngspice](https://github.com/ReinerBforartists/nava_tr909_ngspice) (the whole machine as one netlist, one netlist per voice, a script that converts the simulation output to WAV, and example renders). The same applies: you do not need it to build or use the plugin.

## 🧪 Status

- Windows 11 VST3: built and used. Beta, feature complete.
- macOS VST3 (Intel and Apple Silicon, macOS 10.15 or later): built by GitHub Actions, where it passes pluginval, makes sound and loads its interface. **Nobody has used it in a DAW yet**, the author has no Mac. Dragging clips or blocks out of the plugin is tested there with a simulated mouse onto a test window, not with a DAW; if your DAW does not take the drop, use the MIDI export.
- No other plugin formats. Tested with the DAW the author uses; other DAWs should work but haven't been tried.
- Bug reports and test results from other DAWs are welcome.

## 🙏 Credits

- [Yocto V2.0](https://github.com/e-licktronic/Yocto-V2.0) by e-licktronic: the 808 engine is based on its circuit and tuned against recordings of the Yocto 2. No Yocto files are part of this repository.
- [yocto_tr808_ngspice](https://github.com/ReinerBforartists/yocto_tr808_ngspice): the NGSpice simulation of that circuit, published as a separate repository (MIT).
- [iPlug2](https://github.com/iPlug2/iPlug2) by Oliver Larkin and contributors: the plugin framework (WDL license / MIT, see the framework's own license files).
- [nlohmann/json](https://github.com/nlohmann/json): JSON parsing (MIT, comes with iPlug2).
- Microsoft Edge WebView2 SDK and WIL: the web view the user interface runs in.
- Steinberg VST3 SDK (MIT).
- [Nava](https://github.com/e-licktronic/Nava-v1.0) by e-licktronic: the 909 engine is based on its circuit. No Nava files are part of this repository.
- [nava_tr909_ngspice](https://github.com/ReinerBforartists/nava_tr909_ngspice): the NGSpice simulation of that circuit, published as a separate repository (MIT).

All third-party components keep their own licenses.

### 909 hi-hat and cymbal data

The original machine plays its hi-hat, crash and ride voices from a ROM. Roland's ROM data and recordings of it are **not** used.

- **Closed and open hi-hat:** generated by `synth_cymbals.py` from random partials and noise, shaped to coarse measurements (band levels over time) of a TR-909; no recording in the data.
- **Crash:** shaped from ["Paiste 2002 18" Crash Harder Hit"](https://freesound.org/s/277175/) by stuntstudio, [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/). Changed: resampled, reshaped in level and spectrum, reduced to 6 bit.
- **Ride:** shaped from a mix of the crash recording above (stuntstudio, CC BY 3.0) and ["new ride bell"](https://freesound.org/s/112500/) by cdiupe, [CC0](https://creativecommons.org/publicdomain/zero/1.0/). Changed: retuned, mixed, reshaped in level and spectrum, reduced to 6 bit.

## 📜 License

DrumGroover is released under the [MIT License](LICENSE).
