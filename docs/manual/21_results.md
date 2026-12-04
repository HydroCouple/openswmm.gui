@page manual_results 21 — Results Layers, Result Styling and Animation

## What you'll do

Get simulation results onto the map: load a run's `.out` (1D) and `.2d.h5` (2D)
files as layers, choose which run is *active* for analysis, color the network
and the mesh by a result variable, read the legend, and play the whole run back
as an animation on a shared time cursor.

\figtodo{21_results_map_animated.png, The map canvas showing a 1D network colored by flow over an animated 2D depth surface}

## Where to find it

| What | Where |
|------|-------|
| Load a `.out` | **File → Import → Open SWMM Output**; ribbon **Home → Import** |
| Load a `.2d.h5` | **File → Import → Add 2D Results…**; ribbon **Home → Import** |
| The loaded results layers | The **Layers** dock, under the **SWMM Results** category |
| Which run is active | The **Results Layers** group at the head of the **Analysis** ribbon tab — **1D results:** and **2D results:** combos |
| Playback | The **Animation** menu and the playback strip under the map |
| Styling | **Animation → Set Style** (menu or the strip's brush button), or right-click a layer → **Properties…** |
| Legend | **Show Legend** on the playback strip or the View menu (canvas overlay); **View → Panels → Legend** (`Ctrl+5`) for the dock |

## Step-by-step

### Getting results onto the map

There are three routes:

1. **After a run.** A finished (or canceled) run auto-loads its `.out` as a
   results layer, auto-stretches its color ramp and makes it the active 1D
   results layer. A 2D run's layer is created when the solver initializes and
   swaps to the on-disk `.h5` when the run ends. See \ref manual_running.
2. **Open SWMM Output.** Browse for an existing `.out`. The layer attaches to the
   active project's model layer — the `.out` carries names, not geometry, so a
   project has to be open first. Loading the same file twice focuses and reloads
   the existing layer instead of stacking a duplicate.
3. **Add 2D Results…** Browse for an OpenSWMM 2D results file (`*.h5`). The file
   picker starts in the model's own folder, because that is where a relative
   `[2D_OPTIONS] OUTPUT_FILE` lands. The layer is built exactly as an auto-load
   or a live run would build it: HDF5 UGRID mesh, simulation-start anchor, CRS
   inherited from the model, a peak-frame scan for the color ramp, and the
   engine's `DRY_DEPTH` as the dry-cell threshold.

\figtodo{21_add_results_dialogs.png, The Open SWMM Output and Add 2D Results file pickers}

### Results layers in the Layers panel

Results layers appear under **SWMM Results** in the Layers dock and behave like
any other layer — visibility checkbox, opacity, drag to reorder, right-click for
**Properties…** and **Zoom to Layer** (see \ref manual_layers). A 2D results
layer is a *sublayer host*: expanding its row shows its result fields under
**Surface water** and **Groundwater** headings (scalar and vector), plus the mesh
vertices, edges and terrain, each with its own visibility toggle; right-clicking a
row opens the styling dialog on that field. A run starts with its default fields:
surface depth (filled contours) and velocity (animated streaks), and groundwater
water table elevation (labeled contour lines), unsaturated water content (smooth
fill) and Darcy velocity (arrows). Other fields are added with **Add field** in
the styling dialog, so the tree lists only the fields you chose.

### Choosing the active run

The two combos in the **Results Layers** ribbon group name which loaded run every
analysis tool acts on:

| Combo | Feeds |
|-------|-------|
| **1D results:** | Comparison and profile plots, tabular view, statistics dashboard, color-by-result, the animation controller |
| **2D results:** | Mesh-cell time series, mesh profiles, 2D cell picking, 2D animation |

Choosing **— none —** returns the project to model editing. The 1D list is drawn
from the project's loaded outputs, so each entry is the `.out` basename (with
`(2)`, `(3)` … appended when two runs share a basename) and its tooltip is the
full path. A combo is disabled while the project has nothing of that kind loaded.
Setting the active layer from the Layers dock context menu keeps the combos in
step, and vice versa.

\fig{21_active_results_combos.png, The 1D results and 2D results selectors in the Analysis ribbon}

### Styling 1D results — color and size by variable

**Animation → Set Style** opens the layer properties dialog for the layer selected
in the Layers panel (falling back to the topmost visible layer). Its
**Symbology** tab is the same kind-tree editor used for model layers — one row
per element kind (Junctions, Outfalls, Storage, Dividers; Conduits, Pumps,
Orifices, Weirs, Outlets; Subcatchments; Rain gages) with a renderer per kind.

What makes a *results* layer different is the attribute list a graduated or
rule-based renderer can classify on. Alongside the static model fields, a results
layer publishes the run's **dynamic** result fields, which are re-read at every
animation step:

| Element kinds | Result attributes |
|---------------|-------------------|
| Junctions, Outfalls, Storage, Dividers | `depth`, `head`, `volume`, `inflow`, `overflow`, `lateralInflow` |
| Conduits, Pumps, Orifices, Weirs, Outlets | `flow`, `depth`, `velocity`, `capacity` |
| Subcatchments | `runoff`, `infiltration`, `evaporation`, `snowDepth` |
| Rain gages | none — gages carry no per-feature engine output |

Every one of those kinds *also* publishes one attribute per **water-quality
species** the run carries — each pollutant plus the reserved water-age and
temperature columns. Species attributes are named `qual:<SpeciesName>` and are
persisted by **name**, not by column index, so re-ordering pollutants in the
model can never silently re-point a saved theme. A run with no quality
constituents publishes no species attributes at all.

Because they are ordinary renderer attributes, everything the symbology system
offers applies: graduated color, graduated size, rule-based classes,
classification methods, color ramps and per-class overrides. Those controls are
documented once in \ref manual_styling. **Auto-stretch** sets the ramp range from
the data minimum and maximum across *all* time steps for the current variable, so
the colors stay comparable frame to frame.

\fig{21_results_symbology_tab.png, The Symbology tab of a results layer with a graduated flow renderer}

### Legends

- **Show Legend** (playback strip or View menu) toggles a legend **overlay** drawn on the map canvas
  itself. Its right-click menu includes *Hide legend*, which unchecks the action.
  Screen readers read the overlay as its title followed by each visible layer and
  its classes; the **Legend** panel below shows the same rows as a tree you can move
  through with the keyboard.
- **View → Panels → Legend** (`Ctrl+5`) opens the dockable **Legend** panel,
  which lists each visible layer's classes and lets you edit a class's style in
  place (**Edit Style…** on the class row).

Whether a layer contributes to the legend at all is a per-layer setting on the
layer's properties.

\figtodo{21_legend_overlay_and_dock.png, The canvas legend overlay beside the dockable Legend panel}

### Playback — the playback strip

While the active map has a results layer, the **playback strip** sits directly
under the map, above the bottom panels (and the **Animation** menu carries the
same commands). One time
cursor drives the 1D and 2D outputs selected in Analysis. The 1D report times
are authoritative when available; otherwise the selected 2D output supplies
the clock. **View → Playback Controls** hides the strip even when there are
results, and brings it back.

Left to right:

| Control | Menu text | What it does |
|---------|-----------|--------------|
| **Skip Back** | **Animation → Backward** | Step one period back |
| **Play** | **Animation → Play** | Start playback; while frames advance (timed playback, or a live run being followed) the button shows the pause symbol and pauses |
| — | **Animation → Pause** | Pause playback or live following; checked while paused (on the strip, the Play button while frames advance) |
| **Stop** | **Animation → Stop** | Momentary action: clear playback/live following, then rewind |
| **Skip Forward** | **Animation → Forward** | Step one period forward |
| **Cycle** | | On (the default, tinted) wraps to the start of the range at the end; off leaves playback paused at the end |
| Time slider | | A single thumb — the current time cursor. Drag it or click the track to scrub. The shaded band behind it is the look-back window, drawn ending at the cursor. With the slider focused, **Left** and **Right** move the cursor by 1 % of the run (5 % with **Shift**) and **Home** and **End** jump to the start and end; screen readers read the time the slider points at |
| Date/time | | The cursor's calendar date and time (`MM/dd/yyyy hh:mm:ss.zzz`). Type a date and time and press **Enter** to jump there; playback pauses, and a time outside the run goes to its start or end |
| **Window** | | Width of the look-back window, in minutes. Each non-driving output shows its latest frame at or before the cursor; the window is what classifies an output as fresh or stale. `0` = latest-at-or-before with no band |
| **Speed** | | Playback multiplier: 0.25×, 0.5×, 1×, 2×, 4×, 8×. The tick interval is the report step divided by the multiplier, floored at ~20 Hz — beyond that, higher speeds advance several frames per tick. Persisted across sessions |
| **Show Legend** | **View → Show Legend** | Toggles the canvas legend overlay |
| **Show date/time** | | Shows the animation date and time in a box on the active map (see below) |
| **Live rendering** | | Follows incoming 1D and 2D results selected in Analysis; turn off or scrub to review history, and turn on to return to the newest live time |
| **Set Style** | **Animation → Set Style** | Opens layer properties for the selected layer |

The icon buttons stay muted until you point at them; the toggles (Cycle, Show
Legend, Show date/time, Live rendering) are tinted while on. Each toggle is a
checkbox to screen readers, named as in the table.

Playback applies to the outputs selected in Analysis. It is *causal*: the
selected 2D output shows its latest frame at or before the 1D cursor. A 2D-only
run still animates, including before the first 1D report arrives. Scrubbing or
pausing disables live following so incoming frames do not override the chosen
time. Stop is a momentary action: it clears Play, Pause and live following,
then rewinds the selected results and slider.

**Date and time on the map.** **Show date/time** draws the cursor's date and time
in a box on the map, so it is in screenshots and exported map images. Each map
has its own box; the checkbox follows the active map, and the project saves the
box's look and whether it is shown. The time is the run's clock as stored (UTC
wall clock, no time zone or daylight-saving shift), the same as the toolbar's
date/time display. Drag the box to place it. Right-click it for:

| Item | What it does |
|------|--------------|
| **Properties…** | Opens **Date and Time Properties**: the date/time format, font, text color, padding, anchor and opacity, and the same frame and background settings as the legend (none, solid or gradient). Edits show at once; **Reset** restores the defaults; **Esc** undoes the edits made since the dialog opened |
| **Hide date and time** | Same as clearing **Show date/time** |

Clicking the box also shows its settings in the Properties panel; edits there,
in the dialog and by dragging stay in step. In both places the font row opens when
selected to show its family, point size, bold, italic, underline and strikeout.

The format uses Qt date/time codes; the default `MM/dd/yyyy hh:mm:ss` reads
*03/14/2026 06:30:00*. Text in single quotes is shown as written, so
`'Time: 'yyyy-MM-dd HH:mm` reads *Time: 2026-03-14 06:30*. Before any results are
loaded the box reads *No animation time*.

\figtodo{21_playback_strip.png, The playback strip under the map — transport; timeline; time; window; speed and display toggles}


### Styling 2D results

A 2D results layer's properties dialog lists the layer's result fields on the
left, grouped as in the layer tree, with a **Layer** group (**Water visibility**,
**Mesh vertices**, **Mesh edges**) at the bottom. Select a field to style it: its
**Variable**, **Show** and **Opacity** sit above one tab per way the field can be
drawn, and several displays may be on at once. Each display tab starts with a
**Show …** checkbox and carries a check while that display is on. Every control
writes straight through to the renderer, so edits repaint immediately. The
list starts with the run's default fields; **Add field** adds a row for any other
field of the run; **Remove** deletes the selected row (a removed default field
does not come back unless added again).

| Tab | What it draws | Key controls |
|-----|---------------|--------------|
| **Fill** | Per-cell color fill, flat or smooth (interpolated) | Classification editor — continuous ramp or classified bins, method, class count, range; colors for cells without a value |
| **Filled contours** | Filled contour bands | Band count and method, with colors and range from the Fill classification. For depth: the band classes and **Interpolate band boundaries (marching triangles)** — on interpolates boundaries through the triangle, off gives flat per-cell bands |
| **Contour lines** | Stroked contour lines | **Mode** (level count / fixed interval + base); the level classes (lines = classes − 1) or **Interval** and **Base level** (contours fall at base + k × interval); color, width, stroke style; **Index contour every** N with its own width; contour labels |
| **Labels** | Cell value labels | Color, decimals, font size, halo |
| **Arrows** | Arrow glyphs (vector fields) | Size by vector magnitude (frame range, or a fixed scale in px per unit), a constant or a scalar field; length scaling (Linear / Square root / Logarithmic); shortest and longest arrow; spacing, head size, shaft width |
| **Streaks** | Streamlines (vector fields); moving trails for surface velocity | Length, width and spacing; for surface velocity **Color** or **By speed**, **Density** (Sparse / Normal / Dense / Very dense), **Motion**, **Trail** (Short / Normal / Long) and **Advanced** settings |
| **Color** | Arrow and streamline color (the surface velocity's animated streaks are colored on **Streaks**) | Constant, by magnitude or by a scalar field, with its own classification |
| **Data** | — | Scalar fields: availability, the selected cell's raw value, CSV and GIS export. Vector fields: their availability |

Surface vector fields also have a **Dry cutoff** next to **Opacity**: no arrows
or streamlines where the water is shallower.

\fig{21_2d_style_panel_tabs.png, The 2D results styling panel with the depth field on its Contour lines tab}

Flow streaks illustrate flow direction. Their motion adjusts to the map zoom,
and slower movement is boosted so it remains visible. **Normal** uses a 48 px/s
reference speed; it does not represent particle travel time. **By speed** colors
use the original velocities in m/s. Density follows the visible wet area, and
the trails follow the layer's wet boundary.

Particles use the velocity field of the currently displayed result frame and
adjust as that frame changes. When result time is held, they can continue moving
through that fixed field to illustrate its direction. **Animate flow streaks**
in the layer's context menu can freeze this illustrative motion separately;
there is no separate Flow Motion control on the playback strip. Older cached-path
styles migrate to Normal motion and the nearest density/trail presets; existing
particle styles keep their saved values.

For large meshes, the GPU renderer prepares depth contours in the background,
including the first frame and changes to the live depth range. It keeps the last
complete frame visible while preparing the next one; live display may therefore
trail the simulation. Only one contour job runs at a time, and newer updates
coalesce to the latest frame. Contours are prepared for the current view plus a
pan margin; moving outside that region starts a new job. Zooming into an area
reduces contour work without changing its wet boundaries or contour values.

#### Additional groundwater and species results

The 2D result style panel's **Additional Results** controls configure independent
scalar sublayers by dataset, species name and groundwater zone. Each keeps its
own color classification, range, visibility, opacity and missing/waterless
colors. Choose **Cell fill**, **Contours (display interpolation)** or **Native
cell labels**. Add the same variable more than once to layer independent
appearances; each presentation and its line/label settings is saved. Saved settings resolve species by name when reopened; a missing species
remains unavailable instead of selecting another row.

File-backed results expose supported surface pollutants/multispecies and
groundwater quantities. Groundwater concentration units come from the file's
per-species metadata; older files without that information remain labeled
unknown. Zero concentration is a valid value, separate from missing or waterless
data. Groundwater values do not disappear merely because surface depth is zero.

The catalog is discovered from the output file; fields appear only when the
simulation wrote them. The currently supported pollutant and groundwater fields
are:

| Group | Fields available for independent styling |
| --- | --- |
| Surface chemistry | Concentration of each named pollutant or reaction species (`Mesh2_face_species_conc`), and buildup per species (`Mesh2_face_buildup`). Transported age/temperature appear when present in the species catalog. |
| Groundwater state | Water-table elevation, aquifer-base elevation, saturated thickness (`gw_hg`), equivalent unsaturated water storage (`gw_hu`), closure code, and water content in each sigma layer (`gw_theta_sigma`). |
| Groundwater exchange | Recharge/capillary rise, lateral Darcy flow, exchange with nodes, deep percolation, subsurface ET, saturation excess, infiltration input, and conduit seepage (`gw_recharge`, `gw_lateral`, `gw_node_exchange`, `gw_deep`, `gw_et`, `gw_dunne`, `gw_infil_in`, `gw_link_seepage`). |
| Infiltration accounting | Receiving capacity, remaining allowance, refresh time, pending volume, rejected delivery, cumulative rejection, and cumulative saturation excess (`gw_infil_capacity`, `gw_infil_remaining`, `gw_infil_refresh`, `gw_infil_pending`, `gw_reject`, `gw_reject_cum`, `gw_dunne_cum`). |
| Groundwater chemistry | Each named species' saturated and unsaturated concentrations (`gw_sat_conc`, `gw_unsat_conc`), plus dissolved concentration and total inventory for each saved soil layer (`gw_layer_conc`, `gw_layer_mass`). |
| Related surface/soil fields | Infiltration rate/cumulative infiltration; surface and potential ET rates; ET stress, refresh and pending demand; cumulative potential, surface, soil and unused ET; and single-value-per-cell water, bed and soil temperature/energy/heat-capacity fields when written. |

Names abbreviated above have the `Mesh2_face_` prefix. The same catalog also
exposes numeric scalar cell outputs such as depth, head, velocity components,
rainfall, terrain elevation, roughness and maximum-depth/velocity envelopes.
This is a plan-view display on the 2D cells: selecting a groundwater layer
chooses a saved vertical slice, not a 3D volume view.

There are limits to discovery. Extra species/layer axes need explicit reader
support: bed-species concentration/exchange/inventory and the separate
`Mesh2_face_soil_layer_*` temperature/energy arrays are not currently exposed as
these map sublayers. Basin-wide ledgers and cumulative node tables are not
cell fields. The style panel reports unsupported or ambiguous dataset metadata
instead of guessing axes or species identities.

Live groundwater snapshots include table/base elevations and SAT/UNSAT
concentrations with native units. Captures remain readable after the simulation
ends. Current-frame and explicit ranges work on retained live history; a
whole-run range requires complete file-backed output. The live history can be
thinned to reduce memory, so it cannot establish chemical extrema for the
complete simulation. Groundwater age is in seconds and temperature in degrees C.

Named species can also be sampled in combined sections (\ref manual_profile_plots).
Native-unit CSV includes values and validity status; unresolved units prevent
scientific export. Contours reconstruct area-weighted nodal values from valid
cell values for display. Missing/waterless cells remain gaps. Cell labels show
original values and native units; collision avoidance reduces visible labels.
Contour count/interval/base, stroke, index lines, labels and classification
ranges are configurable. Very large contour workloads report an explicit limit;
reconstruction and initial export snapshot capture can still occupy the GUI
thread on large meshes.

**Export GIS…** captures the selected variable and current frame before opening
the export dialog. The dialog identifies that captured time even if animation
continues. GeoPackage writes actual cell polygons with native values, status,
cell index, species/zone and unit metadata. GeoTIFF writes unsmoothed
cell-containing values plus a separate availability-status band (0 valid,
1 missing, 2 waterless, 3 not applicable, 255 outside). Native zero and 255 remain
valid values. Raster pixel size uses the projected CRS's linear units; it does
not change chemical values or units.

GIS export requires known native scalar units and an explicit projected CRS.
The worker uses detached data, can be canceled by closing its dialog, and
publishes one verified file atomically. Existing destination sidecars/journals
or a changed destination cause refusal; they are never silently deleted.
Geographic/reprojection export and generic Shapefile output are not supported
by this route. Live surface chemical concentrations remain unavailable through
the current engine interface.

### How the 2D surface is reconstructed

Three behaviors are worth knowing because they explain what you see at the
wet/dry boundary — none of them is a control you set:

- **Dry threshold.** Cells shallower than the dry depth draw fully transparent.
  SWMMVis reads the engine's `[2D_OPTIONS] DRY_DEPTH` for the run and uses that
  value, so the render boundary matches what the solver calls wet. Without it a
  GUI default would clip a fringe of shallow-but-wet cells to black.
- **Vertex reconstruction.** The animated fill and the contours interpolate a
  per-vertex *signed* depth η−z rather than a clamped depth. When the engine
  supplies that field it is used directly; otherwise SWMMVis reconstructs it from
  the per-cell mean depths with the same depth-weighted, wet-masked rule the
  engine uses — deep, fully-wet cells dominate a shoreline vertex, and a wet cell
  only votes at a corner its water actually reaches. That gate is what stops a
  thin film at the base of a wall from notching the surface at the wall top.
- **Pooling extrapolation.** A no-data corner is filled by extending the free
  surface from the valid corners at constant elevation, then depth is
  `max(0, η − z)`. The result is that a pool against a rising bank tapers to the
  exact sub-cell bed intercept instead of stopping square at the cell edge, and
  the map agrees with the profile plot analytically rather than approximately.

The **maximum-depth envelope** available to the profile tools is the per-vertex
temporal maximum of exactly this field, so the envelope can never disagree with
the animation that produced it.

### Comparing several runs on one map

Load more than one `.out` into the same project and all of them animate together:
the active one drives the clock, the others follow causally. Practical notes:

- Give each run a **scenario name** so plots and the report viewer label it
  usefully. Scenario names are edited from the profile plot's options dialog
  (see \ref manual_profile_plots); the name is what the report viewer's run combo
  and the plot legends show.
- Runs with different report steps stay aligned because secondary layers snap to
  the cursor rather than to a period index. Use the **Window** box to decide how
  stale a secondary frame may be before you treat it as no longer current.
- Layer order and opacity in the Layers dock decide which run you see on top;
  turning a layer off removes it from the scrub cost entirely.

For quantitative comparison — differences, statistics, fit metrics — use the
comparison plots in \ref manual_time_series_plots rather than the map.

### Flow balance and travel time

Select an output in **Layers**, then click **Analysis → Flow Balance Upstream/Downstream** or **Travel Time Upstream/Downstream**. The tools use the selected output, falling back to the active output. The output's context menu offers the same actions.

- If nodes are selected, the tool creates their analysis layers immediately. Otherwise, click a node on the map or enter its ID in the small picker. Comma-separated IDs create separate estimates. A link's context menu lets you choose its seed endpoint.
- The first request automatically computes duration-weighted hydraulic averages and saves a GeoPackage beside the model under `analysis/<run-id>/`. A progress dialog supports cancellation. There is no separate preparation step.
- Later requests reuse the saved averages. Repeating the same node and direction reopens the saved estimate; requesting another node solves from the averages without rescanning the output.
- **Flow balance** and **Travel time** appear as static sublayers beneath their output in Layers. Each has its own visibility, opacity and style. Hiding/removing the output hides/removes its analyses from the map. Double-click an analysis sublayer, or use **Properties…**, to change link color, link width, node color and node area independently. **Result details…** shows values, coverage, partial balance quantities and CSV export.

Link widths use a common zero-based proportional scale. At a balanced split, an incoming flow of 10 divides into widths representing 6 and 4; at a confluence those widths add. Constant-flow reaches keep their width. There is no arbitrary narrowing toward a link's endpoint. Arrows indicate physical flow direction in both upstream and downstream analyses. Flow fractions or flow magnitudes give additive widths; widths themed by time or another quantity do not imply hydraulic conservation. Travel time initially uses time for color and flow fraction for width.

The analysis **Properties…** dialog has **Links**, **Nodes**, and **Labels** tabs:

- **Color** uses the same classification editor as other visual layers: choose the quantity, continuous or classified colors, ramp and inversion, automatic or custom range, classification method and class count. Class breaks, colors and legend labels can be edited in the table.
- **Size** has its own quantity, value range and pixel limits. Link widths default to the proportional scale described above. Select **Custom size scale** to choose minimum/maximum widths and linear, square-root or logarithmic scaling. Custom scales no longer guarantee additive widths. A fixed maximum in proportional mode sets the flow-to-width reference without clipping larger flows. Node marker area follows the chosen scale; pixel limits specify diameter. **Uniform** uses the maximum size.
- **Labels** can be enabled independently for links and nodes. Choose flow magnitude, fraction, expected travel time, local delay, coverage, or object ID. Add the ID to numeric labels, show fractions as percentages or ratios, set decimal places, and choose font, text size/color and halo. Values are in m³/s or minutes. Partial expected times include coverage; unavailable values are never labeled as zero. Fractions above 100% remain possible in circulating networks.

Use **Remove Layer** on a Flow Balance or Travel Time child to remove that view from the map and project. Its output, sibling views and saved calculations remain available; the analysis tool can recreate the view from the saved results.

The legend names each quantity above its scale and shows compact values and units beside the samples. Line samples use the corresponding stroke widths; node samples use the corresponding marker sizes. Drag a legend edge or corner to resize it; the chosen size is retained when you release the mouse and when the project is reopened.

An output and its analysis views follow the Layers list: placing the output above the SWMM model keeps results above subcatchment fills. Moving the model above the output lets those fills cover the results. For this mixed rendering order, the map uses its ordered CPU renderer so the GPU overlay cannot cover higher results; large 2D scenes may render more slowly while this ordering is active.

Edits preview on the map. **OK** retains the theme; **Cancel** restores the previous style. Flow Balance and Travel Time keep separate themes without recomputing their shared analysis.

Every rerun receives a new identity. Existing analysis sublayers remain attached to the original run, shown under a saved-output parent when needed. The next run prepares its own averages. Previous raw results and reports are retained when a run already has saved analysis, unless retention was disabled in the saved project. Projects preserve their analysis layers and styles, and reopen them even when the original output is unavailable. Save As carries managed analysis folders; explicitly external packages remain referenced.

These estimates use duration-weighted trapezoidal averages from the first through last saved report and do not follow animation time. Effective transport follows mean net flow; gross magnitude and reversal diagnostics are stored separately. Passage ratios may exceed one in circulating networks. Travel time uses conduit length divided by mean absolute velocity and storage volume divided by outgoing flow plus known sinks. Non-conduit controls have zero modeled delay. Missing or partially known times remain flagged with coverage. The sampled hydraulic balance is partial, not the simulation's exact continuity report. Imported outputs retain their model-pairing provenance. A one-report output is a snapshot without a duration-based balance.

### Exporting what you see

There is **no dedicated animation-frame exporter**. To get an image out, park the
time cursor where you want it and use **File → Map Image…** or **File → Print**,
or `Ctrl+C` over the map to copy the current view to the clipboard (see
\ref manual_map_navigation). Repeat per frame if you need a sequence.

## Tips and gotchas

- **A `.out` needs its model.** Results carry element *names*; the geometry comes
  from the project's model layer. Opening a `.out` against a different network
  will only theme the elements whose names match.
- **Auto-stretch is global, not per frame.** The ramp range spans the whole run,
  which is what makes colors comparable across time. Re-stretch after you switch
  variables.
- **Species attributes are name-keyed.** A theme on `qual:TSS` survives a model
  edit that re-orders pollutants; a run that does not carry `TSS` simply renders
  no classes rather than mis-coloring.
- **The 2D dry threshold comes from the run, not from you.** If the inundation
  fringe looks clipped, check `[2D_OPTIONS] DRY_DEPTH` in the model rather than
  the styling panel.
- **8× is genuinely faster than 4×.** Above the tick floor the controller skips
  intermediate frames — expect fast playback to be visually coarser.
- **Hidden layers do not animate.** That is deliberate; if a 2D layer seems stuck,
  check its visibility checkbox before its time range.
- The 1D results combo lists only `.out`-backed layers; the 2D combo enumerates
  the canvas. A 2D layer whose file was deleted underneath it will still be
  listed until you remove the layer.

## Related

- \ref manual_running — producing the results this chapter displays; live 1D and 2D results
- \ref manual_styling — renderers; classification methods; color ramps and the Style Manager
- \ref manual_layers — the Layers dock; layer ordering and opacity
- \ref manual_time_series_plots — plotting and comparing runs quantitatively
- \ref manual_profile_plots — HGL and 2D surface profiles built from the same fields
- \ref manual_tabular_results — the numbers behind the colors
- \ref manual_analysis_tools — 2D cell time series and the statistics dashboard
- \ref manual_2d_mesh — the mesh the 2D results are drawn on
- \ref manual_map_navigation — exporting and printing the map view
