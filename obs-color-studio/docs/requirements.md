# Product specification

Status: agreed scope, 2026-09-26. Working name: Color Studio.

## Audience and priorities

Corporate livestream operators correcting webcams. Primary workload: 1920x1080
at 25 fps. Familiar Lumetri terminology and workflow matter more than numerical
equivalence with Premiere. Windows SDR/Rec.709 first. Premiere on the user's Mac
can be used later for workflow comparisons.

Order: Basic Correction, Curves, HSL Secondary, Vignette.
Basic includes temperature, tint, exposure, contrast, highlights, shadows,
whites, blacks, saturation and input LUT. Curves include RGB/master and hue
relationships. Secondary includes HSL selection, feathering, inversion, mask
preview and local correction. Vignette includes amount, midpoint, roundness,
feather. Each section has enable/reset controls.

## Editing

One filter with one editor, numeric input, fine keyboard adjustment, gesture
undo/redo, versioned presets, and Cancel restoring the state at editor opening.
Before/after includes a toggle and draggable divider in the editor only by
default. Comparison and mask guides must never leak into the live program feed.
Explicit OBS filter bypass is a separate program-output action.

One manual ellipse, rectangle or polygon mask per instance, normalized image
coordinates, feather and inversion. The geometric mask limits the final effect;
HSL selection additionally limits Secondary. No tracking in v1. Multiple filter
instances allow independent regions. Mask editing uses the input image.

## Architecture

Keep parameter snapshots independent from Qt and rendering. GUI commits coherent
snapshots; the render thread owns graphics resources. Use versioned serialization
with migrations and reject unsupported newer versions without overwriting files.
Processing order: input conversion/LUT, Basic, Curves, Secondary, Vignette, global
geometric mask and strength blend against input, output conversion.

Use floating-point intermediates where necessary, preserve premultiplied alpha,
and explicitly negotiate OBS color spaces. Do not interpret limited-range camera
YUV as RGB: OBS performs source decoding. HDR input passes through until supported.
No full-frame CPU readback in the normal program render path. Preview/scopes have
separate bounded refresh rates. Identity settings use OBS bypass.

## Milestones

1. Neutral render prototype, hardware inventory, color/performance test protocol.
2. Basic Correction and first unified editor with presets and undo/redo.
3. Curves, editor comparison, manual geometric masks.
4. HSL Secondary and Vignette; integrated correctness/performance qualification.
5. Windows installer, upgrade tests, beta on multiple GPU vendors.

Backlog: HDR, macOS, tracking, Creative, wheels, scopes, automatic matching.

## Reference hardware

Observed 2026-09-26: NVIDIA GeForce RTX 2060, driver 32.0.16.1047,
OBS 32.2.2. Two virtual display adapters also present. WMI AdapterRAM is not used
as a trustworthy VRAM measurement. No performance result has been measured yet.
