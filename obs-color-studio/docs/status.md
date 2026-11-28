# RGB Curves status - 2026-11-28

The unified editor adds a Curves tab with master and individual RGB curves,
a section bypass, and Shadow, Midtone and Highlight pipettes. Pipettes sample
the image after Input LUT and Basic Correction. Each action uses the editor
history and can be written to the scene or a version 2 preset. Version 1
presets load with neutral curves.

The GPU and Qt test harness covers section bypass, graph settings round-trip,
processing order and grouped pipette undo, including sampling with an
existing non-neutral curve.

# Unified editor status - 2026-11-28

The Open Color Studio button opens a Qt dialog for Basic Correction. Values
can be adjusted using sliders or number fields. The dialog supports gesture
undo/redo, reset, section bypass, and save or cancel. Draft grading is live
and stored in the scene only when accepted. The preview uses the existing GPU
filter input while an active SDR source renders and reads back only a bounded
thumbnail.

The Windows libobs test exercises the actual OBS properties callback and Qt
dialog, including preview pixels, output parity, gesture history, and cancel
and commit on both SDR paths. Input LUT and stored presets are still pending.

# Basic Correction status - 2026-11-28

Nine SDR grading controls are available in standard OBS filter properties.
The group supports bypass and slider reset. The shader grades straight RGB
in linear light and restores premultiplied alpha before output. Neutral
settings and extended Rec.709 inputs bypass grading. Scene settings from the
neutral prototype use neutral defaults for all new controls.

Windows render tests cover individual controls, +1 EV exposure in linear
light, alpha, group bypass, reset, and stacked exposure at 1080p. Input LUT,
the unified editor with presets and undo/redo, visual validation in OBS,
and GPU timing are pending.

# Prototype status - 2026-09-26

Requirements and validation protocol recorded. Independent C++17 module builds
with MSVC 19.37 and the local OBS 32.0.4 headers against obs.lib. Host OBS is
32.2.2. Build and CMake install-to-dist succeeded.

Implemented: unique filter ID, neutral bypass, forced identity GPU pass, source
color-space negotiation, HDR/unsupported-space bypass, alpha-preserving shader,
graphics-resource lifecycle, atomic diagnostic setting. No color controls yet.

System installation succeeded after UAC approval. The render harness loads the
module into isolated libobs 32.2.2 using D3D11 on the RTX 2060, without changing
the user's OBS scenes. It caught and fixed an effect entry-point parameter bug
that the C++ compiler could not detect.

Automated result: 18 comparisons passed with maximum RGB and alpha errors of
zero. Coverage: 256x16 and 1920x1080 fixtures, SRGB and SRGB_16F paths, bypass,
forced identity processing, and three stacked filters. Extended-709 tests verify
bypass of a synthetic SDR-range fixture labelled as extended; they do NOT
validate HDR grading or HDR display accuracy. The harness checks nonempty black
and white endpoints and tests transparent and partially transparent pixels.

Run scripts/test-render-windows.ps1 after scripts/build-windows.ps1. OBS emits a
warning about optional libobs-winrt loading in this standalone harness; D3D11
rendering and all comparisons complete successfully. No LOG_ERROR was reported.

Still pending: GPU timing baseline, lifecycle/resize stress, other GPU vendors,
visual validation in the OBS UI, and Basic Correction. The prototype still has
no grading controls and is not approved for live production.
