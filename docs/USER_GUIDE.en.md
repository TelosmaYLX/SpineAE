# SpineAE User Guide

[简体中文](USER_GUIDE.md) | **English** · [Back to README](../README.en.md)

## Table of Contents

- [Installation & Basics](#installation--basics)
- [Viewport Guides](#viewport-guides)
- [Console](#console)
  - [Bones, Controllers & Gizmo Handles](#bones-controllers--gizmo-handles)
  - [Constraints](#constraints)
  - [Baking & Keyframe Reduction](#baking--keyframe-reduction)
  - [Animations, Skins & Shortcuts](#animations-skins--shortcuts)
- [6-Track Timeline](#6-track-timeline)
  - [Overlay Tracks & Blend Modes](#overlay-tracks--blend-modes)
- [Draw-Order Layer Splitting](#draw-order-layer-splitting)
  - [Slot Texture Replacement](#slot-texture-replacement)
- [Physics Simulation & Warmup](#physics-simulation--warmup)
- [Textures, Color Management & Frame Caching](#textures-color-management--frame-caching)
- [Updating Assets from Spine](#updating-assets-from-spine)
- [AE Collect Files & Project Media](#ae-collect-files--project-media)
- [Dialogs & Menus](#dialogs--menus)
- [Render Nodes](#render-nodes)

---

## Installation & Basics

Double-click `SpineAE-Setup.exe` and grant administrator access if Windows asks. Check the AE versions you want or click **Select all**. Use **Locate AE** at the bottom left to add a missing version. Click **Install** to install the plug-in in every selected version and overwrite any existing copy. If AE is open, save your work and restart AE. If you only have `SpineAE.aex`, follow the [manual installation instructions](../README.en.md#installing-the-plugin).

1. Open a composition and save your project, then choose **File → Import → Import Spine Animation** to select a skeleton file or folder. You can also drag one or more `.json`, `.skel`, `.bytes`, or [`.spine`](../README.en.md#supported-spine-versions) files from Explorer onto the console to create layers in the active composition (locked layers are untouched). For a multi-skeleton project, choose one skeleton or click **Import all** to create one master layer per skeleton. Each layer includes the skeleton name, as in `pair [kite]`. Media precomps default to 3 hours and master layers match the composition duration.
2. Select the Spine master layer and press `F3` to open **Effect Controls**. Use **Import / Replace** to swap files on the same layer, or click **Select Animation** to switch animations (newly imported animations loop by default).
3. Click **Open Console** on the first row or open **Window → SpineAE**.

AE’s **File → Import → File** keeps a `.spine` project as transparent data footage in the Project panel. To create an animation, open the target composition and drag the same file from Explorer onto **SpineAE**. The plug-in reuses the footage by default. When a footage viewer has focus, a drop targets the most recently used composition if its viewer is still open.

### Language & UI Scaling

- **Language**: Choose **English** or **简体中文** from the gear menu in the top-right corner of the console (restart AE to apply). Windows defaults to Simplified Chinese only when the OS language is zh-CN with codepage CP936 or UTF-8; all other environments default to English. Legacy effect controls follow the system codepage, while the console preserves original asset names.
- **UI Scaling**: Choose `80%` to `150%` from the gear menu (`100%` follows system DPI). Scaling is automatically clamped when the docked pane is too narrow and restores when widened.

### Transform & Alignment

The **Transform** group is expanded by default in Effect Controls. **Align Anchor** also sets the scale and rotation pivot:

- **Origin Center / Origin Bottom**: Aligns the skeleton origin (`root` baseline) to the composition center or bottom-center.
- **Bounds Center**: Centers the reference visual bounds in the composition.

Click **Reset Transform** at the bottom of the group to zero X/Y position and rotation, restore scale to `100%`, reset alignment to **Bounds Center**, and re-enable auto-expand bounds. Keyframed properties only write values at the current time, preserving other keys. This affects only the SpineAE effect and can be undone in one step.

---

## Viewport Guides

Select the Spine master layer and expand **View** in Effect Controls (`F3`). Only **Show Bones** is enabled by default; all five toggles can be combined freely:

| Toggle | Rendered in Composition Viewer |
| --- | --- |
| **Show Bones** | Solid for standard bones, hollow for constrained bones, crosshairs for zero-length bones. Directly clickable |
| **Show Names** | Bone labels (white text with shadow; may overlap in dense rigs); can be enabled independently |
| **Show Clipping** | Orange-red clipping outlines (visual guide only, does not alter actual clipping) |
| **Show Paths** | Cyan path attachment curves (supports open and closed paths) |
| **Show Points** | Yellow diamonds for point attachments. Directly clickable |

- All five guides render via AE Composition Viewer Gizmos without creating extra layers and never appear in final renders.
- Selecting a Spine master layer alone preserves plain layer selection (so you can duplicate or delete the layer without stealing focus to the effect). Gizmos activate when selecting the SpineAE effect in Effect Controls, toggling a guide switch, or clicking items in the Bones, Constraints, or Draw Order tabs.
- If guides do not appear, ensure AE's **Show Layer Controls** (`Ctrl+Shift+H`) is enabled. The console menu can toggle all guides at once.
- Bones follow the current pose and use their exported colors (light gray when unspecified).

### Viewport Picking

With **Show Bones** or **Show Points** enabled:

- Hover in the viewer to inspect names; click to select and reveal the item in the console.
- Selected bones appear in cyan (`#00FFFF`); hovered unselected bones highlight in white. AE's native cursor is preserved.
- `Ctrl+Click` adds/removes items; `Shift+Drag` replaces selection with a marquee; `Ctrl+Shift+Drag` toggles items inside the marquee while keeping outside items unchanged. Press `Esc` to cancel marquee drag.
- Repeatedly clicking the same spot cycles through overlapping items. Click empty space or press `Esc` to clear selection.
- Even with all guides off, selecting items in the Bones list still highlights them in the viewer.

---

## Console

- **Layer Selection & Lock**: The active layer name stays pinned below the search bar. Click that bar to lock (only the lock icon highlights); click again to unlock. While locked, you can switch layers or compositions and continue editing the locked Spine layer. Deleting the target layer or clearing its asset unlocks automatically. When unlocked, deselecting or selecting ordinary layers in the same comp keeps editing the last Spine layer.
- **Tabs & Search**: Switch between Bones, Constraints, Draw Order, Skins, Events, and Animations. Search filters only the active tab (`Esc` clears). While open, the console remembers per-layer search terms, filters, and scroll positions for each tab.
- **Hover Preview**: Hovering rows highlights them in light gray; hovering Bones or Draw Order slots temporarily highlights the corresponding bone or attachment mesh in white in the Composition Viewer without altering selection.
- **Quick File Actions**: Reload icon refreshes from disk; Folder icon replaces the skeleton file. The gear menu exposes import, texture report, guide toggles, and clear animation (all undoable).

### Bones, Controllers & Gizmo Handles

- **Bone Tree**: Expanded by default; searching expands matching branches and restores previous collapse state when cleared. Crosshair icons mark zero-length bones and bars mark bones with length, tinted by their exported colors. Filter buttons let you view **Points**, **Controlled**, or **Baked** items; click the active filter again to return to the full tree.
- **Creating & Unbinding Controllers**:
  - Multi-select bones (`Ctrl` / `Shift`) and click **Create Controller** to bind in **Additive** mode (or right-click to choose mode). Mixed selections bind only unbound bones and ignore point attachments.
  - Click **Unbind Controller** (or right-click menu) to unbind and delete associated null layers and their keyframes (nulls still used by other bindings or acting as parents of other layers are preserved). Fully undoable in one step.
  - Each controlled bone gets one standard AE Null parented directly to the Spine master layer at its current pose—no expressions attached, free to keyframe or reparent. Effect-level **Transform** does not move controller nulls; rotate the master layer's native AE transform to move the character and controllers together.
  - Up to **32 controlled bones** per master layer. Adjust per-bone weight and mode under **Bones & Constraints** in Effect Controls: **Additive** (default) adds relative null deltas before Spine constraints & physics; **Takeover** applies the null's transform after constraints & physics (`100%` full takeover, `0%` original animation).
  - Right-side badges: light purple box = controlled by AE Null; green overlapping diamonds = baked. Click a badge to select its corresponding AE Null.
- **Bone Manipulation Gizmos**:
  - Enable **Show Bones** and select a single controlled bone. Toggle **World** vs **Local** (default) axes via the toolbar button on the right of the Bones tab.
  - Drag red/green arrows for X/Y translation, the inner square for free movement, the blue arc for rotation, red/green local squares for X/Y scale, or the solid white center dot for uniform scale (up-right enlarges, down-left shrinks).
  - Hold `Shift` after starting a drag to snap rotation to `15°` and scale to `10%`. Dragging previews the pose live (temporarily skipping physics) and writes back to the controller null once on release; press `Esc` to cancel.
  - Keyframed properties write keys at the current time; unkeyframed properties update static values. Locked layers, expression-driven properties, and separated Position dimensions cannot be dragged.

### Constraints

- **Groups & Bone Highlighting**: Constraint groups start collapsed; click **Bound** to filter only bound constraints. Hovering a constraint row highlights the driven bones in white (cyan when selected)—works without enabling **Show Bones** as long as AE's **Show Layer Controls** is on. Sliders highlight bones driven by their associated animation.
- **Batch Operations**: Supports `Ctrl`, `Shift`, and `Ctrl+A` across groups. Green link icons mark bound constraints; click an IK link to select its controller null, or click a slider/path/transform link to jump to its Effect Control parameters (also via right-click **Reveal Effect Parameter** or double-click). The **Physics** group is highlight-only; adjust wind and gravity in Effect Controls.
- **Effect Control Groups**: Each bound bone or constraint gets its own collapsible subgroup under **Bones & Constraints** using its original name, and hides automatically when unbound.
- **IK & Sliders**:
  - Binding an IK creates a controller null at the target position in **Additive** mode by default (right-click for **Takeover**). Unbinding cleans up the null using the same rules as bone controllers.
  - Spine 4.3 / 5.0 sliders default to **Additive** (`0%` keeps original progress); **Takeover** uses absolute progress (`100%` takeover ignores bone/vertex sources). Up to **12 IK** and **12 Slider** constraints per master layer.
- **Path & Transform Constraints**: Up to **8** of each type per master layer. **Weight Mode** defaults to **Relative** (multiplies authored Spine weights by the AE weight); **Absolute** applies AE weight directly even to zero-weight channels. Path position and spacing add on top of animation values using the exported units (in percent mode, `1` equals the full path length).
- **AE Mask-Driven Path Constraints**: Binding a path constraint bakes the target slot's path from the pre-bind animation (respecting **Bake AE Work Area Only** and **Auto-Simplify Baked Keyframes**), creates a matching non-clipping AE Mask (`None` mode, auto-numbered on name collision) on the master layer, and links it automatically. When baking work area only, frames outside the range fall back to the original Spine path. Edit mask keyframes freely or set **Mask** to **None** to restore the original path. Keep mask names unique for split-layer sync.

### Baking & Keyframe Reduction

- **Bake Range**: Bakes the full layer by default. Enable **Bake AE Work Area Only** in the gear menu to sample only the overlap between the AE Work Area and layer range (rebaking preserves keyframes outside that range).
- **Auto-Simplify Baked Keyframes**: Enabled by default in the gear menu. Simplifies position, rotation, and scale independently—static spans reduce to one key, holds and linear segments keep endpoints, and path/clipping bakes merge consecutive identical shapes. Disable to write every frame verbatim.
- **Bake Bones / Points**: Select bones and click **Bake Bones**, points for **Bake Points**, or both for **Bake Selected**. Writes sampled transforms into AE Nulls named `<Name> Baked` (rebaking keeps custom names). Use **Bake Inherit** toggles to choose rotation, scale, and 3D Null creation on first bake. Right-click **Select Baked Null** supports multi-selection.
- **Rebake**: Updates only selected baked items when a selection exists; clear search and deselect in the tree or **Baked** filter to rebake all. An asterisk (`*`) on the button indicates stale tracks. Baked nulls are tracked by layer ID across renames and reparenting, automatically converting keyframes into their current parent's coordinate space. Rotation bakes along Z and cannot fully reproduce 3D tilt or shear from non-uniform scale.
- **Bake to Shape Layer / Mask Path**: Select slots in **Draw Order** and right-click to bake path or clipping attachments as child AE Shape Layers or `None`-mode Masks on the master layer. Preserves Bézier handles and open/closed state; rerunning updates existing shapes/masks in place.

### Animations, Skins & Shortcuts

- **Folder Grouping**: Animations and skins containing `/` in their names automatically group into nested folders. Click or press `Enter`/`Space` to toggle folders, Left/Right arrows to collapse/expand.
- **Skins**: Bright gray dot = active, dark gray dot = inactive, blue row = selected. Click the dot or double-click a name to switch immediately. Multi-select (`Ctrl` / `Shift`) and click **Apply Skin** or press `Enter` to combine skins. Click **Add Keyframe** or press `Insert` to key selected skins (or the currently active combination when none selected). When skin keyframes exist, **Apply Skin** and **Reset Default Skin** also write keys at the current time.
- **Keyboard Shortcuts**: Follows [After Effects Windows default shortcuts](https://helpx.adobe.com/after-effects/desktop/get-started/keyboard-shortcuts/keyboard-shortcuts-reference.html):
  - `Ctrl+A` selects visible items; `F2`, `Ctrl+Shift+A`, or `Esc` clears selection.
  - `Ctrl+Up/Down` moves selection, `Ctrl+Shift+Up/Down` extends, `Ctrl+Space` toggles focused item.
  - `Ctrl+Z` undoes and `Ctrl+Shift+Z` redoes across all tabs (text inputs keep native text editing shortcuts).

---

## 6-Track Timeline

After import, the main track holds one default animation clip. Single-click selects in the animation list; double-click appends to the active track; multi-select + `Enter` batch-appends (`Shift` in list order, `Ctrl` in click order). Hold `Alt` and drag an animation from the list onto an existing clip to replace it in place while preserving start time, duration, loop, transition, and flip.

- **Undo & Redo**: Use the toolbar arrows or `Ctrl+Z` / `Ctrl+Shift+Z`, shared with After Effects history.
- **Track Height & Floating Timeline**: Drag the horizontal divider between the list and timeline to adjust track height (`Esc` cancels). Click the diagonal double-arrow icon to pop out a resizable, maximizable floating timeline window with single-row bottom parameters; click again, close the window, or switch tabs to redock.
- **Overlay Tracks**: Click `+` beside the snap icons to add up to 5 overlay tracks; dropping or appending an animation activates the track, and `×` collapses empty tracks. Click a track label on the left to target it; toggle checkboxes to mute/enable overlay tracks without losing clips.
- **Selection, Marquee & Duplicate**: `Ctrl` / `Shift` / `Ctrl+A` selects clips; drag in empty space or track gaps to box-select (hold `Alt` to start a box over clips; `Shift` toggles selection). Press `Ctrl+D` to duplicate the selection into the next available gap while preserving cross-track offsets.
- **Nudge & Reorder**:
  - `Ctrl+Left/Right` steps AE current time; `Alt+Left/Right` nudges selected clips by 1 frame (add `Shift` for 10 frames; `Page Up` / `Page Down` also supported).
  - Drag a clip onto another clip on the same track to reorder (or right-click **Move Earlier / Later**); drag vertically to move across tracks; press `Delete` or right-click **Remove Animation** to delete.
- **Snapping**:
  - **Auto Snap (`N`)**: Enabled by default; aligns to seams and clip edges across enabled tracks (green guide line). Hold `Shift` to temporarily snap to current time and layer bounds (also when scrubbing the ruler).
  - **Main-Track Snap (`P`)**: Enabled by default; closes gaps on the main track when dropping into empty space. Hold `Ctrl` to temporarily bypass both snaps and auto-reorder.
- **Looping & Cycle Trimming**:
  - **Loop** in Effect Controls defaults to on, looping from layer time 0 to the end of all enabled tracks.
  - Select a clip and enter a positive integer in **Cycles** (`Enter`) to size by whole loops. At constant speed, hold `Ctrl+Shift` and drag the right edge to resize in whole-cycle increments (tick marks along the track bottom indicate whole-cycle snap points); hold `Ctrl` to trim freely by frame. Right-click **Hold Last Frame** to freeze extended tails.
- **Per-Clip Controls & Units**:
  - Adjust **Trim In** (or `Alt+Drag` the clip's left edge), **Clip Speed** (supports `0%` freeze and negative reverse playback; switching non-zero speeds scales clip duration inversely without moving start time), and **Fade Out**. Right-click to reset all three.
  - Click **s** / **f** left of the ruler to toggle seconds vs frames globally. Drag numeric fields horizontally or scroll to scrub (`Shift` = 10× step).
- **Zoom & Scrubbing**: Mouse wheel zooms around center; `Alt+Wheel` zooms around cursor. Drag the top range bar to pan or resize its blue handles; middle-drag, `Shift+Wheel`, or horizontal wheel pans; middle-click or **Fit / Restore** toggles full view. Click/drag the ruler to scrub AE time; press `Space` while focused on the timeline to toggle AE preview.
- **Clip Flip**: Right-click a clip to toggle horizontal/vertical flip (green top-left bar); applies to the entire skeleton and baked tracks.
- **Transitions & Loop Wrap**: Adjacent or gapped clips default to `0s` mix; overlapping clips auto-mix for the overlap duration. Enter `0–60s` manually in **Mix** (`0` forces a hard cut; right-click to restore automatic overlap mix). When looping with at least two clips spanning the main track, select the first clip to configure a wrap-around loop transition.
- **Manual Keyframing**: Select an animation and press `Insert` to key at AE current time. Always reposition clips in the plugin panel rather than moving hidden keyframes directly in AE.

### Overlay Tracks & Blend Modes

- Overlay track groups appear in Effect Controls only for added tracks. Set **Blend Mode** to **Additive** to layer relative pose deltas scaled by track weight (also supported for Spine 3.5 and 3.6 bones and meshes).
- Spine 5.0 slot and group blend modes read directly from exported data, supporting keyed modes, blend amount, hide, group tinting, and nested combine groups. Special blend modes sample the nearest enclosing combine group (or fall back via `blendFallback`, defaulting to Normal).
- Region and mesh attachments are rendered (up to 32 isolated blend layers per pixel); Spine 5.0 group masks (`clipSlot`, `clipGroup`) and vector shapes are not yet implemented.

---

## Draw-Order Layer Splitting

In the **Draw Order** tab, slots appear in initial skeleton order (foreground on top). Red scissors mark clipping start slots (hover highlights end slots; click jumps to them), orange curves mark paths, and a red `×` on a slot icon flags missing skin/sequence images. Filter by **Layered** or **Replaced** and combine with search.

Click artwork directly in the Composition Viewer to pick the frontmost visible slot at the current frame (ignoring clipped and fully transparent pixels; `Ctrl+Click` toggles). Hovering rows previews hidden slot meshes; selecting slots draws the pre-clip mesh in cyan (orange-yellow solid lines for manual edges, dashed gray for auto-triangulated edges—enable **Nonessential data** when exporting from Spine to preserve manual edges).

- **Depth Splits**: Select slots and click **Add Split**, press `Insert`, or double-click an unsplit slot. Derived layers auto-name as `<Skeleton>_<Slot>` (e.g., `Character_cape`) and update when moving splits unless manually renamed. Drag colored split lines to move boundaries, press `Enter` or double-click badges to rename, and click `×` / `Delete` (or drag across `×` icons) to remove splits.
- **Fixed Extraction**: Select one or more (even non-adjacent) slots and right-click **Extract to Independent Layer** (auto-named e.g. `Character_cape +2`). Drag across fixed `×` icons to unextract in batch, or right-click **Remove Whole Group**.
- **Visibility & Solo**: Click eye icons (or press `H`) to toggle visibility, and solo squares to solo slots (supports multi-select and vertical drag-painting). Right-click to key or clear visibility keyframes.
- **Merge & Layering Rules**: Click **Merge All** to restore a single layer; every edit is a single AE Undo step. The master layer renders the bottommost range; dynamic ranges follow runtime Spine draw order per frame, while fixed groups default above dynamic ranges and follow AE layer order. Clipping evaluates against the complete skeleton; 32-bit float compositions are recommended for special blend modes and semi-transparent edges.

### Slot Texture Replacement

Select a slot in **Draw Order** and click **Replace Texture** (or right-click) to choose an existing layer in the active composition, **Import Image**, or **New Replacement Comp**. Click the cyan badge on the right of a row to open its replacement comp or select its layer (green badge selects a split layer). Up to **8 replaced slots** per master layer; replacement layers sample **Effects & Masks** by default.

| Mode | Behavior | Best For |
| --- | --- | --- |
| **Inherit Mesh** | Maps into the original attachment's mesh & silhouette (optional **Fit to Trimmed Bounds**) | Same-size repaints & recolors |
| **Free** | Rigidly follows attachment transform at the new image's native dimensions (may exceed original silhouette) | Swapping weapons, props, accessories |
| **Adaptive Mesh** | Keeps the new image's dimensions while smoothly bending along the original mesh deformation | Ribbons, capes, flexible parts |

Expand **Texture Replace → \<Slot Name\>** in the master layer's Effect Controls to adjust source layer, mode, and keyframeable Position (in source pixels from original attachment center), Scale, Rotation, and Anchor Point. Right-click **Reset Texture Transform** to restore defaults, or click **Restore Original Texture** to clear replacement and keyframes while keeping the source layer.

---

## Physics Simulation & Warmup

- Disabling **Physics Simulation** grays out **Layer Motion Influence**, **Extra Wind**, **Extra Gravity**, and **Warmup (s)** while preserving values and keyframes.
- **Continuous Physics**: Enabled by default in the console gear menu (**Continuous Physics (Layer)**). Hard cuts switch poses immediately while preserving physics displacement and velocity from the previous frame (using setup-pose mix weights; in-animation reset keys still apply). Uncheck it to respect per-animation mix keyframes and entry resets.
- **Layer Motion Influence**: Expand **Physics → Layer Motion Influence** and enable **Enable Influence** (keyframeable) to drive hair and cloth inertia from AE layer/parent position, rotation, and expressions (evaluated at 60 steps/sec via official Spine physics). **Position Influence** and **Rotation Influence** are independently keyframeable (`0%–100%`). Rebake nulls after editing parent motion or expressions.
- **Extra Wind / Gravity & Warmup**: On Spine 4.2+, keyframe **Extra Wind** and **Extra Gravity** to add directly onto authored constraint values. **Warmup (s)** (`0–60s`) pre-rolls physics at 60 steps/sec from the `t=0` pose regardless of comp frame rate.
- **Warm up by cycle count**. On a layer with physics constraints, turn on **Physics Simulation** and **Loop**. Open the console gear menu → **Physics warm-up** and select `1–10` cycles. Try 3 cycles first and increase the count for slow-settling motion. Each cycle runs the whole arrangement, including overlays, before frame zero. Each enabled track needs a defined end time. Set the last clip's duration manually if its speed varies. Turning off looping suspends cycle warm-up.
- AE layer motion, controllers, and extra forces stay at their time-zero values during warm-up. The seconds field is disabled and retains its value. Choose **Seconds (Effect Controls)** to use it again. Discontinuities in the animation or external controls may still produce a visible jump. When exporting one cycle, exclude the first frame of the next one.

---

## Textures, Color Management & Frame Caching

- **Missing Assets & Formats**: Skeletons with partial missing images or atlas regions still import and play cleanly (missing regions simply draw blank). Supports PNG, JPEG, TIFF, static WebP, and 24/32-bit TGA (including RLE), preserving 16-bit precision for PNG and TIFF.
- **Downsampling** on CPU, CUDA, and OpenCL uses each triangle’s screen footprint to select per-region mipmap levels. Linear mode uses trilinear filtering and Nearest mode keeps pixels crisp. Atlas settings include `filter`, `repeat`, `scale`, and underscore sequence `index`.
- **Color Management**: When an AE working space is active, SpineAE un-premultiplies as needed, converts embedded RGB/gray ICC profiles (or sRGB default) to the working space, and builds mipmaps—preserving zero-alpha additive glow in premultiplied textures. In OCIO projects, untagged textures match explicit OCIO file rules first; unmanaged projects preserve raw pixel values.
- **Loop frame caching** reuses poses and output pixels when track times, skins, visibility, constraints, masks, controllers, and transforms match. The CPU uses AE’s cache. CUDA and OpenCL share textures across master and split layers on the same device. OpenCL caches up to `384 MiB` or `1024` output images per device, whichever comes first. CUDA adjusts capacity based on available device memory. Active physics and transitions skip cross-cycle reuse. Physics history retains a checkpoint every second.

---

## Updating Assets from Spine

Click **Relink** in the console if a skeleton file moved. Click **Reload** after overwriting files in place. Multi-skeleton projects keep their bindings by name if you reorder skeletons. To switch skeletons or reconnect a renamed one, click **Replace File**, select the same `.spine` project and choose the new skeleton. You can also use this command to change the file path. Replacing an existing asset offers two modes:

- **Start Fresh**: Resets the 6-track sequence, skins, and bindings to the new asset's defaults while keeping existing null layers, baked keyframes, and layer transforms.
- **Keep Existing Arrangement**: Matches animations, skins, controllers, baked nulls, split slots, and texture replacements by name, presenting a conflict resolver for renamed or removed items (canceling leaves the project untouched; the entire update undoes in one step).

Key behaviors:
- **Missing / Resized Animations**: Remap missing animations or keep red placeholders (muted during playback; replace individually via `Alt+Drag`). Duration changes default to **Keep Timing**, or choose **Keep Cycle Count** to scale clip length by old/new cycle ratio and shift downstream clips.
- **Controllers, Bakes & Slots**: Rebind or unbind missing bones, constraints, skins, split slots, and texture replacements in the conflict dialog; check **Rebake After Update** to refresh matched baked nulls immediately.
- **Event Markers & Audio**: In the **Events** tab, select events (or none for all) and click **Write / Clear Markers** to manage AE layer markers without disturbing manual markers or unselected events. Click **Arrange Selected / All Audio** to place local audio files (WAV, MP3, AIF, AIFF, M4A) at the bottom of the comp with authored volume and stereo balance (searches skeleton audio folder first, then skeleton directory).

---

## AE Collect Files & Project Media

**Auto-Import Media to AE** in the gear menu is enabled by default: importing, dragging, or replacing assets automatically adds the skeleton, atlas, textures, and a media precomp under the `SpineAE` project folder (JSON skeletons receive a solid proxy so AE doesn't expand huge JSON text while rendering still reads the original file; the built-in AEIO importer handles `.spine`, `.skel`, `.bytes`, and `.atlas`). Disable this toggle to read directly from disk using a reusable solid without importing source files into the Project panel.

> [!IMPORTANT]
> Keep the `Skeleton`, `Atlas`, and `Image: ...` layers intact and enabled inside each media precomp, and preserve the precomp comment.

### Packaging a Project with AE Collect Files

1. If **Auto-Import Media to AE** was disabled earlier, run **Import Media to AE** from the gear menu to convert all Spine layers in the project to AE Project panel references in one undoable step.
2. Run **Check Project Media** from the gear menu to verify there are no missing files or conflicts.
3. Save the project and choose **File → Dependencies → Collect Files** (*Collect Source Files: For All Comps*, uncheck *Generate Report Only*).
4. Hand off the collected folder. Recipients only need the same version of `SpineAE.aex` installed.

The gear menu also includes **Batch Relink** to recursively search a folder and relink all Spine assets across the project by exact skeleton filename (skipping ambiguous or conflicting groups).

---

## Dialogs & Menus

Plugin dialogs feature dark title bars and support dragging, `Tab` focus cycling, `Esc` cancel, and `Enter` confirm. Dropdowns and context menus support arrow keys, scroll wheel, and type-ahead prefix search. Windows file pickers and native AE controls retain host styling.

---

## Render Nodes

Render nodes only need `SpineAE.aex` in `Support Files\Plug-ins\`. Run `aerender.exe` directly or invoke [tools/SpineRender.ps1](../tools/SpineRender.ps1):

```powershell
.\tools\SpineRender.ps1 -Project 'C:\Projects\main.aep' -Renderer 'C:\Program Files\Adobe\Adobe After Effects\Support Files\aerender.exe' -comp Main
```
