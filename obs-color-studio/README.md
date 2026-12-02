# ColorStudio 1.0 for OBS

Independent Lumetri-inspired SDR grading plugin for OBS Studio.

Choose **Open Color Studio** in the filter properties. The editor shows the
graded SDR preview while the source is being rendered. Drag the **Before/After**
divider sideways to compare the source on the left against the result on the
right. Toggle **Before/After** off to view the result across the full preview.
Drag the divider between the preview and the grading controls to resize the panels.

The **Basic Correction** tab in Color Studio offers temperature, tint, exposure, contrast, highlights, shadows, whites,
blacks and saturation, each with a slider and a numeric field. A drag is one
undoable edit. **OK** saves changes and **Cancel** restores the saved settings.
The checkbox bypasses Basic Correction while retaining its values.

In the **Curves** tab, select **Neutral**, **Red**, **Green**, or **Blue**.
Click the curve graph to add a point, drag a point to adjust it, and
right-click a point to remove it. The filled histogram shows the active curve’s
input. The dashed histogram shows where that curve maps those tones and moves
as you drag. Hover over the preview to locate a tone on the curve. Turn on
**Show tone range on image** to isolate matching areas in the graded preview
while hovering over the graph. **Shadow**, **Midtone**, and **Highlight**
each add one editable point to every RGB channel. Select a pipette and click
a neutral patch in the preview. The preview shows the image after Basic
Correction while sampling. A new sample with the same pipette replaces its
three points. Curves run after Input LUT and Basic Correction.

The **Hue Curves** tab provides **Hue vs Sat**, **Hue vs Hue**, and
**Hue vs Luma**. The spectrum labels the input hue. The center line is neutral.
Click the graph to adjust a hue and drag the neighboring points to change
the affected range. Hue Curves run after RGB Curves and work with
Before/After, undo/redo, and presets.

Choose **Pick Hue** in Hue Curves and click a color in the preview to add
or locate a control point on the selected curve. The pipette samples after
RGB Curves and before Hue Curves. Drag the marked point to adjust the hue.

The **Mask** tab limits grading to one manual rectangle, ellipse, or polygon.
Choose a shape and select **Draw Mask**. Drag the rectangle or ellipse on the
input preview, or click the polygon corners and select **Finish Polygon**.
Use **Feather** for a soft boundary and **Invert Mask** to grade the outside.
The outline is an editor guide. The mask blends the complete grade against
the source after all enabled correction stages.

In **HSL Secondary**, select **Pick Color** to set initial hue, saturation,
and lightness ranges from the preview. Fine-tune each range using its
colored bands and drag the handles to resize them. The checkboxes bypass
individual ranges, and the numeric ranges are available when needed. Hue
wraps through red. **Show Mask** displays the combined HSL and geometric
selection in **Color / Gray** or **Black / White** within the editor.
HSL Secondary starts with the full graded view. Editing a correction closes the mask view. Use **Feather** and **Invert Selection** to refine it,
then grade the selection under **Local Correction**. **One Wheel** shows the
midtone wheel. **Three Wheels** also shows shadows and highlights. Switching
views keeps the grade. Drag a wheel to tint its range, or click its center
to reset its tint.
The vertical sliders adjust exposure for each range. **Lightness** and the
five horizontal sliders (**Temperature**, **Tint**, **Contrast**, **Sharpen**,
and **Saturation**) apply to the entire HSL selection. **Saturation** is
neutral at 100.

In **Vignette**, use **Amount** to darken or brighten the edges, **Midpoint**
to set how far the effect reaches toward the center, **Roundness** to shape
it, and **Feather** to soften its transition. A geometric mask can constrain
the vignette along with the rest of the grade.

Use **Load Preset** and **Save Preset** to reuse grading and mask settings. Existing presets open with neutral curves.
A loaded preset is one undoable edit. Presets and scenes embed the Input LUT
so they can be opened without the original file.

**Input LUT** accepts standalone 3D `.cube` files from 2 to 65 samples per
axis. The LUT receives display-encoded sRGB and runs before the nine Basic
Correction controls. The output of the LUT is limited to the SDR range.
Color Studio uses normal bypass for neutral settings and passes through
extended Rec.709 input.
See [requirements](docs/requirements.md) and [validation](docs/validation.md).

Windows build: run scripts/build-windows.ps1 with Qt 6 Widgets available.
Supply -DependencyRoot if the local OBS and Qt dependencies live outside the
workspace default. The packaged files are under dist/.


To package the Windows x64 installer, run `scripts/package-windows.ps1`
with Inno Setup 6. The setup executable is written to `dist/`. It detects
the installed OBS Studio directory and lets the user choose another
directory for a portable installation. Close OBS before installing an
update, then launch OBS and add **ColorStudio 1.0** as an effect
filter.

Run `scripts/package-windows.ps1 -Trial` to build the separate seven-day
installer. The trial starts the first time the editor opens. Its start time
is stored locally per Windows user. OBS sessions already open at the
deadline keep grading until OBS restarts. Installing the full version
preserves the filter instances, saved grades and presets.
