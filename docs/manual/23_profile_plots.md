@page manual_profile_plots 23 — Profile Plots

## What you'll do

Draw a longitudinal section through the model and see what the water does along
it. The 1D and 2D tools open tabs in dockable profile panels; the terrain tool
opens its own window:

| Tool | Section through | Shows |
|------|-----------------|-------|
| **Plot 1D Profile** | A routed path of nodes and links | Inverts, crowns, node structures, ground, animated HGL / EGL and their maximum envelopes, plus optional attribute tracks |
| **Plot 2D Profile** | A polyline you draw across the 2D mesh | Bed elevation, animated water depth and surface, and the maximum-depth envelope |
| **Terrain Profile** | A polyline you draw over a DEM raster, or over Mapterhorn's online terrain when there is none | Ground elevation only |

\fig{23_profile_overview.png, A real 1D profile between O1 and J3 with the current HGL and EGL at the first report time}

## Where to find it

| Command | Menu | Ribbon | Shortcut |
|---------|------|--------|----------|
| **Plot 1D Profile** | **Analysis → Plot 1D Profile** | **Analysis → Plots** (**1D Profile**) | `Ctrl+Shift+T` |
| **Saved Profiles…** | **Analysis → Saved Profiles…** | **Analysis → Plots** | — |
| **Plot 2D Profile** | **Analysis → Plot 2D Profile** | **Analysis → Plots** | — |
| **Terrain Profile** | — | The **Terrain** toolbar's **Profile** group | — |
| 2D **bed-only** profile | — | The **Mesh 2D** toolbar's profile tool | — |

The profile tools are checkable map tools: clicking the action arms the tool, clicking it
again returns to the select tool. **Saved Profiles…** opens the project's saved
profiles instead (see \ref manual_saved_profiles).

## Dockable profile panels

**1D Profiles**, **2D Profiles** and **Terrain Profiles** each hold multiple
independent tabs. A new network path, mesh trace or terrain trace opens another tab.
Terrain tab labels include the project and source raster. Drag tabs to reorder them; use the
tab close button to remove one profile. Reopening an already-open saved 2D section
selects its existing tab. Closing a tab does not delete a saved section.

The panels start in the bottom docking area alongside **Time Series**. Drag a
panel's title bar to move, float, or dock it beside another panel. Closing the
panel only hides it: reopen it through **View → Panels → 1D Profiles / 2D Profiles /
Terrain Profiles**.
Dock positions are remembered after restart. Unsaved plot tabs are not; saved
profiles that were open come back when the project opens.

Each tab keeps its own sources, zoom, cursor and display settings. Selecting a
tab for another project activates that project. Active, visible 2D and terrain tabs
bind their profile line and marker to the map. Switching tabs or hiding the panel
ends marker dragging; returning to a tab restores its cursor and current results.
Closing a project removes its profile tabs and its sources from comparison plots.

## Step-by-step

### 1D profile — choosing the path

**Plot 1D Profile** arms the profile-trace tool on the map. What happens next depends
on what is already selected:

| Starting state | Behavior |
|----------------|-----------|
| Two nodes already selected | Routing starts immediately between them |
| One node selected | It becomes the start; click the end node or link |
| Nothing selected | Click the start node or link, then `Ctrl`/`⌘`-click the end |

Clicking additional nodes between the endpoints adds **waypoints** the path must
pass through. The status bar narrates each step, and `Esc` cancels. The
previously accepted path stays drawn on the map so you can trace a new one from a
visible reference.

The router enumerates simple paths through the routing graph between the two
endpoints. When there is more than one candidate, a **path picker** lists them:

| Column | Meaning |
|--------|---------|
| Length | Total path length |
| Conduits | Number of conduits on the path |
| Non-conduits | Pumps, orifices, weirs and outlets on the path |
| Invert drop | Total fall from the first invert to the last |

Selecting a row highlights that candidate on the map; double-clicking zooms the
map to it; **OK** accepts it. If the enumeration hit its cap the dialog says the
list is truncated.

Because routing is a path search, a start and end with no connected route between
them reports exactly that rather than drawing a broken profile.

\figtodo{23_profile_path_picker.png, The path picker listing candidate routes with length; conduit counts and invert drop}

### What the 1D profile draws

Along the horizontal chainage axis, from the bottom up:

- **Soil** and **bedding** fill, with the **ground line** on top;
- each **node** as a structure sized by its invert and rim — junctions, outfalls,
  storage units and flow dividers each get their own fill and outline colors; a
  **virtual junction** draws as a dashed outline over the conduit that passes
  through it, because it is a break point, not a structure;
- each **link** as a barrel between its invert and crown, colored per link type
  (conduit, pump, orifice, weir, outlet);
- the animated **HGL** — as a stroked line, an under-line fill, or both
  (independent toggles) — following the animation cursor;
- the animated **EGL** (line only; the velocity-head band above the HGL is not a
  meaningful filled region);
- the **maximum HGL** as a line and/or a band, and the **maximum EGL** as a line;
- a **flooding indicator**: an animated wedge above the rim of any node that is
  surcharging;
- **branch stubs** — truncated stubs of the links that meet a path node but are
  not followed — and a small **node rose** giving each connected link's map
  bearing and flow direction;
- optionally, the **2D inundation** water surface of the active 2D results layer,
  sampled along the path and drawn as a band above the ground with its own
  surface line, and beneath it the **max 2D inundation** — the same surface's
  maximum over the run, the 2D counterpart of the maximum HGL — nothing draws
  when the project has no active 2D results layer;
- **node** and **link** labels on a secondary axis, vertical, diagonal or
  horizontal, or inline over the node glyphs;
- a **legend** and a **time label** showing the animation cursor's date and time.

The **ground line** comes from one of four sources, chosen in **Display Options…**: **Auto** (the 2D mesh vertex elevations when the project has a
mesh, otherwise the node rims), **Node rims** (invert + maximum depth),
**Mesh 2D**, or **Terrain DEM** (sampled from the active DEM raster at each path
station).

\figtodo{23_profile_anatomy.png, An annotated 1D profile identifying ground; inverts; crowns; HGL; max HGL and node glyphs}

### The 1D profile panel

| Region | Contents |
|--------|----------|
| Toolbar | **Select**, **Zoom In**, **Zoom Out**, **Fit to Path**, **Pan**; **Marker on map and 3D**; **Save** ▾ and **Saved profiles (n)**; **Display**; **Export image…** |
| Header | *Path: N nodes, M links · Length: …* |
| Chart | The profile itself |
| **Display** panel (right) | One row for each thing the profile draws — see \ref manual_profile_display_panel |
| Tracks pane (below) | Attribute tracks, when shown; drag the divider to change its height |

Interaction mirrors the comparison plots: **Select** identifies and selects the
element under the cursor, **Zoom In** / **Zoom Out** accept a click or a
drag-rectangle, **Pan** drags the view, and **Fit to Path** returns to the full
extent. **Marker on map and 3D** shows a marker on the map and in the 3D view that
follows the profile's station cursor; drag either to move the other.

**Keyboard.** Click the profile or **Tab** to it, then **Left** and **Right** move a
dashed cursor from node to node (**Shift** moves 10 nodes; **Ctrl+Home** and
**Ctrl+End** go to the first and last node — **Home** alone stays **Fit to Path**).
**Enter** selects the node on the map, and the **Menu** key or **Shift+F10** opens
the node's right-click menu. Screen readers read the node's name, invert and rim,
each shown series at the current time, and the attribute-track values at that node;
playback updates these without announcing every frame.

Right-clicking a node or a link in the profile gives **Zoom to on map**, a
**Plot Time Series…** submenu of that kind's attributes, and **Properties…**. The
time-series pick opens a dedicated tab in the **Time Series** panel —
see \ref manual_time_series_plots.

The profile follows the global animation cursor, so pressing **Play** on the
playback strip animates the HGL along the section while the map animates in step.

\fig{23_profile_toolbar_layers.png, The profile window and its toolbar — use the Display panel for what is drawn and how}

### The Display panel {#manual_profile_display_panel}

**Display** on the toolbar opens a panel beside the profile with one row for each
thing the profile draws, in groups. A 1D profile has **Ground and structures**,
**Hydraulics**, **Overland and LID**, **Groundwater**, **Compared runs**,
**Tracks** and **Labels**. A 2D section has **Section**, **Water**, one row per
scalar track, **Groundwater** and **Annotations**.

- The **eye** shows or hides the element, and the swatch shows its color and line.
- Click a row's name to open it. Only that element's settings appear: its color,
  line width and pattern or fill opacity, and for a few rows a choice of their own,
  such as **Color map and range…** for the saturation shading or **Remove** for a
  track.
- With the panel open, click a line or a fill in the profile, or a track, to open
  its row. With the panel closed, clicks select as before.
- **Find** narrows the rows by name.
- **Look** restyles every row at once: **Standard**, **Presentation** or
  **Print**, or a look you kept with **Save look…**. **Reset** returns to the
  Standard look and to what a new profile shows.
- The panel's foot holds the commands you need less often: **Add track** ▾,
  **Show tracks** and **All properties…** for a 1D profile; **Add scalar** ▾,
  **Series and samples** and **All properties…** for a 2D section.

A row appears only when its element can draw: **Compared runs** needs two runs,
the LID rows need LIDs on the path, and the groundwater rows need 2D groundwater
results under the path. The panel and **All properties…** edit the same
settings, so a change in either shows in the other at once.

\figtodo{23_profile_display_panel.png, The Display panel beside a 1D profile with two runs — the HGL row open}

### Saved profiles {#manual_saved_profiles}

**Save** on the toolbar keeps the profile in the project: its path, display
settings, tracks, marker and station, zoom, and groundwater display. The first
**Save** asks for a name; a 1D profile suggests its start and end nodes. After
that the saved profile follows your edits, and the tab shows its name. **Save**
sets the point that **Revert to saved** in its menu returns to, and **Save as
new…** keeps a copy under another name. Save the project to keep the saved
profiles on disk.

A 1D profile's pipes are also written to the model's `[PROFILES]` section, so
SWMM 5 lists them too. Profiles a model already has appear among the saved
profiles, tagged *from the model*, and open with the Standard look.

**Saved profiles (n)** on the toolbar, or **Analysis → Saved Profiles…**, opens
the Saved profiles window: **Open**, **Rename**, **Duplicate** and **Delete**
(it asks first), a find box, and filters for **All**, **1D network** and **2D
section**. **Analysis → Saved 2D Sections…** opens the same window showing only
sections. With **Reopen the profiles that were open when it was saved** ticked
(the default), opening the project brings those profiles back as tabs.

Renaming a link renames it in every saved profile. A profile whose links no
longer join end to end, for example after a link was deleted, says which link
breaks it instead of plotting.

### Comparing runs in one profile

Every results layer the profile knows about is a run it can draw, each with its
own HGL in its own tint, so several runs share one section. With two or more
runs, the Display panel adds a **Compared runs** group: one row per run, whose
eye shows or hides that run and whose settings style its HGL line. With the panel
open, clicking a run's HGL opens its row.

The **Sources** tab of **All properties…** does more:

- toggle a source on or off;
- recolor it;
- **rename** it — the name you type becomes the run's **scenario name**, which is
  also what the comparison plots' legends and the report viewer's run combo show;
- **add an external `.out` file** as an extra comparison source, without loading
  it into the project as a map layer.

\fig{23_profile_sources_tab.png, The Sources tab of the profile's All properties dialog}

### Attribute tracks

**Add track** ▾ at the foot of the Display panel adds mini-charts below the
profile, sharing its chainage axis exactly — the tracks pane adopts the profile's left and right
gutters and stays locked to it through zoom and pan.

Eleven attributes can be tracked, all of them read from the same runs the profile
already has open:

| Node tracks | Link tracks |
|-------------|-------------|
| Depth, Head, Volume, Lateral inflow, Total inflow, Overflow | Flow, Depth, Velocity, Volume, Capacity |

Node attributes draw as a polyline through the value at each node. Link
attributes draw as one horizontal segment per link with no vertical connectors —
a link's flow or velocity is a single value over its length, and interpolating it
across nodes would invent data.

Pane-level options are **Track height**, **Show track titles**, and an
**envelope** overlay (the per-element minimum-to-maximum range over the whole run)
with its own opacity. **Show tracks** shows or hides the pane. Each track has a row
under **Tracks** in the Display panel, with its pen — color, width and dash — and
**Remove**; the **Attribute Tracks** tab of **All properties…** edits the same pens.

Elements the results file does not know leave a gap rather than a zero, so
"no data" and "zero" stay distinguishable.

\figtodo{23_profile_attribute_tracks.png, Two attribute tracks below a profile with the envelope overlay visible}

### All properties

**All properties…** at the foot of the Display panel opens the tabbed property
editor over the profile's option object (the dialog **Display Options…** used to
open). It holds every setting, including those the panel's rows do not show.
Everything is live — the plot repaints as you edit.

| Tab | What it edits |
|-----|---------------|
| **Display** | Every profile knob: layer visibility, labels, ground source, 2D inundation, connectivity, flooding indicator, per-type colors, line pens and fill brushes, axis number formats, legend and time label |
| **Sources** | The per-run controls described above |
| **Attribute Tracks** | The track options above (present once tracks are enabled) |

Selected controls worth knowing:

| Group | Controls |
|-------|----------|
| Layer visibility | **HGL line**, **HGL fill**, **EGL**, **Max HGL band**, **Max HGL line**, **Max EGL line** |
| Labels | **Node labels**, **Link labels**, **Inline node labels**, **Orientation** (Vertical / Horizontal / Diagonal) and an explicit **angle** |
| Ground | **Ground source** — Auto / Node rims / Mesh 2D / Terrain DEM |
| 2D inundation | **Show 2D inundation** plus the band's line pen and fill brush; **Show max 2D inundation** plus the maximum's line pen and fill brush |
| Connectivity | **Show branch stubs**, **Show node roses** |
| Flooding | Wedge **radius**, **sweep angle** and **color** |
| Theming | Fill and outline colors per node type and per link type; the virtual-junction pen; soil and bedding fills; a pen per result line and a brush per result fill |
| Axes | Per axis **Number format** (General (%g), Decimals, Significant figures, Scientific, Engineering, Thousands separators or Custom), **Decimals** (0–10) and **Custom format** (a printf format such as `%.2f`, picked from a list or typed) |
| Legend | **Visible**, **Position** (four corners), **Font**, **Opacity**, **Offset** |
| Time label | **Visible**, **Position**, **Color**, **Font**, **Format** (default `dd-MMM-yyyy HH:mm:ss`), **Offset** |

**Export image…** saves the chart as a PNG image, with the tracks when they are
shown. There is no numeric export from the 1D profile window — plot the same attributes in the comparison plot and export from
there.


### 2D mesh profile

**Plot 2D Profile** arms a polyline tool over the mesh: click to add vertices,
double-click or `Enter` to finish, right-click to undo the last vertex, `Esc` to
cancel. The action tells you so in its tooltip, and refuses to arm when the
project has no mesh loaded.

The **2D Profiles** panel draws, along the traced chainage:

- the **bed elevation** sampled from the mesh, with soil fill below it;
- the **water depth** as a fill and a **water-surface (WSE) line**, animated with
  the global time cursor;
- the **maximum-depth envelope** as a fill and/or a line;
- optional **cell boundary** dots marking where the line crosses mesh-cell edges.

Its toolbar carries **Select**, **Zoom In**, **Zoom Out**, **Fit**, **Pan**;
**Marker on map and 3D** and **Drag**; **Save** ▾ and **Saved profiles (n)**;
**Display**; and **Export** ▾ (**Image…**, **CSV…**). **Marker on map and 3D**
shows or hides the section's position marker on the map and in the 3D view; it
starts shown. **Drag** lets you drag the marker along the section, and the
profile's cursor follows, so you can relate a feature in the section to a place on
the map. While **Drag** is on, map clicks away from the section do nothing.

The same tool on the **Mesh 2D** toolbar draws a **2D Mesh Bed Profile** — the
identical chart with no water, useful while you are building the mesh and before
any run exists.

The Display panel's rows for a 2D section are the ground line, soil fill and cell
boundaries; the water surface, depth fill, maximum level and maximum fill; one row
per scalar track; the water table, saturation shading and color bar; and the
marker, legend and time label. **All properties…** keeps the full list, which adds
the X and Y axis number formats and the rest of the legend and time-label groups
of the 1D profile.

\figtodo{23_2d_mesh_profile.png, A 2D mesh profile with the bed; the animated water surface and the maximum-depth envelope}

#### Combined groundwater and overland sections

Use **Series and samples** at the foot of the Display panel to add groundwater
table/base elevations and separate scalar tracks for available surface or SAT/UNSAT species.
Each series chooses its result source, variable, visibility and appearance.
Groundwater remains visible when the surface cell is dry. Concentrations retain
their native units and use separate axes from elevations.

Sources retain their own report times and cell mapping. The sample table shows
requested and effective times, units, values and availability. Static values,
maximum envelopes, unavailable sources and missing report times have distinct
labels; a missing value is not zero. Comparing elevations across different
sources requires a matching declared vertical datum and compatible coordinates.

Choose **Save** to keep its path, sources and configuration in the project, then
save the project. **Analysis → Saved 2D Sections…** reopens it. Closing an unsaved
section does not keep its edits. **Export** ▾ **CSV…** writes samples with source
identity, time, units and status; unknown-unit data is refused for scientific
export. **Export** ▾ **Image…** saves the combined figure.
The cursor can be moved with the keyboard, with series status exposed to
accessibility tools as it moves.

#### How the water surface is drawn at the edges

Two behaviors explain what you see where the water meets dry ground. Neither is a
control you set, but both matter when reading the plot:

- **Free-surface extrapolation.** The profile interpolates the free surface η, not
  a clamped depth, and treats a corner with no valid η as no-data rather than as
  η = bed. A pool against a rising bank therefore stays level instead of climbing
  the bank, and the depth tapers to the exact point where the surface meets the
  bed.
- **Shoreline intercept.** The painted band is closed at the computed
  surface-and-ground intersection rather than at the last sample that happened to
  be wet, so the water tapers to a point instead of ending in a vertical cliff up
  to half a cell short of the shoreline.

Dry gaps between two wet runs are bridged **only** when the gap contains a cell
with no valid surface at all. Two pools separated by a genuinely dry crest stay
split, each flat at its own level; a bridged surface is monotone between its two
wet ends, so water is never painted flowing uphill; and an off-mesh sample inside
a gap blocks bridging across it, preserving a real hole in the data.

Because the map fill and the profile now share the same reconstruction, the
inundation edge you see on the map and the waterline in the profile agree.

### Terrain profile

The **Terrain** toolbar's profile tool traces a polyline over the **active terrain
raster** — the DEM chosen in that toolbar's **Active Terrain** combo. Click to add
vertices, double-click or `Enter` to finish, right-click to undo, `Esc` to cancel.

The **Terrain Profiles** panel uses the mesh-profile chart with no water: ground
elevation only, with **Select**, **Zoom In**, **Zoom Out**, **Fit**, **Pan**,
**Marker on map and 3D**, **Drag** and **Display Options…**.

Elevations are converted from the DEM's raw values into the project's vertical
units using the terrain toolbar's **DEM vertical unit** and **× factor** controls.
Change either and profiles bound to the currently selected DEM re-sample in model
units. Existing tabs stay bound to their original raster when you select another
DEM; trace again to create a profile of the new terrain.

With no terrain raster, on a map with a real-world coordinate system, the profile
can read **Mapterhorn**'s online terrain instead: the area around the line is
downloaded at the worldwide detail (cells of about 19 m at the equator) when you
finish tracing, and the tab is named **Terrain — Mapterhorn**. Nothing is written
to disk or added to the map; the heights are held in memory while the tab is open.
Mapterhorn's heights are in meters and are converted to the project's units.

Whether it downloads follows **Ground → Online terrain when a project has none**
in **Preferences ▸ 3D View**: with **Always**, or when the project's **Ground** is **Online terrain**, it
downloads at once; with **Ask**, it asks each time; with **Never**, the tool asks
for a DEM, as it does on a map nowhere on the Earth.

\figtodo{23_terrain_profile.png, A terrain profile traced over a DEM with the position marker on the map}

## Tips and gotchas

- **Select two nodes first.** It is the fastest route to a profile — the tool
  routes immediately without any further clicking.
- **Many candidate paths means a meshed network.** Add waypoints to narrow the
  search rather than scrolling a long picker.
- **A flat HGL that ignores your run** usually means the wrong sources are
  enabled — check the **Compared runs** rows in the Display panel, or the
  **Sources** tab of **All properties…**.
- **The ground line can come from four places.** If it looks wrong, set
  **Ground source** explicitly instead of leaving it on Auto.
- **The 2D inundation overlay needs an active 2D results layer**, chosen in the
  Analysis toolbar's **2D results** selector. Without one the toggle draws
  nothing.
- **Link tracks are step functions on purpose.** The horizontal segments are the
  data; there is no interpolation between links.
- **Rename a source, and you have renamed the run.** The Sources tab writes the
  scenario name that the comparison plots and the report viewer also show.
- **Profiles export as pictures only.** For numbers, plot the same variables in
  the comparison plot and use its CSV export.

## Related

- \ref manual_results — the results layers and the animation cursor these plots follow
- \ref manual_time_series_plots — the comparison plot that opens from a profile right-click
- \ref manual_running — producing the results; live 1D results extend an open profile
- \ref manual_2d_mesh — the mesh the 2D profile samples; and the mesh-toolbar bed profile
- \ref manual_layers — loading the DEM the terrain profile samples
- \ref manual_selection — selecting the endpoints the router uses
- \ref manual_hydraulics — inverts; rim elevations and the geometry the section draws
