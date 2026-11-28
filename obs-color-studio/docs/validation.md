# Validation gates

Current evidence: see build/test output. Compilation does not validate GPU output.

Before calling the prototype color-correct, compare bypass and forced GPU pass
using deterministic gray/color ramps, saturated patches, near-black values and
transparent edges. Test both opaque and partially transparent sources. Target:
maximum one 8-bit code-value difference for a neutral forced pass, unchanged
alpha, exact bypass. Check RGB primaries and full/video-range source decoding.

Test SDR output with SRGB and SRGB_16F sources. Extended/HDR input must bypass.
Validate shader creation in OBS logs. Test source resize, removal, multiple
instances, scene switching and repeated filter creation/destruction.

Performance protocol: fixed 1080p25 scene, warm up 30 seconds, capture 60 seconds
with bypass, forced identity and later full processing. Repeat for 1 and 3
instances. Record GPU model, driver, OBS version, resolution, render-time p50/p95,
rendering-lag frames and GPU load. OBS total render time is not isolated plugin
GPU time; use timestamp queries/profiling for that measurement. Provisional
target: <=1 ms GPU time per full instance on the RTX 2060, zero added rendering
lag under the reference workload. Not a guarantee on unspecified hardware.

Also test Intel integrated and AMD hardware before defining minimum requirements.
Check editor at 100/150/200% scaling, resize and keyboard-only operation.
Before/after, mask guides and scopes must not alter program output.

Pending: live OBS shader/output verification, timing measurements, vendor matrix.
