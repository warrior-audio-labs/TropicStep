# Tropic Step - Memory Writes

## 2026-12-07 - v1 scaffold/build started
- Created separate plugin project `TropicStep` (Warrior Audio Labs) at `/Users/studiomac/Documents/open code projects/Tropic Step/`.
- v1 module implemented (compiles clean with Rack 2 SDK): 8 trigger outputs (Part 1-8), per-part mute/solo/accent/hit probability, internal/external clock, BPM, run button, run source, clock/run/reset inputs, pattern bank/pattern selectors with CV inputs (0-10V snapped), pattern length 1-64, swing, simple variation modes (Off/Offset/Multiply/Offset+Multiply), 3 preset banks + 1 custom bank, JSON save/load for custom pattern and run state.
- RackAccess-first layout/groups: Transport, Pattern/Variation, Inputs, Part rows (Mute/Solo/Accent/Probability/Output) contiguous.
- Current limitation: custom pattern editing UI is minimal (stored in JSON; no full on-panel step editor yet). Preset banks are starter examples inspired by Latin/African/Caribbean feels (not copied from NE).
- Build verified: `make -j4 RACK_DIR="$HOME/Rack-SDK"` (normal macOS SDK libc++ warning only). No test build made.
- Added selected-step editor for custom pattern: Edit part, Edit step, Step enabled (writes to custom pattern; switches to Custom bank on edit) + context menu clear/copy actions.
- Changed Variation amount to per-part (stored per Part 1-8) using the shared Edit part selector; selected part variation amount is shown/edited by Variation amount control and saved in JSON.
- Expanded preset pattern content to 18 named starter patterns across 3 banks (Afro-Caribbean foundations, Latin dance, Afro/Caribbean dance) plus Custom bank.
- Improved variation quality: Offset mode now uses per-part offset factors; Multiply/Offset+Multiply uses euclidean-style density blending against the base pattern for more musical results.
- Added "Copy current pattern to custom (editable)" context menu action.
- Added per-part selected-editor performance controls: Clock division (1x,1/2,1/4,1/8) and Ratchet (1-4), stored per part and saved in JSON.
- Added utility outputs: Clock output, Reset output, End of pattern output.
- Added context menu Export/Import module config JSON.
- Mutes/solos/accents/probability intentionally not CV'd per user direction.
- Added per-part Accent CV inputs and Hit Probability CV inputs (additive 0-10V => 0-1, clamped). Mutes/Solos remain not CV'd per user decision.
- Seeded RNG with random::u32() for per-instance variation.
- Import/load now resets transient playback/ratchet state and clamps currentStep to length.
- Added Play position readout/jump param (Pattern/Bank/utility row) for accessible playback position feedback and step jump; wired into reset/load/process.
- Rebuilt/packaged updated no-build-number test build after post-build code changes.
- Fixed Play position being set every process frame (now only updates when changed) to avoid constant screen-reader chatter.
- Removed Play position control entirely (it caused/risks screen-reader chatter and was not useful for the user).
- Expanded preset patterns to 32-step authored phrases (bar 1 + varied bar 2) and wrapped preset playback at 32 steps so lengths >16 are not silent and 64-step playback uses a varied 2-bar phrase (not a single 1-bar x4 loop).
- Converted preset patterns to full 64-step patterns (steps 1-32 main phrase, steps 33-64 varied phrase) per user request.
- 2026-12-09 Pattern Shift/Lock + generative CV pass implemented (research session decision record): Pattern Shift creates a completely new randomized custom pattern (all 8 parts, 25% density, ghosts off) every Bars x 16 fired steps while unlocked, with a clean counter (counts only while Shift On and unlocked, resets on enable/Bars change/creation/module reset, freezes while locked, no playback reset on creation, undo snapshot first, saved as shiftBarCounter). Pattern Lock captures effective bank/pattern on engage (saved lockedBank/lockedPattern/lockedValid), freezes selection vs knobs/CV, blocks pattern edits/clear/randomize/cut/paste/undo/import and Rack Randomize, while navigation, variation, clock division, ratchet and other performance controls stay live; read-only Copy stays available. New appended inputs (patch-compatible enum appends): Global probability CV (multiplies existing per-part additive result), Ratchet CV (global additive +1 repeat/volt clamp 1-4), Variation amount CV (global additive at playback), Length CV (additive bipolar around knob, sampled/held per step), Swing CV (normalized additive, internal clock only), Randomize selected part trigger, Pattern advance trigger (saved offset). Panel widened 180->240 units with a new right-hand control column; tab order places triggers after Reset, Length CV after Length, Variation Amount CV after its knob, Swing CV after Swing, Lock/Shift/Bars after the Variation group, Ratchet CV after the Ratchet editor, Global Probability CV in the utility CV group. Custom patterns travel via patch JSON (dataToJson customPattern + ghost) or Export/Import module config JSON; plugin files alone do not carry patterns. Verified: clean compile, scripted enum/JSON-key checks. Not packaged/installed in this pass (user testing at end of cycle).

## 2026-12-09 — RackAccess tab-order fixes
- Editor consolidated into one contiguous focused-cell block in tab order: Edit Part, Edit Step, Selected step enabled, Selected step ghost, Edit Bar, 16 step buttons, Selected part clock division, Selected part ratchet, Ratchet CV, Randomize selected part trigger. Variation group (mode/amount/CV, Swing/CV) now tabs after the editor selectors it depends on. Pattern Bank/Pattern CVs tab immediately after their knobs; Pattern Lock/Shift/Bars tab immediately after the pattern block (with Pattern Advance trigger already adjacent at transport). Global Probability CV and utility outputs follow, then Parts 1-8 unchanged. Widget add-order only; no IDs or behaviour changed.
- Pattern selector now speaks pattern names (PatternNameQuantity reading bank pattern names, clamped to the audible pattern; underlying 0-15 param unchanged). Renames (display strings only): Selected step enabled/ghost, Pattern advance (next pattern) trigger input; BPM gained its unit. Bar step buttons announce `Part N bar N step N` dynamically.
- Panel positions unchanged (new right column already tabs top-to-bottom; main-grid rows interleave visually as before — accepted, tab order is the RackAccess authority). Compiles clean. Not packaged/installed in this pass.
- v2.1.0 (2026-12-16, owner request): added Cumbia Clasica, Cumbia Sabanera, Cumbia Sonidera pattern sets to Latin bank. Built, packaged, installed hash-verified + test-build copy. Not published to GitHub (no go-ahead requested).
- PUBLISHED 2026-12-16 (owner request): GitHub TropicStep v2.1.0 (4 assets). Live-machine copy hash-verified earlier.

## 2026-12-17 v2.1.1 (owner go-ahead: build/install/test/live/publish + Battlestation)
- Same custom-pattern overwrite risk as Tropic Raine: applyEditorToCustom/applyStepButtonsToCustom could treat unsynced load/reset state as edits and copy preset into custom. Fixed with editorSynced() guard, sync-only when unsynced, lastEditBar tracking, and onReset tracking clear + resync. No param ID/format/pattern changes.
- v2.1.1 mac-arm64 SHA256 270c833f8196d7a067f9d371bfca5bb53559f3dd898d9a82a6466625d6726b84. Clean-installed hash-verified, copied to test-builds and live machine. Published to GitHub and included in Battlestation refresh.
