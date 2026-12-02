# Product

<!-- impeccable:product-schema 1 -->

## Platform

web

(Note: the shipped product is a native desktop audio plugin built with JUCE — VST3, AU and Standalone on Windows and macOS. Design concepts are explored as HTML mockups first, then implemented in JUCE `Graphics`. The plugin window lives inside a DAW host window.)

## Users

Primary user today: the author, a music producer working in FL Studio, mastering their own tracks (rap/trap and other styles) on the master bus. Later audience: other producers, beatmakers and mixing/mastering engineers once ravenn is sold or distributed.

## Product Purpose

ravenn is an all-in-one mastering plugin: one instance on the master bus replaces a whole mastering chain (color, dynamics, stereo, spectral balance, limiting, metering). Success means a loud, clean, competitive master quickly, without needing a stack of third-party plugins, and the confidence that nothing was damaged.

## Positioning

- All-in-one: color (TALON, WINGS, BASS DEPTH, saturation, analog rack, LIQUID), dynamics (punch, OTT, glue, multiband, dynamic EQ), stereo, spectral balance, de-esser, clipper and true-peak limiter in one plugin.
- An AUTO MASTER that listens, sets every module toward a loudness target without destroying the track, and shows exactly what it changed (with AUTO STEM, MATCH REFERENCE and A/B/C/D comparison).
- Its own sound: TALON (even-harmonic bite) and WINGS (side opening with unmasking) were calibrated by black-box listening to the author's licensed MONSTER plugin.
- A strong visual identity people recognise immediately and want to open.

## Operating Context

Used inside a DAW (FL Studio first; also Logic, Ableton, etc.), usually on the master bus at the end of a project, on laptop and desktop screens. Two equally common modes: a fast master (AUTO MASTER, a few moves, export) and a deeper session sculpting module by module with references and A/B/C/D slots. Sessions can be long; the window sits next to the DAW's mixer.

## Capabilities and Constraints

- About 200 automatable parameters; presets in `.rvn` format; 8 UI languages (EN, FR, DE, JA, ZH, PT, ES, NL); full undo/redo; per-section reset.
- Real-time audio: the UI must never cost noticeable CPU; animation must be cheap and pausable.
- Window must adapt to the screen and never take the full screen on a laptop (e.g. MacBook); resizable, fixed aspect ratio.
- Validated architecture (from the author): a main "sanctuary" screen with one large INTENSITY dial plus essential controls, advanced modules in drawers that slide over the scene; subtle, discreet motion.

## Brand Commitments

- Name: ravenn (raven identity; logo is the author's raven tattoo, `assets/raven.png`; cover art `assets/cover.jpg`).
- Typeface provided by the author: Aldine (`assets/aldine.otf`), used for all text.
- The author's own visual references (monumental perspective corridors, black and white marble, mirror floors, mist, light from above, angel wings, a touch of viscous black glossy "venom" matter). Freakshow-Industries-style playful hardware was explicitly rejected as not serious enough.
- Licensed textures on hand (CC0): ambientCG Marble016 / Marble021, Poly Haven concrete_wall_008.

## Evidence on Hand

No testimonials, customers, reviews or press yet; none may be invented. Real assets: raven logo, cover art, Aldine font, CC0 textures, the plugin itself (releases on GitHub).

## Product Principles

1. The sound comes first: the interface must never make the audio worse or slower.
2. Fast by default, deep on demand: the essentials are one glance away, everything else is one gesture away.
3. Show what the automation did: nothing changes without the user being able to see and undo it.
4. One instance, one chain: never force the user to reach for another plugin.
5. Identity people remember: ravenn should look like no other mastering plugin.
