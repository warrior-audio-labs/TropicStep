# Tropic Step

This is Tropic Step A VCV rack plug-in dedicated to bringing African and Caribbean rhythms to drums in VCV rack. For a long while now I had wanted a sequencer that I could use to make African and Caribbean drum rhythms.When VCV Rack became accessible to blind users, I had the idea to make it, and so I did.. It is completely accessible and compatible with Rack access and should be 100% usable by blind users who are using screen readers. It was vibe coded with AI, open code specifically. I am not a software developer and I do not claim to be. And if you are a developer and feel that you can make meaningful improvements to this plugin, then feel free to submit your contributions.

An accessible 8-part Latin/African/Caribbean-inspired rhythm sequencer for VCV
Rack, built RackAccess-first in the focused-cell editing pattern: eight parts,
four pattern banks of sixteen patterns, per-step editing (enabled, ghost,
ratchet, clock division), pattern variation, mute/solo, accent, and hit
probability — every control a standard Rack widget with a clear spoken name
and real-world values.

## Using Tropic Step with VoiceOver and RackAccess

Transport and pattern controls come first in tab order: **Clock source**
(Internal/External), **BPM** (30–300, spoken in BPM), **Run**, **Run source**
(Internal/External), **Pattern bank** (Afro-Caribbean, Latin, Afro-6/8,
Custom), **Pattern** (1–16, spoken by pattern name where the bank provides
names), **Pattern length** (1–64 steps), **Variation mode** (Off, Offset,
Multiply, Offset + Multiply) with **Selected part variation amount** (percent),
**Swing** (0–60%, spoken percent), **Pattern Lock**, **Pattern Shift** with
**Pattern Shift Bars** (spoken in bars), and **Global probability** via CV
below.

**Focused step editor:** **Edit part** (1–8) chooses the part; **Edit step**
speaks the step-in-bar and bar (for example “Step 5 of bar 2”). The selected
step’s **enabled** switch, **ghost** switch, **clock division** (1x, 1/2, 1/4,
1/8), and **ratchet** (1–4) apply to that one step, with **Edit bar number**
choosing which bar of the pattern you are editing. Within-bar step buttons
(Off / On / Ghost) give quick per-step toggles for the current bar.

**Per part (1–8):** **Part N mute** and **Part N solo** switches,
**Part N accent** (percent), and **Part N hit probability** (percent). Muted
parts stay silent; solo isolates parts as usual in RackAccess terms (only
soloed, unmuted parts sound).

**Outputs:** **Part 1–8 trigger outputs**, plus **Clock output**,
**Reset output**, and **End of pattern output**.

**Inputs:** **Clock input**, **Run input**, **Reset input**, **Pattern bank CV
input**, **Pattern CV input**, per-part **accent CV** and **hit probability
CV**, **Global probability CV input**, **Ratchet CV input**, **Variation amount
CV input**, **Length CV input**, **Swing CV input**, **Randomize selected part
trigger input**, and **Pattern advance (next pattern) trigger input**.

## Controls reference

| Control | Range | Default | Spoken value |
|---|---|---|---|
| Clock source | Internal / External | Internal | label |
| BPM | 30–300 BPM | 120 BPM | BPM |
| Pattern bank | Afro-Caribbean / Latin / Afro-6/8 / Custom | Afro-Caribbean | bank name |
| Pattern | 1–16 | 1 | pattern name/number |
| Pattern length | 1–64 steps | 16 | steps |
| Variation mode | Off / Offset / Multiply / Off+Mul | Off | label |
| Swing | 0–60% | 0% | percent |
| Pattern Shift Bars | 1–64 bars | 4 bars | bars |
| Edit part | 1–8 | 1 | part number |
| Edit step | 1–64 | 1 | step-in-bar and bar |
| Selected part clock division | 1x / 1/2 / 1/4 / 1/8 | 1x | label |
| Selected part ratchet | 1–4 | 1 | count |
| Part N mute / solo | Off / On | mute Off, solo Off | On/Off |
| Part N accent | 0–100% | 100% | percent |
| Part N hit probability | 0–100% | 100% | percent |

## Ports

| Port | Type | Notes |
|---|---|---|
| Clock Input | CV in | external clock when Clock source is External |
| Run Input | CV in | external run transport |
| Reset Input | CV in | resets step position |
| Pattern Bank CV / Pattern CV | CV in | bank and pattern selection |
| Part N Accent CV / Probability CV | CV in (×8 each) | per-part modulation |
| Global Probability / Ratchet / Variation Amount / Length / Swing CV | CV in | global modulation |
| Randomize Selected Part Trigger | CV in | retriggers variation randomisation for the edited part |
| Pattern Advance Trigger | CV in | advances to the next pattern |
| Part 1–8 Trigger Outputs | CV out | one trigger output per part |
| Clock / Reset / End of Pattern Outputs | CV out | transport pulses |

## Building from source

Requirements: [VCV Rack](https://vcvrack.com/) 2.x and the
[Rack SDK](https://vcvrack.com/downloads/) for your platform, plus GNU Make and a
C++11 compiler. This plugin has no extra dependencies.

```
export RACK_DIR=/path/to/Rack-SDK
make            # build plugin.dylib / plugin.dll / plugin.so
make dist       # create dist/TropicStep-<version>-<os>-<cpu>.vcvplugin
make install    # build and install into your Rack user plugins folder
```

On Windows, build inside MSYS2 (mingw64 shell) with the Windows Rack SDK.
GitHub Actions builds all four packages (macOS x64 and ARM64, Windows x64,
Linux x64) on every push; pushing a tag such as `v2.0.0` publishes them as a
GitHub Release (the tag must match the version in `plugin.json`).

## Installation

Manual install: unzip the `.vcvplugin` package into Rack’s user plugins folder
(`Documents/Rack2/plugins-mac-arm64/` on macOS ARM64, `plugins-win-x64/` on
Windows, `plugins-lin-x64/` on Linux), then restart Rack. Or use `make install`
when building from source.

## Licence

Tropic Step is free software under the **GNU General Public License v3.0 or
later** (see the `LICENSE` file). Original implementation; no third-party code
or content is included.
