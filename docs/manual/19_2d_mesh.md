@page manual_2d_mesh 19 — 2D Overland Flow: Meshes, Cell Parameters, Boundary Conditions and 1D–2D Coupling

## What you'll do

Build the unstructured triangular mesh the SWMM 6 engine routes surface water
on: prepare a DTM and the vector layers that shape it, generate the mesh (or
import one), edit vertices, edges and cells, assign per-cell roughness, initial
depth and infiltration, set boundary conditions edge by edge, and couple the
mesh to the 1D pipe network. Everything here writes the `[2D_*]` sections of
the `.inp` — inline, or into a sibling `.2dm` file referenced by
`[2D_MESH_FILE]`.

\figtodo{19_2d_overview.png, A generated 2D mesh over a DTM with the 1D network and coupled nodes}

## Where to find it

| What | Where |
| --- | --- |
| **Generate Mesh** (the meshing panel, docked beside the map) | **Model → Generate Mesh**; ribbon **Model** tab, **2D Mesh** group |
| **Add 2D Mesh…** (import a `.2dm`) | **File → Import → Add 2D Mesh…**; ribbon **Home** tab |
| Mesh picker, process picker, selection tools and process commands | The ribbon **Mesh 2D** tab |
| Vertex, edge and cell values | **Properties** (one element, or several of one kind together) and the **Attribute Table** (many) |
| **Select 2D Cells** / **Select Edge** / **Select Vertex** | **Model → Mesh →**; **Mesh 2D** tab, **Select** group (faces **Cells** / **Edges** / **Vertices**) |
| **From Raster…** / **From Shapefile…** (Cell Data) | **Model → Mesh →**; ribbon **Mesh 2D** tab |
| **Assign Infiltration to Selection…** | **Model → Mesh →**; **Mesh 2D** tab, **Infiltration** process group (enabled while cells are selected) |
| **Groundwater Panel** / **Groundwater Model Settings…** / **State & Diagnostics…** (2D groundwater) | **Model → Mesh →**; **Mesh 2D** tab, **Groundwater** process group (faces **Groundwater Panel** / **Model Settings** / **State**) |
| **Assign Groundwater…** | **Model** menu and **Model → Mesh →**; **Mesh 2D** tab, **Groundwater** process group |
| Active terrain raster, vertical unit, invert offsets | The Terrain toolbar |
| **Terrain Profile** | **Model → Terrain Profile**; ribbon **Model** tab |
| **Save Online Terrain as Raster…** | **Model → Save Online Terrain as Raster…**; ribbon **Terrain** tab |
| Which mesh the engine reads; 2D solver options | **Model → Simulation Options…** → *Mesh* and *2D Surface Routing* |

The **Mesh 2D** ribbon tab and its actions are contextual — they appear when
the project has a 2D mesh. None of these commands carry a default shortcut.


## Step-by-step

### Workflow overview

1. Load the DTM raster and any vector layers that should shape the mesh —
   boundary polygon, breaklines, buildings, structures (\ref manual_layers).
2. Check the project CRS and the DTM's vertical unit (\ref manual_crs).
3. **Model → Generate Mesh** — in the panel beside the map, set the terrain,
   the cell sizes and what each layer does, preview the sizes, then **Generate**.
4. Inspect and correct the mesh on the **Mesh 2D** tab: vertex elevations, cell
   parameters, edge boundary conditions.
5. Assign spatially varying cell data from a raster or a shapefile.
6. Couple the mesh to the 1D network — **Auto-couple** or **Remap 1D↔2D**.
7. Set the 2D solver options and turn on 2D reporting
   (\ref manual_simulation_options), then run (\ref manual_running).

### Preparing the terrain

The mesh takes its elevations from a DTM raster added like any other raster
layer (\ref manual_layers). Two things must be right before you generate:

- **Horizontal CRS.** The mesh is built in the model's CRS. When the raster's
  CRS differs, the pipeline builds a mesh→DTM transform and reprojects the
  sampled points, so a mismatch is handled — but a *missing* raster CRS is not.
- **Vertical unit.** The **Generate 2D Mesh** panel reports the DTM vertical
  unit it detected from the raster's CRS metadata and derives a **Z conversion
  (×)** factor from it and the chosen mesh vertical unit. Check both; a
  meters-versus-feet mistake is invisible in the mesh and fatal in the run.

The **Terrain toolbar** carries the active terrain raster used for interactive
editing, in three groups:

\figtodo{19_terrain_toolbar.png, The Terrain toolbar with the active raster; vertical unit and invert offsets}

| Group | Control | What it does |
| --- | --- | --- |
| **Active Terrain** | Raster combo | The raster used for Z sampling and invert estimation; **(none)** disables it. **Online terrain (Mapterhorn)** downloads one, see below |
| **Vertical Units** | **DEM** combo | The DEM's vertical unit — **m (meters)** or **ft (feet)** |
| | **×** factor | Multiplier applied to raw DEM values to reach model vertical units; derived from the two units, editable |
| **Invert Offsets** | **Node Δ** | Signed offset added to the converted DEM elevation for a new node's invert |
| | **Link Δ** | Signed offset applied at each link endpoint, used to estimate conduit slope |
| **Profile** | **Terrain Profile** | Trace a polyline and plot the terrain elevation along it — see \ref manual_profile_plots |

### Saving online terrain for a rough mesh {#manual_save_online_terrain}

Without a DTM of your own, a rough model can take its terrain from the free
[Mapterhorn](https://mapterhorn.com) service. **Save Online Terrain as Raster…**
downloads an area once and adds it to the project as a raster layer, which the
mesher then samples like any other. It is in the **Model** menu and on the
**Terrain** tab, and needs a map with a real-world coordinate system.

| Choice | What it does |
|---|---|
| **Area** | **The model and a margin**, **What the 2D map shows**, or **A box drawn on the map**. **Draw…** hides the dialog until you have dragged a box on the 2D map or the 3D view; `Esc` goes back without one. |
| **Contents** | Shown when the project has an active terrain. **Online terrain only**, or your terrain **with online terrain in its gaps**: one raster to mesh from |
| **Detail** | Cells as large as the 3D view's online terrain (10 to 19 m, worldwide), or half or a quarter of that where the service has finer data |
| **Add to heights** | One value added to every online height, to bring the terrain to your model's vertical datum. Your own terrain is not changed. |
| **File** | A GeoTIFF, beside the project by default. An existing file is never replaced. |

The dialog shows the raster's size and the number of tiles before anything is
downloaded; one raster can take up to 256 tiles. **Save** is also your yes to
that download, whatever the preference for online terrain says. If any part of
the area is missing or the download fails, no file is written.

With **Contents** set to fill your terrain, the raster has your terrain where it
has data, read at the cell size of **Detail**, so a fine DTM loses detail. Around
each gap the two blend over 4 cells. Keep your own DTM for the parts that
need its detail. The new raster joins the DEM list on the **Terrain** tab; choose
it there to use it.

**Online terrain (Mapterhorn)**, last in the Terrain tab's DEM list, does this in
one step. It downloads the model and a margin of 500 m (1,500 ft in US units) at
the worldwide detail into *model*`_mapterhorn.tif` beside the model, and makes it
the active terrain, listed as **Mapterhorn**. Picking it again downloads it
afresh into a new file and takes the earlier one off the map; that file stays on
disk. The list keeps its terrain until the download is done, and **Cancel** or a
failure leaves it as it was. A model that has not been saved, or that has no
network yet, gets the dialog instead. The Terrain tab shows for any map with a
real-world coordinate system, so a project with no raster can start here.

Use it for rough models only. Much of the world comes from a 30 m *surface*
model, so buildings and trees are in the heights, and they can be meters off
your model's datum. Compare them with a few known ground levels, such as
manhole rims, before you rely on the mesh. The file holds heights in meters on
every map, and its properties name the source, the date, the zoom and the value
you added.

### The Generate 2D Mesh panel

**Model → Generate Mesh** opens the meshing panel in a dock beside the map, so the
map stays usable while you set it up: draw a size zone, check a layer, or look at
the size preview. Drag the dock's title bar to move it, or float it as a window.
**Close** (or closing the dock) keeps the settings; choosing **Generate Mesh**
again shows the same panel. The panel belongs to one project window: switching to
another project closes it, and saving the project stores its current settings.

The **Steps** column lists eight pages, top to bottom in the order a mesh is
usually set up:

| Page | What it holds |
| --- | --- |
| **Area and terrain** | The terrain raster and the mesh area. *Advanced:* vertical units and Z conversion, elevation interpolation without a raster, boundary trimming and source limits |
| **Cell sizes** | Minimum and maximum cell size, transition rate, and the **Layers that shape the mesh** table. *Advanced:* sizing rules, minimum delivered edge, local refinement, cell shape |
| **Rivers and channels** | Corridor settings for each row used as a river or channel. *Advanced:* quad modes, required mapped quads, streets, conduit strips, patch planning |
| **Terrain fit** | Refine to match terrain, elevation tolerance, align edges with terrain features, **Thin flat ground** (with slope match). *Advanced:* break-line detection |
| **Pipes and nodes** | Nodes, conduits and subcatchments in the mesh; mapping nodes after generation. *Advanced:* rim elevations, flatten radius, node separation, coupleable nodes, subcatchment IDs |
| **Cell values** | Roughness, initial condition and the region defaults table |
| **Run log** | Messages of the current generation. *Advanced:* cell budget and terrain cache |
| **Constraint preview** | The result of **Preview constraints…** |

Each page shows its everyday settings; **Advanced** at the foot of a page opens
the rest. The output destination and the buttons stay in the footer whatever page
is shown. Generation runs in the background with a progress bar and a live stage
label; **Cancel Generation** stops it cleanly at the next stage boundary.

\fig{19_mesh_panel_area_and_terrain.png, The meshing panel docked beside the map on its Area and terrain page}

**Preview sizes** draws, on the map, the largest cell the size rules allow:
squares coloured from red (fine) to blue (coarse), finer where size zones, refined
features or the transition rate ask for smaller cells. It redraws about half a
second after a size or a layer use changes, and the footer gives an estimate:
"About N cells (±45%), before terrain fitting". The estimate counts the size
field's equilateral triangles over the mesh area plus the extra cells short input
edges force, scaled by factors measured on three example models; it does not
triangulate. Quad areas are counted as triangles, so river quads make the mesh
smaller than the estimate; terrain fitting and a minimum angle above 28° add
cells — above 28° shape refinement can multiply the count several times, and the
footer says so. Turn **Preview sizes** off to take the
squares off the map.

#### Where the old dialog's controls went

| Old place | Now |
| --- | --- |
| Sources: DTM raster, domain | Area and terrain |
| Sources: vertical units, Z conversion; elevation interpolation (no DTM) | Area and terrain → Advanced |
| Quality → Boundaries; Quality → Source limits | Area and terrain → Advanced |
| Sources: boundary polygon, constraining points and lines | Cell sizes → **Layers that shape the mesh** (**Mesh area**, **Fixed point**, **Break line**) |
| Quality → Cell size: minimum, maximum, transition | Cell sizes |
| Quality → Cell size: sizing rules, minimum delivered edge; Local refinement; Cell shape | Cell sizes → Advanced |
| Sources: rivers and channels; Quality → Corridors | Rivers and channels |
| Quality → Quads and regions (quads, mapped, streets, strips, patch planning) | Rivers and channels → Advanced |
| Quality → Terrain accuracy: refine, elevation tolerance; Terrain features: align edges | Terrain fit |
| Quality → Terrain accuracy: tolerance rule, reference, averaging | Terrain fit → **Advanced terrain settings** |
| Quality → Terrain features: detection tolerance, breakline length, maximum breaklines | Terrain fit → Advanced |
| Quality → Cell shape: remove unnecessary vertices (and its advanced settings) | Terrain fit → **Thin flat ground** |
| Sources: 1D geometry influence; 1D ↔ 2D coupling | Pipes and nodes (rim, flatten radius, separation and coupleable nodes under Advanced) |
| Quality → Quads and regions: subcatchment IDs | Pipes and nodes → Advanced |
| Hydraulics | Cell values |
| Quality → Limits: cell budget, terrain cache | Run log → Advanced |

The **Run log** opens when generation starts and remains available afterward.
It lists elapsed times, stages, diagnostics, and separate triangle/quad counts;
working vertex counts can include unused slots and are not cell counts. Open-area
quad generation identifies its second pass explicitly. Overall progress never
moves backward when that pass starts.

Filter warnings/errors or search a stage or message. Select a row to read its
full details, use **Follow latest** after scrolling back, and **Copy log** or
**Export…** to save retained messages as text or JSON Lines. The log keeps at most
10,000 rows and combines repeated progress updates. Any messages omitted by the
retention limits are counted in the display and export. Each generation has its
own log; export it before selecting **Generate again** if you want to retain it.
Exception highlighting selects at most 10,000 cells; the final report retains
the total count and states when the highlighted set is a sample.

The final report distinguishes completion, completion with exceptions, cancellation,
failure, and a resource limit. A resource-limited candidate is **not applied** to
the project; the previous mesh remains available. Review its report and adjust
the cell budget or requested resolution before generating again. Successful
generation leaves the panel open for review.

**Area and terrain page**

| Control | What it does |
| --- | --- |
| **DTM raster** | The raster sampled for elevations; **(none)** falls back to interpolating from junction rim elevations |
| **DTM vertical unit** (Advanced) | Read-only, auto-detected from the raster CRS |
| **Mesh vertical unit** (Advanced) | **Automatic (as the engine reads the mesh)**, **Meters (m)** or **Feet (ft)**. The engine reads elevations in meters when the model's coordinate system is in meters (the mesh is written as SI), else in the model's length unit; another choice is refused, as is a coordinate system in any other unit (feet with SI flow units, for example). Rims and the initial depth are converted to it |
| **Z conversion (×)** (Advanced) | Multiplier applied to every raw DTM Z before it is written to the mesh; recomputed from the two units above, editable |
| **Domain** | Read-only summary of the meshing domain (the model extent when no layer is used as **Mesh area**) |

**Cell sizes page — Layers that shape the mesh**

One table lists every feature layer of the project and the SWMM subcatchments.
**Use as** says what a layer does to the mesh; the choices offered follow the
layer's geometry.

| Use as | What it does | Geometry |
| --- | --- | --- |
| **Not used** | Nothing | Any |
| **Mesh area** | The mesh covers these polygons; interior rings become holes. With no mesh area the domain is the SWMM model's bounding rectangle plus 5% | Polygons, subcatchments |
| **Size zone** | No cell touching a polygon is larger than its **Largest cell** | Polygons |
| **Region** | Outlines become cell edges and tag the cells; four-sided regions get quads | Polygons |
| **Building (hole)** | Leaves these polygons out of the mesh, so water flows around them and roofs can drain to the cells beside them (\ref manual_roof_cells) | Polygons |
| **Break line** | Cell edges along every line (breaklines, walls, curbs, road centerlines) | Lines |
| **River or channel** | Rows of quads along the selected lines; set them on **Rivers and channels** | Lines |
| **Fixed point** | A mesh vertex at every point | Points |

**Largest cell** is the size of a size zone, or a cap on the cells along a line or
around a point; blank means no cap. **Use Z** takes elevations from 3D features.

**Draw size zone on map** starts drawing a polygon in the "Mesh size zones" layer
(created the first time) with the size beside the button; the panel stays open,
and the drawn layer is used as a size zone. **Simplify footprints to the minimum
cell size** generalizes polygon outlines that are finer than the minimum cell size.

**Rivers and channels page — corridors.** Select centerlines, or the two bank lines
of a channel, on the map and choose **Add selected features**; each corridor is a row
of the table below the form, where its values can be changed.

| Field | What it does | New corridor |
| --- | --- | --- |
| **Corridor input** | **Centerline with width**, or **Bank pair**, whose width comes from the two banks | Centerline with width |
| **Total width / Width field** | Centerlines only: one width, or a numeric field per feature | 10 |
| **Across cells** | Cells across the width | 2 |
| **Cell shape (length ÷ width)** | Each cell is this many times as long as it is wide, from 1 to 5, so the rows follow the channel. A bank pair shortens cells where the channel bends (no cell turns the flow by more than 15°) and where a bank would stray more than a tenth of the width from a cell edge. **0** spaces cells by **Along spacing** instead | 3 |
| **Along spacing** | Used when **Cell shape** is 0; 0 keeps the line's own vertices | 0 |
| **Manning's n** | Roughness of the corridor's cells, from 0.001 to 1; blank uses the n on **Cell values**. Rows with the same region tag must have the same n | Blank |
| **Fit channel cells to the terrain** | On: with **Unified patch planning** or a tolerance that scales with cell size, the corridor's cells are held to the terrain tolerance like other cells, and generation stops with a message where they miss it. Off: the cells keep the corridor's layout where the ground is rough, and the Run log counts them | On |
| **Region tag** | Tags the corridor's cells; blank tags them by feature | Blank |

Corridors saved before **Cell shape** existed load with shape 0, the default n and
terrain fit on, so they give the same mesh.

**Pipes and nodes page — 1D geometry influence** — these shape the PSLG only; the 1D–2D
coupling itself is authored after generation.

| Control | What it does |
| --- | --- |
| **Nodes (junctions, inlets, outfalls, storage, dividers) → Steiner vertices (tag = node id)** | Pins a mesh vertex at every node of every type except virtual junctions, which are split points on a conduit with no rim of their own. **On by default**; the minimum node separation below keeps close node clusters such as weir and orifice endpoints from forcing tiny cells |
| **Conduits → constraint segments (marker = conduit id)** | On by default; mesh edges follow the pipe alignments |
| **Subcatchments → triangle regions (tag = subcatchment id)** | On by default; each subcatchment becomes a tagged mesh region, which is what gives the region-defaults table its rows |
| **Use node rim elevation (invert + max depth) instead of terrain** | Nodes take their rim elevation rather than the sampled terrain. **On by default** |
| **Flatten terrain within radius** | Forces every terrain or refinement vertex within this radius of a node to that node's rim elevation, removing the slivers that terrain/rim misalignment creates. **(off)** at 0 |
| **Enforce minimum node separation** | A node candidate closer than this to an already-kept node is not pinned as a vertex; it stays in the coupling list and the post-generation mapper couples it to its containing cell instead. **On by default** |

**Pipes and nodes page — 1D ↔ 2D coupling**

| Control | What it does |
| --- | --- |
| **Map model nodes to the mesh after generation** | Runs the node→mesh mapper once mesh generation finishes. Independent of the junctions-as-Steiner box, and re-runnable later from the toolbar's **Remap 1D↔2D** |
| **Map only coupleable nodes** | On by default. Filters out nodes whose effective structure is `NONE`; does not change the geometry-influence controls above |
| **Set coupleable…** | Opens the node selector to stage eligibility and structure changes, filter by category/name or map selection, and Apply as one undo step. The readout reports eligible nodes; it is not a count of successful spatial mappings |

**Area and terrain → Advanced — Elevation interpolation (no DTM)** — the whole
group is disabled while a DTM is selected.

| Control | What it does |
| --- | --- |
| **Method** | **Inverse distance weighting (IDW)** or **Natural neighbor** |
| **NN variant** | **Sibson (area-stealing)** or **Laplace (edge-ratio)**; natural neighbor falls back to IDW outside the seed convex hull |
| **IDW power** | Shepard exponent |

\fig{19_mesh_panel_cell_sizes.png, The Cell sizes page with the cell size limits above the layers table}

**Cell sizes and Terrain fit pages — Resolution and terrain accuracy**

Only the selected page scrolls; the Steps column and the buttons remain
available. The region and corridor links in Local refinement open the
corresponding page.

The constrained Delaunay generator starts with coarse cells and inserts vertices
where size, angle, geometry or terrain accuracy requires them. It compares the
actual triangle surface with valid samples of the selected terrain reference. A constant
slope can therefore be as coarse as flat ground. The retired normal-dot-product
node-removal controls are no longer used.

| Control | What it does | Default |
| --- | --- | --- |
| **Minimum target cell size** (Cell sizes) | Stops discretionary size and terrain refinement at this scale. Required geometry and shape repair can produce smaller cells, reported after generation | 20 ft / 6.096 m |
| **Maximum target cell size** (Cell sizes) | **No limit** or an independent length in ft/m. No limit allows coarsening wherever terrain, geometry and local targets permit | No limit |
| **Refine near selected features** (Cell sizes → Advanced) | Optional extra refinement near included nodes, lines and rings. Its target inherits the minimum or uses a custom length. Source geometry remains included when this is off | Off |
| **Refine to match terrain** (Terrain fit) | Refine actual triangles against the selected DEM reference | On |
| **Elevation tolerance** (Terrain fit) | Allowed vertical deviation. Automatic estimates the larger of 0.1 m and three detected whole-unit elevation increments; the resolved value is reported | Automatic estimate |
| **Terrain reference** (Terrain fit → Advanced terrain settings) | **Averaged DEM** or **Full DEM**. Averaging follows the minimum target unless a custom scale is chosen in Terrain accuracy | Averaged DEM |
| **Align edges with terrain features** (Terrain fit) | Detect ridges, banks and slope breaks as constrained mesh edges | On |
| **Break-line detection** (Terrain fit → Advanced) | Independent breakline detection tolerance, minimum line length and line count | Breakline estimates automatic; minimum length four times minimum target |
| **Size transition rate** (Cell sizes) | Background-field growth; verified/strict rules also audit the ratio of nominal sizes across shared cell faces. Any finite value at least 1.05, with no fixed upper cap | 2 |
| **Advanced terrain settings** (Terrain fit) | Terrain refinement method and direct DEM reading | Adaptive elevation error; use a local copy |

**Hierarchical (refinable)**, the fourth **Terrain refinement method**, builds the
mesh at the target cell size with no terrain sizing of its own, then splits every
cell whose terrain error exceeds the **Elevation tolerance** into four, level by
level, up to **Largest refinement level** (1 to 4), through the engine's refinement
forest (2:1 balance, green closure). Each new midpoint takes the terrain elevation
at that point, and the Averaged DEM is averaged at the finest cell size by default.
The mesh keeps its refinement tree (`[2D_REFINEMENT]`), so the engine can coarsen it
where the water is flat and return to the authored cells where it is not. The
results of such a run (`AMR DYNAMIC`) offer a **Surface — Refinement level (derived)**
field: the tree level of the run cell holding each cell at each report (0 for a base
triangle; a cell kept as authored shows its own level). Such a
mesh is all triangles: automatic quads are off for the run and authored quad regions
or patches are refused. The summary reports the cells the level cap left above the
tolerance. A channel burn changes cells, so it drops the tree and says so. A tree
that no longer matches the cells is ignored with a warning under `AMR OFF`; under
`AMR DYNAMIC` the run stops at start. Regenerate to restore it. The run mode and its
tolerances are on *Simulation Options* › *2D Surface Routing* › **Adaptive Mesh**.

**Sizing rules**, on **Cell sizes → Advanced**, selects a versioned contract. **Legacy
targets** retains saved construction behavior. **Verified sizes — report
exceptions** applies footprint size limits and bounded local repair, then reports
unresolved limits. **Strict sizes — refuse unmet limits** uses the same
construction and refuses a candidate that fails a delivered size, transition or
separately requested edge-floor requirement. Old settings load as legacy; changing
the mode is explicit and is saved in project options and Preferences.

In verified/strict rules, nominal size is the equilateral side with a triangle's
area, `sqrt(4 A / sqrt(3))`, or the square side with a quad's area, `sqrt(A)`.
**Maximum target cell size** bounds that metric. **Minimum target cell size**
still controls discretionary refinement and is advisory for delivered cells.
**Minimum delivered edge** is a separate optional geometric floor. Strict mode
refuses a protected source edge already shorter than that floor before meshing.
It reports other unresolved edge-floor conflicts after construction.

The construction cap uses a conservative bound over the whole cell bounding box,
including interpolation support samples and the bounding boxes of explicit local
regions. This can refine more ground around a narrow or nonrectangular region;
it avoids missing fine requests between the centroid and the cell edges. A
compact minimum pyramid accelerates field queries. The new nominal cap does not
use the legacy 1.22 spacing calibration.

After ordinary refinement, smoothing, terrain insertion and optional coarsening,
up to two local repair passes (at most 200,000 additional vertices) address size
and triangle-to-triangle transition failures. The job cell budget remains a hard
resource ceiling. Constraints retain their coordinates; ordinary constrained
edges may be subdivided and fixed quad stations remain fixed. Changed triangle
terrain errors are checked during repair and the finished mesh receives the
existing final terrain check. Fixed quads are not rebuilt in this pass: remaining
quad or interface conflicts are reported, and strict sizing refuses them.

The independent final audit measures every cell and shared face, including mixed
triangle/quad interfaces. It reports advisory undersized nominal cells, actual
edge-floor conflicts, global/footprint maximum exceedances and transition faces.
Examples identify cell/neighbor IDs and locations; highlighted exceptions use
the existing bounded selection. Invalid connectivity, cancellation or audit work/
memory exhaustion prevents acceptance. A successful sizing audit certifies these
size metrics; it is not a general mesh-overlap or terrain certificate.

Sizes describe characteristic cell spacing, not a guaranteed length of every
edge. A 20 ft minimum target and a 0.5 ft elevation tolerance describe different
quantities: horizontal mesh spacing and vertical terrain discrepancy. Raising
elevation tolerance no longer changes breakline detection. Large elevation
changes across a planar hillside do not themselves constitute interpolation
error.

**No limit** removes the global upper size target. Terrain accuracy, geometric
constraints and selected local targets still determine the mesh. Use an explicit
maximum when terrain error alone does not describe the resolution you need.
Changing a feature target does not change the maximum.

The averaged reference requires a writable project mesh cache. If that reference
cannot be prepared, generation stops with an explanation instead of silently
using full-resolution terrain. The result reports the actual averaging block.

Choose an explicit tolerance appropriate to the DEM and the features that matter
to the model. Automatic tolerance is a starting value, not an estimate of DEM
survey accuracy. For meter-quantized SRTM it resolves to 3 m. Small channels,
crests or walls absent from the DEM need authored geometry or a better terrain
source. The error check does not claim knowledge of terrain between source
measurements.

**Shape, boundaries and resource limits**

| Control | What it does | Default |
| --- | --- | --- |
| **Minimum angle** (Cell sizes → Advanced) | Smallest requested triangle angle; constrained acute corners and fixed strips can prevent it. Above 30° with **Seed near-equilateral points** on, and near 33° in any case, shape refinement can cascade and give several times the cells the sizes ask for; the cell estimate holds up to 28° | 28° |
| **Prioritize worst triangle angles** (Cell sizes → Advanced) | Process poor angles first; turn off to compare FIFO refinement | On |
| **Shape passes** (Cell sizes → Advanced) | After thinning, passes that move free vertices toward equilateral triangles when the move keeps every check: the minimum angle, local sizes and, with terrain fitting, the elevation tolerance. Constraint, node and quad-region vertices never move. They add no cells. Settings saved before this control existed load with it off | 3 |
| **Quads between facing break lines** (Rivers and channels → Advanced) | Build aligned quads in suitable streets and ditches | On |
| **Conduit quad strip width / region layer / corridors** | Explicit local alignment and spacing requirements | 10 ft / 3.048 m conduit strips; no region override |
| **Conduit strip cell shape** (Rivers and channels → Advanced) | Largest length over width of conduit strip cells; the cell size along the conduit still caps the length | 2 |
| **Trim boundary vertices: max turn / max deviation** (Area and terrain → Advanced) | Simplify boundary, hole and auxiliary-line geometry within the requested deviation | 5° / minimum target ÷ 10 |
| **Cell budget** (Run log → Advanced) | Stop refinement and report the unmet requirements at the resource limit | 20,000,000 |
| **Terrain cache** (Run log → Advanced) | Budget per DEM-tile or feature-mask cache. **Automatic** uses one eighth of physical memory, from 256 MiB to 8 GiB. A larger cache speeds up large DEMs and never changes the mesh. Large feature masks spill to disk; mesh arrays, summaries and feature chains use additional memory | Automatic |

**Off (triangles only)** disables all generated quad sources, including conduit
strips and four-sided regions. Region outlines, tags and local sizes still apply.
A prebuilt quad patch conflicts with this mode: remove the patch or enable quads.
The mixed modes prefer quads where they fit; they do not target a quad percentage.

On **Rivers and channels → Advanced**, choose **Unified patch planning** to plan
mapped regions and open blocks before triangulating the remaining area. This
selects verified sizing unless strict sizing is already active. Saved projects
keep legacy routing until changed.

| Cell choice | Unified behavior |
| --- | --- |
| Global triangles only | Every generated region/strip uses triangles; an explicit required quad is a conflict |
| Region `cells=triangles` | Keep that region triangular, overriding the panel's default requirement |
| Region `cells=auto` or empty | Prefer a mapped patch where geometry, size, angle and terrain permit; otherwise retain its outline and fill with triangles |
| Region `cells=required_quads` | Require a conforming mapped patch; stop with a reason if bounded repair cannot meet its limits |
| **Require mapped quads in selected regions** | Apply the hard requirement to selected regions unless their feature explicitly requests triangles |

Matching full logical sides share the same exact stations, including authored
junctions. Partial sides must already have matching atomic subdivisions; otherwise
split the source region into conforming pieces. Mapped candidates currently need
four logical sides. A region containing a hole or crossing a protected line uses
triangles, or is refused if required. Required points must be incident to delivered
cells. Lines, boundaries and holes retain their constraints.

The planner allows up to three subdivision repairs and three exceptional
regeneration retries. It refines triangular neighbors of fixed patch edges where
possible. A preferred patch with an unresolved interface conflict falls back to
triangles; a required generated patch can receive finer stations. A prebuilt patch
has fixed stations and is refused if they prevent a valid transition. Each mapped
patch is limited to 250,000 cells; larger required regions need conforming pieces.
This keeps each patch operation bounded while allowing a much larger total mesh.

The Run log records decisions for up to 100 regions and totals for the remaining
regions. The result reports quad shares by **cell count and area**, without a target
percentage. Full delivered geometry, sizing and terrain checks still run after
assembly. These checks do not guarantee every triangle's requested angle or terrain
tolerance; inspect the reported exceptions and strict-size outcome.

On **Area and terrain → Advanced → Boundaries**, **Default geometry policy** controls source cleanup:

- **Use existing trimming settings** keeps the previous trimming and footprint-handling recipe.
- **Preserve authored geometry** skips discretionary source trimming and footprint generalization.
- **Bounded simplification** removes redundant source vertices within the XY/elevation and ring-area limits. It checks each proposed shortcut against the original span, other constraints, holes and mandatory points. Conflicts keep the original geometry. The maximum-turn control protects significant corners; zero permits only collinear removal.

Preserve and bounded modes retain closely spaced constraint coordinates rather
than welding them at the minimum target size. Conduit paths retaining more than
two vertices use plain constrained edges so strip resampling cannot discard
authored vertices. Quad-region
and prebuilt-patch outlines remain protected. Invalid protected holes stop the
run so their source can be repaired. Lines with a mixture of inside/outside
vertices must be clipped to the domain first; these modes refuse the previous
behavior of deleting outside intermediate vertices and straightening the path. Geometry mode is saved with the project;
existing recipes keep their previous mode until changed.

In preserve/bounded modes, auxiliary line features can override the default through `mesh_simplify`
(`inherit`, `preserve`, or `simplify`), `mesh_xy_tol` (mesh horizontal units), and
`mesh_z_tol` (mesh elevation units, after the configured source conversion). Invalid
override values stop the run. **Area and terrain → Advanced → Source limits** sets preserve/simplify
and optional XY, elevation, corner, ring-area and clearance limits for a boundary
source or line layer. These limits are used only when the **Boundaries** default
geometry policy is **Preserve authored geometry** or **Bounded simplification**;
the page links back to it otherwise. An unchecked limit inherits the **Boundaries** default. Feature attributes
take precedence over the source settings. Conduits inherit preservation unless
explicitly changed. Selecting a source here does not include it: give the layer a use
in the **Cell sizes** layers table. These overrides are saved with the project in physical units;
changing display units does not change the limits. Unavailable saved sources
remain listed so their settings can be reviewed or reset.

Exactly shared original segments are assembled into shared chains and simplified
once under the stricter owner limits. Preserve wins; ring-area rejection restores
the whole connected shared component. Differently sampled overlaps are retained
conservatively. Work or memory limits also retain the original constraints.

The run log identifies source
layer/feature IDs, removals, deviations, area changes, rejected shortcuts and
rollbacks, with bounded examples. The library API additionally returns retained
source-vertex mappings. An independent preparation audit checks the full geometry,
and a delivered-mesh audit checks required paths against actual incident cell
edges, including domain/hole sides and retained authored elevations. A failed or
incomplete audit prevents adoption. This checks constraints; it is not a general
proof that arbitrary cells never overlap.

**Preview constraints…** runs preparation and its audit, then opens **Constraint
preview** without generating or replacing a mesh. Compare the prepared original
paths (blue dashed), proposed paths (green) and removed samples (red); select a
source row to focus, or use **Fit overview**. Drawing is capped at 50,000 vertices
and 500 features, with sampled display explicitly labeled. Counts and audits use
the full geometry. Changing an input marks the preview stale. Polygon preparation
may dissolve selected polygons before this comparison, so the overlay compares
prepared constraints rather than the undissolved GIS features.

\fig{19_mesh_panel_terrain_fit.png, The Terrain fit page with terrain accuracy and terrain features}

**Remove unnecessary vertices after refinement**, on **Terrain fit → Thin flat
ground**, optionally reduces cell count while retaining the minimum-angle rules, local target size and
certified elevation tolerance. It never removes the mesh's input representation
of a feature: node pins, constraint vertices and quad-region vertices are retained.
Only free vertices added during meshing can be removed. Triangle-only regions
remain eligible for coarsening under their local size limits; only actual mapped
quad patches protect their interiors. Unknown DEM coverage
prevents removal. Advanced coarsening settings limit reconsideration to 1–10
attempts per vertex (3 when enabled). The option is off by default and stays off
when older projects are loaded. The results show removed vertices and triangles,
rejection counts and elapsed time. A vertex can be reconsidered after a neighboring
removal, so rejection counts are not unique vertex counts. With **No limit**, flat
open areas can become large triangles; set a maximum target when their size matters.
The log distinguishes unavailable terrain certification, no eligible free vertices,
and attempted removals that were all rejected by the geometry or accuracy checks.

**Slope match**, under **Thin flat ground**, keeps a vertex when removing it would
tilt a cell more than this angle away from the terrain's slope under it: the
largest angle between the cell's normal and the terrain normals of the raster
samples inside it, with elevations scaled by the vertical unit. Gentle swales
and road crowns then stay even where they are within the elevation tolerance.
**off** (0) by default; it needs adaptive terrain fitting on a terrain raster and
is turned off for a run without one, with a note in the Run log. The Run log
reports the removals it refused, the shape-pass moves, and the share of triangles
near equilateral (angles from 45° to 75°) and of quads near rectangular (corners
from 80° to 100°).

Final verification uses the exported geometry and elevations. Fixed strips,
minimum spacing, missing DEM data or prescribed rim elevations may prevent the
requested tolerance. The result then includes counts and example locations;
model elevation offsets are distinguished from insufficient terrain resolution.
The final **Run log** report separates requested targets from achieved
edge lengths, shape, terrain error bounds and resource limits. **Highlight
exception cells** marks cells with short edges, small angles, terrain exceedances
or unknown coverage on the map. An upper error bound is not an exact measured
maximum. Verification of an averaged reference does not certify detail removed
from the original DEM.

Existing projects migrate their multiplier to an explicit finite maximum, and
copy their old elevation tolerance into an independent breakline threshold.
Saved values, including 20 ft tolerances, are retained. The stronger minimum
stop can change regenerated meshes; existing mesh files are not changed merely
by opening the panel.

The panel remembers its settings when closed, including **Close** without
Generate. It reloads them on reopening; saving the project also stores them in
the `.oswp` sidecar. Distances are stored in canonical units, and layer choices
use stable layer identifiers. The last generation's cell count and terrain
result appear on the Cell sizes page.

**Cell values page — Initial cell values**

| Control | What it does | Writes |
| --- | --- | --- |
| **Roughness (Manning's n)** | Written to every generated cell | `[2D_TRIANGLES]` MANNINGS_N |
| **Initial condition** — **Depth** | Standing water depth at the start of the run; 0 starts the cell dry | `[2D_TRIANGLES]` INIT_DEPTH |
| **Initial condition** — **Water surface elevation (HGL)** | Water surface elevation at the start of the run, on the mesh's vertical datum. Cells whose bed is above it start dry | `[2D_INITIAL_HGL]` |

With **Water surface elevation (HGL)** selected, the region table's initial-condition
column also holds elevations, so each region can start at its own level. The
engine turns the elevation into a depth cell by cell and never produces a
negative depth: a cell whose bed is above the elevation simply starts dry.

**Region defaults** — one row per region tag the mesh will carry (subcatchment
tags, when **Subcatchments → triangle regions** is on), plus a `*` row that is
always present and always first. Columns: **Region**, **Manning's n**,
**Initial depth**, **Method**, **P1 … P5** and **Destination**.

- The `*` row's **Manning's n** and **Initial depth** cells are a read-only
  mirror of the two spin boxes above; a project where you never touch the table
  produces exactly the mesh it would have without it.
- **Blank means inherit.** A region row shows the inherited `*` value in italics
  until you type into it, and only rows you actually filled in are stamped onto
  their cells.
- **Method** is the per-region infiltration model: **None**, **Horton**,
  **Modified Horton**, **Green-Ampt**, **Modified Green-Ampt**, **Curve
  Number** or **Constant**. The P1…P5 headers retitle themselves from the
  method, and parameter cells the method does not use render `—` and refuse
  edits. Parameters are in **project units** — the same numbers you would type
  into `[INFILTRATION]`.
- **Destination** is the fate of infiltrated water. Only **Lost** is accepted by
  the engine in this release; the others are shown disabled.
- Infiltration follows the engine's inheritance rule — *per-cell override →
  region tag row → `*` row → none* — so region rows go to
  `[2D_INFILTRATION_DEFAULTS]` verbatim and are never flattened into per-cell
  rows. A table where every row is **None** writes no `[2D_INFILTRATION*]`
  section at all.
- A row that names a method but leaves one of that method's parameters blank is
  rejected with a message naming the region.

**Output (footer)**

| Control | What it does |
| --- | --- |
| **External .2dm** | Writes a standalone `.2dm` referenced by `[2D_MESH_FILE]` in the `.inp` |
| **Inline in .inp** | Embeds `[2D_VERTICES]`, `[2D_TRIANGLES]` and the rest directly in the `.inp` |
| **Mesh file** / **Browse…** | Destination path; defaults to `<project>.2dm` |

The generated file carries `;; SOURCE_CRS:` and `;; UNITS:` header lines so it
is self-describing. Freshly generated meshes are renumbered along a Hilbert
curve of their triangle centroids — the engine's cell index is the file line
order, so spatial neighbors being index-adjacent measurably helps both the
solver's cache behavior and the map renderer. It is a pure permutation: the
geometry and every per-element attribute are unchanged.

#### Shared line and boundary vertices

Under **Preserve** or **Bounded** geometry policies, a line may end exactly on a
boundary vertex or edge. Independent lines may share a junction or overlap a
boundary segment in either direction. Adjacent domain polygons may share an
edge. These contacts are accepted without moving authored coordinates. Shared
edges receive matching generated subdivisions and are checked against the
combined meshing domain and holes. Nearby distinct vertices remain distinct;
strict minimum-edge requirements may therefore identify a real sizing conflict.
Self-intersecting rings, genuinely outside source geometry and missing required
edges still produce errors.

The independently buildable native meshing API and streaming codecs are described
in [MeshKit's native API](https://github.com/HydroCouple/Meshkit/blob/v0.3.0/NATIVE_API.md). Native triangle/mixed jobs, mapped planning, source cleanup, size fields, bilinear terrain checks, MKB and SMS 2DM I/O work without Qt. The GUI's planning, sizing and constraint facades use those same implementations. [Python bindings](https://github.com/HydroCouple/Meshkit/blob/v0.3.0/python/README.md) provide owned array views, progress and cancellation. MeshKit is Apache-2.0 under the rights holder's recorded authorization; this GUI remains GPL.

### Resolution-weighted terrain and removal order

Existing projects retain constant elevation tolerance and the existing flatness
order. These new choices are opt-in and select verified sizing when needed.

On **Terrain fit → Thin flat ground**, enable **Remove unnecessary vertices after
refinement**, then open **Advanced coarsening settings → Removal order →
Resolution and flatness**. The order favors redundant sampling relative to the
prescribed target and uses compatible physical units for facet normals. It keeps
one queue entry per vertex. Switching the checkbox off disables removal. The
order does not grant permission to remove a boundary, hole, line, node, or fixed
patch vertex, or to exceed the target size, angle, or terrain checks.

On **Terrain fit → Advanced terrain settings → Tolerance rule**, choose **Scale with target
cell size (experimental)**. Under **Advanced terrain settings**, set the target
size at the reference tolerance, an optional smallest tolerance, and a largest
tolerance. Zero largest tolerance uses the ordinary elevation tolerance. The
linear rule is:

```text
allowed error = clamp(reference tolerance × prescribed target / reference size,
                      smallest tolerance, largest tolerance)
```

For a reference tolerance of 0.10 m at a target size of 10 m, targets of 2 m and
10 m allow 0.02 m and 0.10 m respectively. Coarser targets remain capped at
0.10 m unless a larger cap is explicitly entered. A zero floor does not impose
an extra lower clamp. These are tolerances against the chosen DEM reference;
they do not establish physical accuracy beyond the source data.

The smallest target over the full cell footprint governs the tolerance. Narrow
fine regions cannot disappear between samples. For directional regions the
finer prescribed direction is used, without forcing nominal quad sizes to that
finer isotropic size. Bounding boxes can conservatively tighten nearby ground.
Unbounded target areas use the cap. The prescribed field stays fixed during
removal, so deleting vertices cannot relax the error allowance.

Refinement, preferred/fixed quad checks, removal certificates, and final delivered
terrain checks use this same rule. Unknown coverage rejects removal. Required
fixed patches are refused when their stations cannot certify the requested
terrain tolerance; preferred patches can use triangles. Minimum spacing, fixed
geometry, or a resource limit can still leave terrain exceptions. Inspect the
Run log's applied tolerance range, largest error/tolerance ratio, and highlighted
cells. Strict sizing remains a separate size/edge/transition setting.

Weighted tolerance requires an adaptive terrain reference and a selected DEM.
Turning terrain refinement off deactivates the weighted rule. The rule selector
remains available when a raster is removed, allowing a saved weighted request to
be switched back to constant tolerance. Averaging changes the reference itself;
weighting cannot recover detail already removed from it.

### Burning channels into an existing mesh

Generate or import a mesh first, then choose **Burn Channels…** in the Model
tab's **Mesh 2D** group or the Mesh 2D tab's **Mesh** group. The tool uses the
active mesh and the model's open-channel cross-sections. A DEM is not required:
the surrounding elevations come from the existing mesh.

Select all open channels, a query such as `link_tag = 'creek'`, or a list of
conduit IDs. Closed pipes are excluded. Channels are clipped to the mesh
boundary and its holes; outside intervals stay in 1D.

| Control | Meaning |
| --- | --- |
| Channel cell size | Target along-channel spacing; zero matches the existing mesh |
| Minimum spacing divisor | Minimum row and column spacing is cell size divided by this value (default 4); this is not a strict aspect-ratio guarantee |
| Minimum burn half-width | Within this width, replace existing elevations; farther out, lower elevations only |
| Maximum incision | Limit the cut below the existing surface; zero is unlimited |
| Channel elevation tolerance | Report deviations from the authored section, in meters |
| Maximum total mesh cells | Limit the complete result, including retained cells and quads |
| Use quadrilaterals where they fit | Use quads in regular channel runs and triangles near boundaries and confluences |
| Replace burned channel intervals in the 1D model | Remove replaced intervals, retain outside intervals and create interface couplings |

The tool opens local cavities around the selected channels, inserts the channel
cells and stitches them to the retained mesh. Domain and building outlines stay
fixed. Vertical banks become ramps at least one minimum-spacing cell wide.
Cells outside the affected area retain their attributes; boundary conditions,
existing couplings, infiltration overrides and layer display settings are
carried forward. An interior edge assignment that cannot be retained is reported.

If a cavity cannot be stitched within the limits, its original cells remain and
only channel elevations are painted on its vertices. The result reports this
fallback, channel elevation error, and before/after counts of poor-angle cells.
Accuracy warnings do not prevent applying a valid mesh. Inspect these warnings
before relying on the replacement's hydraulic behavior.

With 1D replacement enabled, unreferenced interior junctions are removed.
Delivery points, storage and other protected nodes are preserved; interfaces
receive mesh couplings. A junction with one surviving link becomes a coupled
outfall without changing the surviving pipe's invert or offsets. The model and
mesh must use the same CRS for 1D replacement. Unsupported saved cell-indexed
sections are refused before work starts. Every required interface must have a
mesh coupling; if one cannot be connected, the operation leaves the mesh and
1D network unchanged.

The mesh and network changes form **one Undo operation**. Undo/Redo restores
both, including after saving. Applying a burn changes the in-memory model;
**Save** or **Save As** writes the channel deletions and updated mesh to disk.
Cancellation and model changes during processing
prevent adoption of the result. Generate Mesh has no channel-burn stage.

**Optional raster output** is off by default. Enable **Also prepare a burned DEM
copy and report**, choose a source DEM and its elevation-unit conversion (1 for
meters, 0.3048 for feet), and optionally select an output folder. The operation
stages a VRT, changed-pixel GeoTIFF tiles and a CSV report. Project **Save**
publishes them together; the source DEM remains unchanged. Export failure leaves
the mesh and network unchanged. By default outputs go into `terrain/` beside
the model, with a unique filename suffix.

Use the bundled **Channel Burn at the Study Boundary** example for the separate
generate → burn → undo/redo → save/reopen workflow.

### Importing an existing mesh

**File → Import → 2D Mesh** loads an OpenSWMM `.2dm` file and attaches it to the
active project as a mesh layer. The file dialog offers `*.2dm` (and *All
Files*); this build reads no other mesh format — convert externally if your
mesh comes from another tool. The import runs asynchronously with the progress
bar; the outcome is reported in the **Message Logs** panel.

The *Mesh* page of **Model → Simulation Options…** is where you choose which
mesh the engine actually reads when a project has several — see
\ref manual_simulation_options.

### The Mesh 2D ribbon tab

**Select** on the map's tool wheel, on every map and every tab, returns to the
general selection tool. While this tab is current the wheel's outer ring also offers
**Select Cells**, **Select Vertices**, **Select Edges** and **Mesh Profile**. Use it to switch back from **Select
Vertex**, **Select Edge** or **Select 2D Cells** without changing ribbon tabs.

\fig{19_mesh2d_ribbon.png, The Mesh 2D ribbon tab with the Mesh; Process; Select; process; Cell Data and Profile groups}

The tab reads left to right: pick the mesh, pick the process, select elements,
then use that process's commands. It holds pickers and commands only. Values are
edited in **Properties**, for the elements you selected, and in the **Attribute
Table**, for many elements at once, so the tab keeps its width whatever you
select. Every command is also under **Model → Mesh →**.

| Group | Contents |
| --- | --- |
| **Mesh** | **Mesh:** the active mesh every other command acts on · **Auto-couple Nodes** · **Remap 1D↔2D** · **Burn Channels**. The elevation under the cursor is shown in the status bar |
| **Process** | **Surface Flow**, **Infiltration**, **Groundwater**, **Surface Quality**, **Snow** or **Heat**. The next group shows that process's commands when it has any. Surface Flow values are edited in Properties or the Attribute Table, so it has no command group. A process that is switched off reads, for example, "Snow — off", and its tooltip says where to switch it on. **Model → Mesh → Process** offers the same choice |
| **Select** | **Cells**, **Edges** and **Vertices** tools · **Clear Selection** · **Edit in Table**, which opens the Attribute Table on the selected element kind |
| *Process group* | **Infiltration:** Infiltration to Selection…, Review Ownership… · **Groundwater:** Groundwater Panel, Assign Spatial Values, Model Settings, State · **Surface Quality:** Surface Quality…, Assign Surface Quality… · **Snow:** Assign Snow… · **Heat:** Heat Properties from Raster… |
| **Cell Data** | **From Raster…**, **From Shapefile…** |
| **Profile** | **Mesh Profile**, the bed and terrain profile tracer |

Commands that act on a selection are enabled only while it holds what they need:
**Infiltration to Selection…** needs cells. A disabled command's tooltip says what to select.

Infiltration on mesh cells can be limited by frozen ground. The rows, by mesh
tag, are edited on the **2D Mesh** page of **Model → Climate → Frozen Ground…**
(see the Frozen Ground editor in the hydrology chapter).

**A switched-off process is read-only.** While **Groundwater** is set to *Off*
(Simulation Options › 2D Surface Routing › Processes) or **Water quality** is
unticked (Simulation Options › Models / Processes › Active processes), that
process's records cannot be changed from any route:

- **Assign Groundwater…** and **Assign Surface Quality…** are disabled, and
  their tooltip names the switch.
- The **Groundwater** panel and **Surface Quality…** still open, read-only, with the same explanation at the top, so
  the records stay visible. **State…** is unaffected.
- The **Edit…** button of the Properties **Groundwater** group and the
  attribute table's **Edit groundwater parameters…** are disabled with the
  reason.
- An editor opened before the switch changed refuses **Apply** and keeps your
  draft.

Groundwater set to *Automatic* is not switched off: it turns on as soon as
aquifer rows exist, so they can always be added. **Snow** and **Heat** are never
locked, because both are set up before they are switched on: a model without a
snowpack always reads snowmelt as off, and temperature transport is ticked in
**Heat Configuration** next to the heat settings. Their picker entries still read
"Snow — off" or "Heat — off" until then.

**Editing values.** Click one element and edit it in **Properties**; each change
is written at once. To edit many, use either route:

- **Properties with several elements selected.** Select cells, edges or vertices
  of one kind on one mesh. Properties lists them together: a value they share
  shows as that value, and a value that differs shows **Mixed** in gray
  italics. Choosing a value updates every selected element immediately. For
  text and numbers, press **Enter** or leave the field to commit; **Escape**
  discards unfinished input. Each committed field is one undo step. The line
  under the tree counts the selection. Fields you did not change keep each
  element's own value, so a **Mixed** field stays mixed. Opening a **Mixed**
  field and leaving it without choosing a value changes nothing.
- **The Attribute Table.** Choose **Edit in Table**, select the rows, right-click
  a value and choose **Apply this value to N selected rows**. That is one undo
  step per field.

Both routes write the same values through the same edit commands, so they save
the same file. A field that applies to only some of the selected elements, such
as a boundary type when an interior edge is selected, is read-only in
Properties, and its tooltip says how many it applies to. Each edit is checked
before writing; an invalid value leaves all selected elements unchanged and
reports the reason. Choosing a boundary type immediately enables its parameter.
For example, choose **Normal Depth**, enter **Friction Slope** and press **Enter**
to prescribe the slope on every selected exterior edge. Type and slope are
separate undo steps. The boundary group's **Edit…** form follows the same immediate
editing behavior and has a **Close** button. Selecting something else retains
committed changes. When a selection mixes kinds or meshes, use the counted group
selector above the tree to choose the objects to edit. The map selection is
retained. A selection containing interior and exterior edges offers an explicit
exterior-edge scope for boundary conditions.

| Element | Fields in Properties and the Attribute Table | Writes |
| --- | --- | --- |
| Vertex | Elevation · Tag · Coupled node · Coupling Cd and area (only when coupled) | `[2D_VERTICES]` Z, TAG; `[2D_VERTEX_NODE_MAP]` |
| Edge | Boundary type and its parameter · Time series or rating curve · Wall drag · Conveyance · Group; read-only Segment (the named boundary segment the edge lies on) | `[2D_BOUNDARY_CONDITIONS]`; `[2D_EDGE_CONVEYANCE]` |
| Cell | Manning's n · Initial depth · Infiltration method and parameters · Tag · ownership and snow fields | `[2D_TRIANGLES]`; `[2D_INFILTRATION]` |

**Select Edges** adds a whole boundary run when you **Ctrl/⌘-click two boundary
edges**: the shortest chain between them by geometric length.

### Cell parameters

Select cells with **Cells** — single-click selects (Shift adds, Ctrl toggles),
or by geometry with **Edit → Select by Location…** (cells that intersect or lie
within polygons of another layer, see \ref manual_selection) —
drag a box or press **L** to lasso, **Esc** clears — then edit them in
**Properties** (one cell) or with **Edit in Table** (many). Under the
**Infiltration** process, **Infiltration to Selection…** opens the whole-row
infiltration form for the selected cells — method, parameters and destination in
one undo entry, applied to the cells or to the region tag they share.

The editable per-cell parameters are:

| Parameter | Meaning | Writes |
| --- | --- | --- |
| **Manning's n** | Surface roughness | `[2D_TRIANGLES]` MANNINGS_N |
| **Initial Depth** | Standing water depth at t = 0; 0 starts the cell dry | `[2D_TRIANGLES]` INIT_DEPTH |
| **Initial HGL** | Water surface elevation at t = 0, as an alternative to the initial depth; blank when not set. A cell whose bed is above it starts dry | `[2D_INITIAL_HGL]` |
| **Initial Velocity U (m/s)**, **Initial Velocity V (m/s)** | Water velocity at t = 0 along the map X and Y axes, in m/s whatever the project units; 0 and 0 start the water at rest. A hot start ignores it | `[2D_INITIAL_VELOCITY]` |
| **Infiltration Method** | Per-cell infiltration model; inherited from the cell's region tag until it is set here | `[2D_INFILTRATION]` METHOD |
| The method's parameters | Positional, in project units; a parameter the resolved method does not use reads `—` and refuses edits | `[2D_INFILTRATION]` P1…P5 |

**Initial Depth** and **Initial HGL** are alternatives. Setting one on a cell
clears the other, and Undo restores it; to return a cell from an elevation to a
depth, enter the depth.

Values read back **resolved**, not raw: a cell with no override reads its region
tag's numbers (or the `*` row's), which is what the engine will run. Editing one
creates a per-cell override; undoing that edit puts the cell back to
*inheriting*, not to an override carrying the same numbers.

Who owns a cell's infiltration decides what you can edit. A cell the engine
assigns to an **aquifer** (groundwater on, aquifer rows covering it) is
read-only here: the aquifer computes its infiltration and per-cell rows are
ignored. With **Simulation Options → 2D → Processes → Infiltration** set to
**Off**, every cell keeps its rows and still shows them, with the tooltip
*Kept, not used: infiltration is Off*; set it to **Automatic** or **On** for
the run to use them.

The groundwater fields in the cell table are read-only.
Choose **Edit…** beside **Groundwater** in Properties, or **Edit groundwater parameters…** in the cell table’s context menu, to open the assignment for those cells. **Model → Assign Groundwater…** also provides aquifer properties, initial water state,
SAT/UNSAT initial species concentrations and injection/extraction sources.
These values use the engine's groundwater authoring records and project undo.

Every cell edit goes onto the project undo stack and refreshes the map, the
Properties panel and the attribute table together, so no view can drift.

### Assigning cell data from a raster or a shapefile

**From Raster…** and **From Shapefile…** on the **Mesh 2D** tab open the
**Assign 2D Cell Data** dialog. Where Properties and the Attribute Table prescribe
values on hand-picked cells, this prescribes a spatially varying field to
the whole mesh or the current selection, in one undoable step.

\figtodo{19_assign_cell_data.png, The Assign 2D Cell Data dialog in classified infiltration lookup mode}

The dialog has two resizable panels. The upper one holds the choices in two
columns — **Source** and **Assign** on the left; **Sampling**, **Write as** and
**Apply to** on the right — and the lower one holds the mode's table (the
lookup table, or the parameters to fill), which takes any extra height when the
dialog is enlarged. Drag the divider up to give the table more room (the
choices then scroll), or drag the divider between the two columns to widen
either side; the dialog remembers its size and both dividers. **One
parameter** has no table, so the lower panel is hidden. Controls that do not
apply to the chosen source or mode are hidden rather than grayed.

**Source** — **Raster** (a loaded raster layer, or **Browse…** for a file) or
**Vector layer** (a loaded layer; **Use selected features only** limits the
sample to its selected features).

**Assign** — the **Mode** decides what the source fills:

| Mode | What it does |
| --- | --- |
| **One parameter** | One band (**From band**) or one field (**From field**) → one cell parameter |
| **Several parameters** | One band or field per parameter (Horton's f0, fmin and decay together), still one undo entry |
| **Infiltration by class (lookup table)** | A categorical key band or field (land-use code, hydrologic soil group), optionally a second key, mapped through an editable lookup table to a complete infiltration row. Curve Number by land use × hydrologic soil group is the canonical two-key case |

For a raster source in the numeric modes, **Scale** and **Offset** convert the
sampled numbers (`value × scale + offset`) before assignment; class keys are
matched verbatim.

**Sampling** is orthogonal to the mode:

| Sampling | What it does |
| --- | --- |
| **Cell centroid (point sample)** | One sample at the cell centroid |
| **Overlay — automatic (by source type)** | Majority for a categorical source, area-weighted mean for a continuous one |
| **Overlay — area-weighted mean** | Explicit override |
| **Overlay — majority (largest share)** | Explicit override |
| **Natural neighbor** | For scattered point sources rather than coverages; **Sibson** or **Laplace** variant |

Offering the wrong overlay statistic for a source type produces plausible
nonsense, which is why the automatic choice is bound to the source's declared
type and the override is explicit. Choices the current source or mode cannot
use are disabled: natural neighbor needs a vector point source and a numeric
parameter, and the area-weighted mean is not offered for class keys.

**Write as** (infiltration mode) — **Per-cell overrides** writes one
`[2D_INFILTRATION]` row per cell, correct when the source really does vary
cell by cell; **Region defaults (by tag)** writes one
`[2D_INFILTRATION_DEFAULTS]` row per source key, preserving tag inheritance. A
**Leave cells that already inherit these values unchanged** option keeps
inheriting cells inheriting.

**Apply to** — **All cells** or **Selected cells** (the count is shown). A
note under the choice says what the engine's cell ownership means for that
scope: aquifer-owned cells are skipped and counted in the status after Preview
and Apply, and with **Infiltration** set to **Off** in Simulation Options the
rows are written and kept, not used until it is **On** or **Automatic**.

**The lookup table.** Each row maps a key to a method, its parameters and a
destination. The **Key** cells list the values the source actually carries —
the band's integer classes, or the field's distinct values (only the selected
features' values when **Use selected features only** is checked) — so a key
always matches the cells it came from; a raster attribute table's class names
show beside the numbers. **Add Rows for Every Value** fills the table with one
row per value the table does not list yet. A key the source does not contain
(for example one loaded from a CSV) stays in the table marked with ⚠ and a
tooltip, so you can see that no cell will match it. A source with more than
2,000 distinct values is treated as continuous and keys are typed instead.
The first row, `(unmatched keys)`, decides what cells carrying a
key the table does not list receive: **Leave unchanged** writes nothing to
them; **None (no infiltration)** writes an explicit `NONE` row, which switches
infiltration off and stops tag inheritance; or a method with its parameters.
**None** is also available for class rows, so a class such as open water can
be given no infiltration. Parameter columns are named after the method (for
example **Max. Infil. Rate (f0)**) while every row uses the same one, and the
columns that method does not read are hidden. When rows use different
methods the columns read **Parameter 1** to **Parameter 5**, each empty cell
shows the name its own row expects, and the header tooltip lists what each
method reads there. **Add Row**, **Remove Row**, **Load CSV…** and **Save
CSV…** let an agency standard table be reused across projects; the CSV
records the unmatched-keys choice as the presence of a `*` row.

**Preview** samples without writing and reports what it found, including how
many cells matched no key and whether they were left unchanged or received the
unmatched-keys row; **Apply** writes. Sampling runs in the background and the
mesh is untouched until it finishes successfully, so canceling mid-run leaves
the mesh exactly as it was.

#### Assign mesh snow from GIS

In Mesh Snow Assignment, choose selected cells, a region tag or the whole
mesh, then **Fill from raster / layer field…**. Pick a loaded raster band
or feature-layer field, preview the before/after values, then **Stage values**.
Continuous UEB site values default to area averages over each cell footprint;
snowpack classes default to Majority. Enter one `class = snowpack` mapping
per line; `NONE` disables snow for a class. Sources are transformed to the
mesh CRS. NoData, invalid values and unmapped classes retain their old values.
Slope and aspect must be supplied together before applying the snow draft.

**Apply** in the snow editor saves all staged rows as one Undo operation.
Preview and Undo text name the source layer/field or raster/band. The assignment
is a snapshot; later GIS changes do not automatically modify the model.

### Boundary conditions

Select boundary edges with **Edges**, then edit them in **Properties** or choose
**Edit in Table** to open the **Attribute Table**. Both panels offer
**Edit surface boundary condition…**, which opens the shared editor; each committed field
is one undo step.
Boundary edges you never touch default to `WALL` (zero flux).

\figtodo{19_edge_bc.png, Assigning a boundary condition to a selected run of boundary edges}

| Type | Parameter | Writes (`[2D_BOUNDARY_CONDITIONS]` TYPE) |
| --- | --- | --- |
| **Wall** | **Wall drag Cw:** zero for free slip; see Friction on selected wall edges below | `WALL` |
| **Normal Depth** | **Friction Slope:** dimensionless and signed. Positive drains the domain; negative feeds it at the same Manning rate using the depth already in the boundary cell, so it cannot wet a dry cell (use Specified Flow for that); zero acts as a wall | `NORMAL_FLOW` |
| **Specified Stage (Constant)** | **Stage:** water-surface elevation in project vertical units | `SPECIFIED_STAGE` |
| **Specified Stage (Timeseries)** | **Time Series:** a time series | `TS_STAGE` |
| **Specified Flow (Constant)** | **Flow:** discharge per meter of edge, outward-positive | `SPECIFIED_FLOW` |
| **Specified Flow (Timeseries)** | **Time Series:** a time series | `TS_FLOW` |
| **Rating Curve** | **Rating Curve:** a curve | `RATING_CURVE` |

The time-series and curve fields offer the project's data objects to pick from
(\ref manual_data_objects). When the selected edges disagree, **Boundary
Condition…** opens with no type chosen, so nothing is written until you pick one.
The chosen type updates every selected boundary edge immediately. Enter its
parameter and press **Enter** or leave the field to update it. **Close** dismisses
the editor; use **Undo** to revert committed changes.

Edges can also carry a **group** name, which the `.inp` writes in the GROUP
column so a run of edges reads as one named boundary.

**Edge conveyance** (`[2D_EDGE_CONVEYANCE]`) is separate from the BC type and
applies to interior edges too. It is the way to model a leaky berm, a curb or a
partially blocking wall: set the conveyance of the edges along the feature to
the fraction of the flux the geometry would otherwise allow. The engine mirrors
each row onto the neighboring triangle's matching slot so antisymmetry — and
therefore mass conservation — is preserved.

#### Friction on selected wall edges {#manual_wall_friction}

Select solid boundary edges with the mesh edge tool and choose **Wall**.
**Wall drag Cw** defaults to **Free slip** (zero). A positive dimensionless
coefficient adds tangential traction `tau/rho = -Cw |ut| ut`, using wetted wall
area. It does not change bed Manning roughness or allow water through the wall.
Use separate boundary groups to test throat and obstruction walls independently.
Bulk edits use one undo entry; the edge attribute table exposes the same value.
INP/sidecar saves use `WALL_DRAG Cw`; GeoPackage saves preserve the coefficient.
Assignments transfer with surviving and subdivided edges during supported mesh
edits; inspect any reported dropped assignments after geometry changes.

Positive wall drag currently requires CPU Full SWE with one timestep tier and
uncoupled surface hydraulics. Smagorinsky mixing
(\ref manual_simulation_options "2D Surface Routing") is independent and optional.
No material coefficient is assumed. A prescribed Cw is a diagnostic partial-slip
closure; a roughness-based wall function needs separate wall-material evidence.

Wall-friction save/reopen qualification covers triangular meshes. For quad
walls on local edge 3, use INP: the existing GeoPackage boundary table is
restricted to edge indices 0–2. Solver wall-friction tests cover triangles
and quads independently of that file-format limitation.

### 1D–2D coupling

A node needs both a hydraulic **structure** and a spatial **map**. Set the
structure in the node property view's **2D Coupling** group or in the node
attribute table. Map it to the mesh after generation or with **Remap 1D↔2D**.
The node can be eligible while still unmapped; eligibility alone transfers no water.

| Saved section | Purpose | Edited from |
| --- | --- | --- |
| `[2D_NODE_COUPLING]` | Eligibility, structure, geometry and per-node overrides | Node properties, node attribute table; type/eligibility also in **Set coupleable…** and **Remap 1D↔2D** |
| `[2D_VERTEX_NODE_MAP]` | Connects a node to a coincident mesh vertex | Meshing mapper, remap, vertex controls/table, **Auto-couple** |
| `[2D_TRIANGLE_NODE_MAP]` | Connects a node to a containing mesh cell; multiple nodes may share a cell | Meshing mapper and remap |
| `[2D_OPTIONS]` | Global exchange law, head sampling, ponding and numerical controls | **Simulation Options → 2D Surface Routing → Coupling** |

Both map types support `ORIFICE` and `WEIR_ORIFICE`. Optional map **Cd** and
**Area** are hydraulic overrides, not the node's chamber size. Map areas use
mesh length units squared; node geometry uses project length units squared.
This distinction matters when a US project uses an SI-tagged mesh.

#### Choosing a node structure {#manual_node_coupling_settings}

\fig{14_coupling_structures.png, The five coupling structures in section with the keys each one uses}

| Structure | Use and eligible node classes | When no row has been authored |
| --- | --- | --- |
| `NONE` / Not coupleable | Excludes the node from surface exchange. Existing map rows for it are ignored at run initialization | Default for inlet junctions and virtual junctions |
| `MANHOLE` | Circular access opening, with optional geometry overrides. Junction, divider or storage | Default for ordinary junctions and dividers |
| `GRATE` | Grated opening: enter the effective exchange area and weir perimeter. Junction, divider or storage | Explicit choice |
| `CURB` | Curb opening: enter its hydraulic opening area and effective weir length/perimeter. Junction, divider or storage | Explicit choice; currently shares the grate geometry resolution |
| `OPEN` | Open-top pond/storage represented by a storage node's area-depth relationship | Default for storage nodes; legal only on storage |
| `OUTFALL` | FREE boundaries discharge to the surface without surface backwater or return flow; other boundary types retain surface tailwater and permitted two-way flow | Default for outfall nodes; outfalls accept only `OUTFALL` or `NONE` |

**2D Coupleable = NO** sets `NONE` and clears structure overrides.
**YES** restores the class default; a class whose default is `NONE` is explicitly
set to `MANHOLE`. Changing the structure also clears its old overrides. Set the
structure first, then its parameters. **Undo** restores the complete previous
configuration, including inherited values. Enabling an inlet junction can
introduce a second street-to-sewer route alongside its inlet representation;
choose the intended route deliberately. A virtual split junction normally stays `NONE`.

\fig{19_node_coupling_selector.png, The node coupling selector listing each node with its structure and J_CB switched off as a staged change}

#### What each field means

Blank numeric editors and **(inherit)** choices omit the override. The table
shows an empty cell for an unauthored override and `—` for a key the row's
structure or exchange law does not use; neither means zero. A displayed default structure does not mean a row is saved in the INP.
Lengths below are m for SI projects and ft for US projects; areas are m² or ft².
All numeric values must be finite. Positive means strictly greater than zero.

| Field / INP key | Meaning and configuration |
| --- | --- |
| Manhole diameter / `D` | Positive diameter. `MANHOLE` derives area as πD²/4 and perimeter as πD. Default 1.2 m or 4 ft. Grate/curb use this circular area as a fallback when no area is provided; specify their actual area/perimeter |
| Weir perimeter / `PERIMETER` | Positive effective exchange length. Overrides the derived perimeter. For `GRATE`/`CURB`, default is 4√A; for `OPEN`, √(4πA). It is a hydraulic opening dimension, not a mesh-cell boundary length |
| Opening area / `AREA` | Positive flow opening area. Overrides diameter-derived area. `OPEN` otherwise uses storage surface area at full depth. A map-row area can override this again |
| Chamber area / `CHAMBER_AREA` | Positive above-rim chamber plan area used by the chamber/tracking ponding treatment. Under `WEIR_ORIFICE`, defaults to resolved opening area before lid scaling. It does not replace a storage node's storage curve |
| Lid open fraction / `LID_OPEN_FRACTION` | Fraction in (0,1], default 1. Scales both flow opening area and weir perimeter, not chamber area. Use `NONE` to disable exchange; zero is invalid |
| Crest policy / `CREST` | `NODE_RIM` (default) uses invert + maximum depth; `MESH_BED` uses mapped vertex elevation or cell-centroid bed; `MAX`/`MIN` use the higher/lower of these. Fix datum/elevation mistakes before selecting a policy |
| Exchange law / `LAW` | Inherit global `COUPLING_LAW`, or choose `ORIFICE` / `WEIR_ORIFICE`. `ORIFICE` uses map/global Cd and area; the diameter, perimeter, opening area, lid fraction, crest, coefficient and regularization-head fields describe `WEIR_ORIFICE` and do not redefine that legacy orifice, so the editors hide or lock them while the node's law is `ORIFICE` |
| Coefficient preset / `COEFFS` | Inherit global preset, or choose `DEFAULT`, `RUBINATO2017`, `_LOWER`, `_UPPER`. The numerical values and conventions are in the hydraulic reference's node coupling section. Rubinato presets reproduce a laboratory coefficient set, not universal calibration |
| Free-weir coefficient / `CW` | Positive free-drainage coefficient; overrides preset. In `DEFAULT`, changing CW also sets the default CSW to 2CW/3 |
| Submerged-weir coefficient / `CSW` | Positive submerged-drainage coefficient; overrides preset or 2CW/3 relationship |
| Orifice coefficient in / `COI` | Positive surface-to-sewer coefficient. Explicit map Cd overrides it |
| Orifice coefficient out / `COO` | Positive sewer-to-surface coefficient. Explicit map Cd overrides it |
| Law regularization head / `H_EPS` | Positive head in project length units below which the `WEIR_ORIFICE` square-root laws bend to a finite slope. Default 0.02 m, a field scale; scale it with the structure on a laboratory rig |
| Blowout duration / `BLOWOUT_DURATION` | How long the lid of a node with a positive surcharge depth stays blown out before it is capped again: seconds or `H:MM:SS`, 0 never caps it. Blank uses the `COUPLING_BLOWOUT_DURATION` option (24:00:00). Not offered on outfalls or open storage, which have no lid; see \ref manual_sealed_lids |
| Discharge spread / `SPREAD` | Nonnegative radius in project length units, default 0. Positive discharge reaches the original receiving cells plus connected cells in the radius that are wet or no higher than the original footprint's highest bed; area weighted. Reverse flow uses the original donor reservations |
| Tailwater relaxation / `TAILWATER_RELAX` | Inactive for FREE boundaries; the authored value is retained. For other outfall types: nonnegative seconds, default 0 (immediate feedback). Positive values smooth the cached surface tailwater with a bounded Δt/τ update. This affects timing; check timestep sensitivity. The ordinary outfall flap-gate setting controls reverse link flow |

Outfall tables expose spread and relaxation instead of opening-law geometry.
A mapped `FREE` outfall retains its usual normal/critical-depth boundary even
when the receiving surface is flooded above the outlet crown. `SPREAD` still
distributes its discharge. Tailwater relaxation is disabled for `FREE`, and
switching to another boundary type restores the retained setting. `NORMAL`,
`FIXED`, `TIDAL` and `TIMESERIES` keep the existing surface-tailwater interaction;
a flap gate blocks reverse flow without hiding their tailwater.

Models that previously relied on surface backwater at a `FREE` outfall will
produce different results. Choose an appropriate non-FREE boundary when that
interaction is required; model boundary types are not converted automatically.
Junction, storage and divider tables carry every opening-law column, but only
the cells a row's structure uses are editable: a manhole's diameter, an inlet's
or open storage's perimeter and area, and the chamber, lid, crest, law,
coefficient and regularization cells of every structure, plus the
blowout-duration cell of a manhole, grate or curb.
Under the `ORIFICE` law (the node's own, or the project's when the node
inherits it) only the law, chamber and blowout-duration cells stay editable.
The other cells read `—`, and a value typed or pasted there is refused with a
message naming the structure or the law. Choose the structure and, for the
geometry and coefficients, `WEIR_ORIFICE` first, then enter its parameters. The node
Properties panel hides those rows instead. See @ref manual_attribute_tables for
single-cell, selected-row and spreadsheet-block paste.

#### Registering the connection from the meshing UI

1. Configure each node's structure and geometry. For structure-based exchange,
   select global `WEIR_ORIFICE` before generating or remapping. New mapper rows
   then leave Cd/Area unauthored so the structures govern. An existing authored
   map override remains significant, even if a per-node law is later changed.
2. In mesh generation, choose **1D geometry influence** independently: Steiner
   vertices and conduit constraints shape the mesh. Eligibility does not remove
   those constraints. Minimum node separation can omit a node's Steiner vertex
   while retaining it as a candidate for cell mapping.
3. Enable **Map model nodes to the mesh after generation** and normally retain
   **Map only coupleable nodes**. Use **Set coupleable…** to review the eligible
   set. Nodes with coordinates are collected independently of the Steiner option.
4. Generate the mesh. A coincident node gets a vertex map; another node inside
   the mesh gets a containing-cell map. Several nodes can share a cell. Nodes
   outside the domain are reported. Missing coordinates cannot provide a map target.
5. Open **Mesh 2D → Remap 1D↔2D** to inspect **Current**, **Proposed**, and
   **|rim − bed|**. A large elevation difference needs review. **Preserve existing**
   keeps eligible mappings and fills gaps; **Clear & rebuild** relocates them from
   coordinates. A mapping that returns to the same location retains its Cd/Area.
   Switching a node off removes its map when **Map only coupleable nodes** is on.
   Review the proposal and **Apply**; configuration and map edits are undoable.

   \fig{19_remap_1d2d.png, Remap 1D↔2D proposing vertex couplings for the five structures with their rim-to-bed differences}
6. Inspect mesh **Vertices** / **Coupled Nodes**, save, and review initialization
   warnings and a short run's spill, drainback, depth and continuity. Re-run remap
   after geometry changes or mesh regeneration. Changing a node's structure in
   the attribute table updates hydraulic configuration; it does not relocate a map.

The **Coupled Cells** sublayer highlights direct containing-cell mappings with
an orange translucent fill and outline. It works for triangles and quads, and
remains visible independently of the mesh edge and vertex zoom thresholds.
Several 1D nodes can share a cell; its footprint is highlighted once. Toggle it
in **Layers**, or change its fill, outline and opacity in the mesh style panel's
**Coupled Cells** tab. Display settings are saved with the project.

Select a cell and expand **Coupled 1D nodes** in **Properties** to see the node
count and IDs. **Edit…** opens the shared cell-coupling inspector, listing one
row per mapping with the cell, node ID, structure, and authored Cd/area overrides.
The same inspector opens from the cell attribute table: double-click **Coupled
node count** or **Coupled 1D nodes**, or choose **Inspect coupled 1D nodes…** in
the row menu. The menu and Properties also support several selected cells.
Inspecting mappings works without an open 1D model, and the list refreshes after
remapping or undo/redo. **Edit node structures…** opens the node coupling
selector with the inspector's selected nodes, or all listed nodes if none are
selected. Double-click **Orifice coefficient (Cd)** or **Coupling area** to edit
an override. Enter a finite number greater than zero, or clear it to use the
node/default setting. **Apply** saves the pending edits as one undo step;
**OK** saves and closes, **Cancel** discards pending edits, and **Reload**
discards pending edits and reads the current mappings again. Changes to other
cells are preserved. Use **Remap 1D↔2D** to change spatial registration.

These lists show `[2D_TRIANGLE_NODE_MAP]` mappings; coincident vertex mappings
remain indicated by **Coupled Nodes**. A mapping indicates registration, while
actual exchange also requires a coupleable node structure.

**Auto-couple** is the simpler vertex-only action: it finds coincident nodes
within 1e-6 times the mesh bounding-box diagonal (minimum 1e-9), works on selected
vertices or the whole mesh, and leaves already-coupled vertices alone. It does
not supply the containing-cell fallback or the eligibility review of Remap.
Use Remap for a full review of node eligibility and registration.

Individual vertex mappings can also be edited with **Coupled SWMM node**, **Cd**
and **Area** in the vertex controls/table. Blanking the node removes that map.
For `WEIR_ORIFICE`, an explicitly authored map Area overrides the node opening
area, and map Cd overrides both COI and COO. Old maps can therefore mask a new
node parameter. `COUPLING_AREA AUTO` derives an area from connected conduits only
for `ORIFICE`; it does not replace structure-based `WEIR_ORIFICE` geometry.

#### Configuration examples

For a surveyed open manhole in an SI project, select `MANHOLE`, `WEIR_ORIFICE`,
enter its measured `D`, and use `NODE_RIM` after verifying the rim datum. A
0.24 m opening is the Rubinato laboratory geometry, not a typical default for
all sites. Use the measured opening geometry and suitable coefficients for the
site. A street grate instead needs its effective `AREA` and `PERIMETER`; a
storage pond normally starts from `OPEN` and its storage curve. An outlet at the
edge of a meshed channel uses `OUTFALL`, its normal 1D boundary/gate settings,
and optional spread/relaxation only where physically and numerically justified.

```
[2D_NODE_COUPLING]
J1 MANHOLE D=0.24 LAW=WEIR_ORIFICE CREST=NODE_RIM COEFFS=RUBINATO2017
J2 GRATE AREA=0.18 PERIMETER=1.8 LAW=WEIR_ORIFICE
ST1 OPEN
OUT1 OUTFALL SPREAD=2 TAILWATER_RELAX=5
J3 NONE
```

These illustrative rows require existing nodes of the stated classes and
appropriate mesh maps. The Rubinato example's experimental limitations are
reported in @ref tutorial_rubinato_exchange.

On save, the GUI's edits — vertex Z, per-edge conveyance, per-edge boundary
conditions — are pushed back into the live engine's in-memory 2D mesh before the
deck is serialized. The engine, not the GUI mesh model, is the source of truth
on save: it round-trips coupling maps, Manning's n, units and options that the
lightweight GUI model does not retain, so syncing only the editable fields back
into it is lossless for everything you did not touch.

### Roofs that drain to the mesh {#manual_roof_cells}

A roof can be a subcatchment whose runoff lands on the 2D mesh cells around its
building, with no node or pipe. The building is a hole in the mesh, so rain is
not counted twice.

1. In the **Generate 2D Mesh** panel, set the building layer's use to
   **Building (hole)** and generate the mesh.
2. Choose **Mesh → Create Roof Subcatchments from Buildings…**. It makes one
   subcatchment per building polygon, 100% impervious, with its area taken from
   the polygon without courtyards. Choose the name field, rain gage, slope,
   roughness and depression storage.
   \fig{19_roof_create_from_buildings.png, Create Roof Subcatchments from Buildings}
3. To convert subcatchments you already have, select them and choose
   **Mesh → Deliver Roof Runoff to Cells…**, or right-click them in the
   attribute table and choose **Deliver runoff to 2D mesh cells…**. For one
   subcatchment, pick **2D mesh cells** in its **Outlet**; the **…** button
   opens the same dialog.

The dialog lists what each roof will receive and why a roof is not ready.
**Apply** changes the ready ones and leaves the others, as one **Undo** step.

| Choice | What it does |
| --- | --- |
| **Automatic** | The run finds the cells around the hole that holds the roof's outline and shares the runoff by edge length. It keeps working when the mesh is generated again |
| **Chosen cells** | For one roof at a time. Pick cells on the map or type their numbers; the shares must add up to 1. Cell numbers change with a new mesh, so SWMMVis does not save one until these roofs are set to **Automatic**; choose their cells again after saving and reopening |

\fig{19_roof_deliver_runoff.png, Deliver Runoff to 2D Mesh Cells with one roof ready and the reason the other two are not}

The map draws a line from the subcatchment to each receiving cell. The mesh
layer's **Roof Cells** row outlines those cells, and the cell table's **Roof
runoff from** column names the roofs.

SWMMVis checks the outlets when it saves, which it also does before a run. It
does not save a model with an empty outlet, chosen cells that are not in the
mesh, LID units on such a roof, or water age, heat transport or reaction washoff
together with such roofs. It warns when a roof has no hole around it, when the
mesh also covers the roof (its rain then counts twice), and when roofs share a
hole.

```
[SUBCATCHMENTS]
Roof1  RG1  *  0.01  100  10  1  0

[2D_SUBCATCHMENT_CELL_MAP]
Roof1
```

### Rainfall on the mesh

Rain reaches the 2D surface according to `[2D_OPTIONS] RAINFALL_MODE`, set on
*2D Surface Routing* > *Processes* in **Model → Simulation Options…**:

| Mode | What it does |
| --- | --- |
| **Natural neighbor (all gages)** | Spatially interpolates every located rain gage onto each cell, falling back to inverse-distance outside the gage hull |
| **Nearest neighbor (closest gage)** | Uses the closest located gage, including outside the gage hull; equal-distance ties use the first gage in model order |
| **System (uniform gage mean)** | Applies one uniform value — the mean of all gages |
| **None (no direct rainfall)** | No direct rainfall on the mesh; the surface only receives water through coupling and boundaries |

Rain gages are placed and edited like any other model object
(\ref manual_hydrology); the 2D module reads their locations, so there is no
per-cell gage assignment to make. To check what a run actually applied, select
cells with **Cells** (Select 2D Cells) on the **Mesh 2D** tab and right-click: the attribute menu offers
**Rainfall** (intensity) and **Rain Volume** (cumulative), alongside depth, HGL
and velocity, and plots the chosen series for the selected cells. Right-click
also works on selected edges and vertices with their own attribute lists.
Rainfall series require a run whose 2D output carries the per-cell rainfall
datasets — attributes the open results do not carry are grayed in the menu.

Rainfall plots use **mm/hr**, even for US models (1 in/hr = 25.4 mm/hr).
Rain Volume is **m³ per cell**, not rainfall depth. Divide by cell area in m²
to obtain depth in meters. A cell can have positive rain and zero water depth
because of infiltration or drainage.

The run warnings report gages without locations, invalid coordinates and
colocated duplicates (the first gage is retained), plus inverse-distance
fallback cells. If no gage has a usable location, spatial modes use the
uniform system mean. Valid zero-rain readings remain zero; nearest neighbor
does not switch to a more distant wet gage. The engine currently treats a
coordinate of exactly (0,0) as unlocated.

### 2D groundwater

**2D groundwater is experimental until it has been validated.** This covers everything
in this section: flow, exchange with nodes and conduits, transport and soil heat.
Check its results against measurements or another model before relying on them. The
aquifers of subcatchments (\ref manual_hydrology) are not affected.

The aquifer is edited in the **Groundwater** panel, beside the map. Open it with
**Groundwater Panel** in the **Mesh 2D** tab's **Groundwater** process group,
**Model → Mesh → Groundwater Panel**, or **View → Panels → Groundwater**. While it
is open a click on the map picks mesh cells, and the line at the bottom of the map
says what a click does. Every edit applies at once and is one undo step. A value
that is not allowed is refused with the reason, and the stored value stays.

The panel has three parts:

| Part | What you do there |
|---|---|
| **Zones** | One entry for each set of aquifer values, with its color on the map and the number of cells it governs. Choose a zone to outline its cells, or click a cell to choose its zone. The soil column shows the unsaturated soil in sand, its layers as dashed lines, and the saturated soil in blue. Drag the water table or the base in it, or type the values below. |
| **Features** | Wells, edge boundaries, node beds and conduit links. Pick a kind, choose the button under it, then click the map. A drawing shows which way the water goes. |
| **Chemistry** | For the zone chosen at the top: click the unsaturated or the saturated soil to see its reactions, then set starting values, sorption, decay and dispersivities. A grey value comes from all cells, a cell tag or all soil layers; its tooltip says which. |

**Color map by** colors the cells by zone, or by one property such as
conductivity or initial water table. The cells show the exact colors of the list,
without the terrain color showing through; lower the opacity of the coloring's row in
the Layers panel to see what is under it. The 2D map leaves hillshade out. In the 3D
view the sun shades sloping cells while its hillshade is on. The coloring goes away
when the panel is closed.

**To make a zone**, click or drag across cells on the map and choose **New Zone**.
**Give them a new tag** writes one row for the zone and tags its cells; infiltration,
land use and water quality rows use the same tags. **Keep the cells' tags** writes one
row for each cell and changes nothing else. The panel starts on the choice that
changes nothing else. **Add Cells** moves the selected cells into the chosen zone.
**Delete** removes a zone, and its cells take the values of the next row that covers
them: a cell row comes before a tag row, and a tag row before the row for all cells.

**Features stand on the map** as round markers while the panel is open, and edges
with a boundary are drawn in red. Click a marker to open its feature. Boundary edges
that touch and have equal values are listed as one group, and an edit sets all of
them. Water that can enter through an edge needs a concentration for every species, so
the panel adds 0 where there is none. **More settings** holds the rest, such as a
well's coordinates or a bed's receiving cell.

**Reactions** in groundwater are separate from the pipe reactions. A species without
a groundwater reaction is carried and does not react. **Add** starts a reaction of
the chosen species; its left side opens a menu with the form of the law and
**Remove**. One soil layer can have its own reactions and starting values when the
zone is solved in **Soil layers** and **Unsaturated chemistry** in **Groundwater Model
Settings** is **Separate soil layers**.

The **Groundwater** process group opens the rest:

- **Assign Spatial Values** (**Model → Assign Groundwater…**) sets a property from a
  raster, a shapefile or a constant, for the selected cells or the chosen zone.
- **Model Settings** opens **Groundwater Model Settings**, with the settings that
  apply to the whole model: soil and flow, pipes and nodes, time stepping, transport,
  and soil heat.
- **State** (**Model → Mesh → State & Diagnostics…**) reports the aquifer during and
  after a run.

**Edit as Table** in the panel opens **Groundwater Tables**, with every row of the
aquifer for paste and bulk work. **Show on Map** selects the cells, nodes or conduits
of the chosen rows and zooms to them. Opened from edge boundaries, the window offers
**Set for Eligible Edges…** for the edges selected on the map. Edits in the settings
and the tables wait for **Apply**.

The **Time stepping** page of **Groundwater Model Settings** has:

| Setting | Default | Use |
|---|---|---|
| Time stepping | Shared with surface | Choose Independent (experimental) for separate aquifer-cell time steps, or One implicit step (experimental) to advance all cells together with the flow between them solved implicitly (`GW_SOLVER IMPLICIT`). The implicit step uses only **Maximum groundwater step** from the settings below. With layered soil, set **Layer spacing** to **Moving with the water**. It does not support aquifer boundaries, sources, water quality or heat yet. |
| Base interval | Automatic | Check cadence for independent stepping. **Automatic** uses 1 s, and 0.125 s for the cells that exchange with 1D nodes; clear it to type one interval for every cell. |
| Maximum groundwater step | 3600 s; 300 s for One implicit step | Maximum elapsed aquifer step. A maximum below the base interval is allowed. |
| Check margin | Automatic | How long a cell may wait for a check after its accuracy limit asks for one. **Automatic** uses the surface Max time step. A smaller margin, such as 5 s, lets cells take longer steps and is usually faster. |
| Storage budget fraction | 0.5 | Fraction of directional storage/head room used before requesting an update; greater than zero and at most one. |
| Relative head-change budget | 0.05 | Scheduling budget, greater than zero and less than one, with a 0.01 m head floor. It is not a global accuracy guarantee. |
| Update the soil column and the saturated zone separately | Off | With Independent stepping and the layered soil column, each cell's column and its saturated zone take steps of their own (`ZONE_CLOCKS SPLIT`). Faster for fine cells in permeable soil; other models can run slightly slower. Cells with a node bed always update both together. Hidden with an engine that does not have the option. |
| Also let groundwater stability limit the surface step | Off in Independent | Enables the groundwater stability limit on the surface base step for comparison. Shared always includes this limit. |

Independent stepping requires first-order CPU integration. Its additional controls
are enabled when Independent is selected. Physical stability may require steps
shorter than the base interval. These choices are staged until Apply and survive
saving and reopening the model. Unsupported engine versions disable the clock
controls with an explanation. Shared remains the default; zone-split clocks are
not implemented.

Groundwater ET offers **Automatic**, **None**, **Boundary ET**, **Capillary
rise** and **Both** in both editors (\ref manual_2d_processes "Processes" says
what Automatic resolves to). The status distinguishes saved choices from use in
the current model. Spatial variation comes from aquifer properties and surface
coverage; the ET policy and wilting suction apply to the whole mesh.

Groundwater temperature transport carries water temperature. Porous soil heat
storage and conduction are opt-in: select **Porous soil heat storage** on the
**Soil heat** page of **Groundwater Model Settings**, and enable groundwater and the required
temperature/heat processes. Thermal boundaries, material mixing and fixed
thermal resolution are edited there. SIGMA chemistry and thermal layers may
use different resolutions. These thermal profiles retain first-order coupling.
Channel bed exchange is configured separately in Heat Configuration and is not
a mesh hyporheic flow model.

For a consistent spatial workflow, choose **Model → Assign Groundwater…**:

1. Select mesh cells with the rectangle or polygon tool, or choose all cells,
   a mesh tag, explicit 1-based cell numbers or a polygon in mesh coordinates.
2. Choose an aquifer property, initial water state, **Initial species
   concentration — SAT / UNSAT / Soil layer**, or **Add injection / extraction sources**.
   A soil-layer value requires **Separate soil layers** chemistry with a SIGMA
   aquifer; layer 1 is the top layer.
3. Choose **Manual constant**, **Feature layer** or **Raster**. Property and
   per-cell flow inputs sample cell centroids. For raster water flux density,
   choose the conservative meaning and explicitly select m/s, mm/h, m/day or
   in/h. Supply the numeric field or raster band and any scale/offset. Source
   and mesh coordinate systems must be known.
4. Choose **Preview**, inspect values, units and totals, then **Apply reviewed
   values**. Preview does not edit the model. A changed selection, model or
   source file invalidates the reviewed batch. Apply creates one undo operation.

Property and initial-state inputs do not create a continuing flow. Source flow
is signed **m³/s**: positive values inject, negative values extract available
water and its in-situ dissolved quality. A manual constant or named time series
can represent each cell's flow or a total distributed by selected cell area.
Feature/raster **per-cell rate** values retain that meaning. Raster **flux
density** instead integrates each original pixel's overlap with each cell and
converts the area to m², producing per-cell m³/s. Preview reports valid and
uncovered area and total flow. Complete coverage is the default; the explicit
valid-area policy excludes NoData/outside portions without renormalizing the
remaining flow. Cells with no valid coverage also require the explicit
preserve-NoData choice.

Conservative density integration requires equivalent projected raster and mesh
CRSs and convex triangle/quad cells. Declared projected foot units and rotated
rasters are supported. Geographic/different projections are refused; prepare the
raster in the mesh CRS first and review the resampling method. Opposite-sign
nonzero densities within one cell are refused: netting injection and extraction
would lose their separate species exchange. Use separate same-sign assignments
when both processes must act on the same cell. Distinct positive and negative
cells remain supported. Spatial region-total and time-series assignments are
refused rather than interpreted implicitly.

Source **CONC** terms use each species' native concentration units. Pollutant
**MASS** uses native mass/s; unresolved species mass dimensions are refused.
Groundwater age uses **seconds**. Each source Apply adds new named sources;
repeating it adds forcing again. Undo removes that batch. NoData can preserve
existing cells when explicitly selected; otherwise missing coverage refuses
the batch. Overlapping ambiguous vector features and failed transformations
also refuse the preview.

Save preserves authored records in the model and assignment provenance in the
project sidecar. Provenance records the reviewed snapshot; reopening does not
reapply or automatically refresh the source layer. Exterior groundwater
HEAD/FLOW edges require their own hydraulic binding and explicit inflow
chemistry; quality rows do not create water flow.

#### Saved run ledgers

After a run, the **State** tab's **Saved run ledgers** table reads the
cumulative aquifer balances from the 2D results file (`.2d.h5`) of the active
2D results layer. They remain available after the run ends and after the model
is reopened. Each row is one term, with its value at the last report:

| Ledger | Rows | Units |
| --- | --- | --- |
| **Water** | The domain water balance: recharge, lateral, deep, node and link exchange, storage, the continuity residual and the other stored terms | m³ |
| *Species name* | The same balance for each species | the species' concentration unit × m³ |
| **Transport: *species*** | The layered-transport ledger, including boundary inflow and outflow | concentration × m³ |
| **Boundary water** | Requested and accepted inflow and outflow through the aquifer boundary edges, summed over the edges | m³ |
| **Boundary: *species*** | Advective and imposed inflow and outflow of the species through those edges, summed over the edges | concentration × m³ |

The transport and boundary rows appear only when the run used layered
transport or aquifer boundaries. A value the file does not hold reads
*missing*. A ledger the file holds but cannot read reads *unavailable*, and
its tooltip gives the reason. Neither is shown as zero. If any boundary edge
lacks a value, that total reads *missing* instead of a partial sum. To plot
cumulative series over the run, select rows and choose **Plot Selected in
Comparison Plot**.

#### Aquifer boundaries on selected edges

The edge table and Properties summarize each exterior edge's aquifer boundary in
read-only fields: **Aquifer Boundary** (Head, Flow or None), **Aquifer Head**
(water-table elevation, project length units), **Aquifer Inflow** (total m³/s
through the edge, positive into the aquifer), **Aquifer Series** (replaces the
value) and **Aquifer Chemistry** (its species terms). With several edges
selected, a field the edges do not share reads *Mixed*. The fields belong to the
active mesh of an open model; interior edges show nothing.

The record is edited as a whole, because a boundary that can let water in must
also say what that water carries. Select the edges with the **Edges** tool,
then do one of these:

- **Edge Boundaries…** in the **Groundwater** process group;
- **Edit…** beside **Aquifer boundary** in Properties;
- **Edit aquifer boundaries…** in the edge table's row menu.

Each opens the **Edge boundaries** page on the selection. A line above the table
counts the selected edges, how many can take an aquifer boundary, and why the
others cannot (interior edges, cells not under an active aquifer row). The
selected edges' existing rows are highlighted. **Set for Eligible Edges…** asks
for one boundary:

| Field | Meaning |
| --- | --- |
| **Boundary** | **Head** (water-table elevation) or **Flow** (positive into the aquifer) |
| **Value from** | A constant, or a time series that replaces it |
| **Distribution** | Flow only: **the same flow on each edge**, or **one total split over the edges by length**. The preview lists the flow per edge and the total |
| **Concentrations** | Shown when water can flow in (Head, a series, or a positive flow): one value per enabled species (pollutants, reaction species, water age, temperature in °C). Each must be entered; none defaults to zero |

**OK** stages a hydraulic row and its concentrations on every eligible edge,
replacing what those edges had; excluded edges are left alone. Nothing is
written until **Apply** or **OK** in the editor, which runs the page's usual
checks and records one undo step. The summary fields update after Apply, Undo
and Redo.

#### Boundary inflow quality on selected edges

Water that enters the mesh through an outer edge can carry a fixed concentration
of each species (`[2D_BOUNDARY_QUALITY]`). The **Boundary inflow** tab of
**Surface Quality…** lists these rows: **Cell**, **Edge** (the cell's local
edge), **Species** and **Concentration**, in the species' own units (temperature
in °C, the only value that may be negative). Interior edges take no inflow.

The edge table and Properties show the rows of each exterior edge in one
read-only field, **Inflow Quality** (for example *TSS 25; Tracer 1.5*); with
several edges selected a field they do not share reads *Mixed*. To edit, select
the edges with the **Edges** tool and use **Surface Quality…** in the **Surface
Quality** process group, **Edit…** beside **Boundary inflow quality** in
Properties, or **Edit boundary inflow quality…** in the edge table's row menu.
The tab then counts the selection ("4 selected edges: 2 exterior, 1 interior,
1 not on the mesh"), highlights the rows those edges already have, and **Set for
exterior edges** writes one species and concentration on the exterior ones
only, replacing that species' value where an edge already has one.

Rows are written with the dialog's other tabs on **Apply** or **OK**, after
checking that each row names an outer edge, a species of the model, and a
concentration that is not negative; if a write fails, the earlier rows are put
back. Like the other Surface Quality tabs, the change has no undo step. The tab
is read-only while water quality is switched off or a run is active. Inflow
concentrations given by a time series, mass or heat fluxes through surface edges
are not available yet.

The matching development engine supports standalone CPU FULL_SWE reconstruction
order 2 with CLOSED_FORM, ENSLAVED or SIGMA aquifers, bulk or SIGMA-layered
pollutant/MSX/age/water-temperature transport, and symmetric aquifer/surface reactions. Water temperature uses surface HEAT_MODEL TRANSPORT_ONLY and groundwater THERMAL_MODEL WATER_ONLY; cold Celsius values are supported. This
profile uses one global tier and authored well/edge forcing. The porous RK2 profile supports soil energy, conduction, chemical/age inventories
and phase-aware reactions with surface TRANSPORT_ONLY, sensible or latent soil ET,
and constant, project-series or held AIR thermal boundaries. Thermal knots align the shared stages;
only accepted soil evaporation receives latent cooling. A separate finite-contact profile uses COUPLED/GROUND_COLUMN, complete aquifer coverage and nonlinear radiation/sensible atmosphere and accepted surface latent cooling, with reciprocal heat, chemical/age contact, reactions and exact component continuation. It protects accepted exports and uses the physical VFR wetted footprint. Further heat owners, network/catchment coupling and borrowed owners retain
first-order requirements. Surface reaction laws support enabled BULK/pollutant dependencies
and DT/TEMP (local transported temperature when enabled); unavailable hydraulic and WALL dependencies are refused. See the
[engine transport profiles](https://github.com/HydroCouple/openswmm.engine/blob/swmm6_rel/docs/design/groundwater-transport.md)
for activation, numerical limits and exact component restart scope.

Managed numerical, binary or combined mesh-HDF5 RK2 sessions also support water-only networks without shared exchanges. The existing hydraulic owner preserves actual node/link stores and native clocks alongside the RK2 aquifer; flowing-network continuation and both independent trajectories are verified. Qualified native LEGACY pollutant networks also continue independently alongside RK2. Shared RK2 node maps/beds, link seepage, channel contacts and catchment ownership remain guarded. This support is supplied by the matching engine and C/Python session API.

Native LEGACY network pollutants now support numerical/binary checkpoint continuation, including signed native loads, current/old concentrations, load statistics and pollutant balances. First-order matched conservative mesh/aquifer rows can share actual surface/node exchange; an independent RK2 mesh can retain the native network quality owner alongside its own integrator. Pollutant order, units, decay, defaults and per-element initial quality participate in model identity. This profile excludes catchments, LIDs, treatment expressions, native heat/age and multispecies reactions. Shared network RK2, ARD/LARD continuation and broader quality owners remain guarded. This continuation is supplied by the matching engine and its C/Python session API.

Managed RK2 sessions can also initialize an immutable hourly weather cache from `[TEMPERATURE] MET_FILE`. All loaded values, including future hours, participate in checkpoint compatibility. Both fresh sessions must load matching weather; subsequent file edits or removal do not change their running state. Native weather cadence is retained. Midnight continuation qualifies with water-only or reactive porous heat and exact numerical/binary/mesh-HDF5 history; live file streams and file-backed surface boundary tables remain guarded.

Owned water-only degree-day/UEB mesh snow also supports RK2 and all four checkpoint output modes through the matching engine. Two chronological snow half steps deliver integrated liquid once around the coupled water step. Actual point state, accepted cover, signed vapor deposition/sublimation, liquid and energy ledgers resume with exact paired clocks. Native or immutable cached weather qualifies, including pending batches and midnight continuation. This profile requires zero surface/GW transport rows, native heat disabled and no reciprocal soil contact. Copied runtime weather, snow/soil heat and meltwater quality remain guarded. Smooth water-source refinement qualifies separately from the native point model's accuracy and weather cadence; melt-out has no blanket order claim.

The matching engine's managed global-RK2 checks now combine skewed quad/mixed meshes, heterogeneous aquifers, independent chemical/thermal grids, groundwater HEAD/FLOW and surface stage/flow/normal/rating boundaries, reactions, age and optional latent cooling with cached weather. Physical budgets and exact numerical/combined-output continuation are checked together. Shared network/catchment/channel/LID RK2 and reciprocal snow heat/quality remain guarded; use their qualified first-order profiles. These integration tests do not establish general spatial order on distorted field meshes.

Matched mesh-only transport also supports native binary and combined output checkpoints through the C/Python API, under first-order or RK2. Binary files retain the native 1D/system format; combined mode adds mesh/GW chemical and thermal histories in HDF5. Configure fresh paths for both writers. Restore validates physical state and both output prefixes before publishing either; exact split runs and model-mismatch refusal qualify.

The matching engine also qualifies copied surface and groundwater runtime source frames under standalone CPU RK2. Water, chemical/age/signed-temperature and heat receipts share bounded beginning donors and chronological expiry. Component restart binds prescriptions and preserves cleared/expired receipts; it does not capture an external provider program. Capability flags expose both source domains, optional water heat and atomic source frames; authored surface STAGE/FLOW, in-memory series/rating and normal-flow boundaries now qualify alongside copied overrides with explicit quality and authored fallback. Groundwater rows share beginning drainable water after committed exports and intrinsic sinks, with independent chemical sinks limited to remaining beginning dissolved mass. Heater-power joules and advected temperature-volume retain distinct receipts.

Copied runtime aquifer HEAD/FLOW boundaries now also share this CPU transaction. They require an exterior hydraulic edge and complete inflow quality, with accepted water/species/physical heat receipts. HEAD uses absolute elevation; FLOW is outward-positive total flow. Component identities bind the prescribed value and edge while retaining evaluated HEAD flow separately. Clear preserves receipts; authored overlaps, invalid bindings, incompatible state and corrupted receipts are refused. Surface runtime boundary frames retain their separate guard.

Runtime rain/quality, evaporation demand and paired infiltration also share the accepted RK2 water transaction on wall-bounded surfaces or copied constant surface STAGE/FLOW overrides with wall fallback. Beginning donors exclude already accepted face exports, preserving passive temperature bounds during cold-rain dry-out. Rain that expires between report times remains in cell and HDF5 cumulative reports; heat evaporation diagnostics now match accepted hydraulic evaporation. Surface plugins need an ABI7 rebuild. Historical finite-heat RK2 component identities without the accepted-evaporation policy refuse exact continuation; this remains distinct from a full engine/session checkpoint. Sensible surface exchange also supports latent cooling from actual accepted native or copied evaporation. Use EVAPORATION CLIMATE for native project demand; YES is forcing-only. Sensible water export and latent joules remain separate. Finite thermal inadmissibility retries the whole interval through at most 12 bisections, then refuses atomically; no temperature clipping is used and wet/dry switching has no second-order claim. Surface boundary evaluations use held beginning-stage water/momentum and share remaining donor budgets across edges. Clear preserves receipts; active and cleared histories support exact component and managed-session/HDF5 continuation. Clear restores authored constant hydraulic values and quality while retaining history; incoming authored quality defaults to clean water. Restart binds hidden fallback quality as well as the active tuple. Authored TS_STAGE/TS_FLOW uses immutable SI signals at the actual Euler times, with shared knots and flow reversals. Clear re-enables authored series and quality. Restart checks evaluated head/flow against the completed clock; failed stages restore those values and every physical owner. Normal-flow uses beginning-stage depth and its signed slope; in-memory rating curves use beginning-stage elevation and preserve existing extrapolation. Accepted-state curve diagnostics and hidden fallback quality survive restart/clear, with atomic invalid-state refusal. File-based surface signals and borrowed owners remain guarded. Earlier managed RK2 router snapshots without the new boundary receipt/fallback record are refused safely. Managed standalone RK2 sessions now own the engine/native-weather calendar and cursors, pending coupling batches and copied prescriptions, with numerical-only or mesh-HDF5 continuation. Water, matched chemistry/age, reactions and qualified thermal grids pass exact split-run and atomic-refusal checks. HDF5 scientific values, attributes and schema match exactly; internal file allocation addresses may differ. Restore needs a fresh session without copied runtime prescriptions. Shared RK2 network/catchment owners, wider network quality, source journals, snow heat/quality coupling and external provider programs remain outside that profile. Binary/combined output and immutable hourly meteorology qualify as described above.

**Order-2 time scheme.** With FULL_SWE at reconstruction order 2, **Simulation Options › 2D ›
Order-2 time scheme** (`ORDER2_TIME_SCHEME`) chooses how the marcher steps in time.
**Single-stage (MUSCL-Hancock)** is the engine's default: it advances each face's two traces half
a step from their cells' limited gradients and then solves every face once per step instead of
twice, on every backend. Coupled groundwater, live exchange and checkpoints treat it as
single-stage, so the first-order rules apply rather than the RK2 profiles, and a single-stage
checkpoint restores only into a single-stage model. **Two-stage (SSP-RK2)** is the scheme the RK2
profiles above describe; an order-2 model saved before the default changed runs single-stage
unless it names RK2, and a checkpoint it wrote restores only under RK2. The 2D results file
records the single-stage scheme as the root attribute `order2_time_scheme = "HANCOCK"`;
two-stage and first-order files have no such attribute.

### Styling the mesh

A mesh layer's appearance is edited in its style panel, laid out like the 2D
results panel: a checklist of rows under **Vertices**, **Edges** and **Cells**,
then a **Layer** group with **Display** and the fixed **Boundary Conditions**,
**Coupled Nodes**, **Coupled Cells**, **Roof Cells** and **Groundwater Markers** rows. Each row
colors the mesh by one attribute and is a sublayer of its own in the Layers
panel and the legend, with its own visibility, opacity and paint order.
Right-clicking a row in the Layers panel and choosing **Properties…** opens the
panel on that row. See \ref manual_styling.

\fig{19_mesh_style_panel.png, The 2D mesh style panel on the Bed elevation row}

#### Visualizing cell data

Under **Cells** the panel offers every value column of the cell attribute
table, the way the 2D results layer offers its result fields: bed elevation
first, then the table's columns in order: area, vertex count, tag, coupled node
count, every per-cell parameter in the registry (Manning's n, initial depth,
the infiltration method and its parameters, surface and snow parameters), and
the ownership, infiltration-assignment and infiltration-destination columns.
Parameters the engine does not write yet are listed too; their cells paint with
the **No-data color** until it does. Checking an attribute adds a row that
colors the cells by it; any number of rows can be shown at once, drawn
bottom-up in the order of the list (drag a row in the Layers panel to change
it), and **Remove** deletes the selected row.

- **Numeric attributes** use the classification editor on the row's **Fill**
  tab. Its ramp, class count, method and custom range work as for the results
  layer, and **Auto-classify** (quantile, natural breaks, standard deviation)
  samples the row's attribute, not the bed elevation.
- **Categorical attributes** (tag, vertex count, infiltration method and other
  enumerated parameters, ownership source, infiltration assignment and
  destination) show one row per category present in the mesh with a **Show**
  checkbox, a **Color** swatch (double-click to pick; the **Category palette**
  colors the rest), the **Value**, an editable **Label** used by the legend and
  the cell labels, and the number of **Cells**. **Reset Colors** drops the
  picked colors. Unchecking **Show** leaves those cells unpainted, so the
  layers underneath show through.
- **Contours of any numeric attribute.** A row's **Filled contours** and
  **Contour lines** tabs band and contour the same attribute, each with its own
  classification: the cell values are area-weighted to the mesh vertices and
  marched like the bed elevation, or, with **Interpolate band boundaries** off,
  each cell is flat-filled with its own band. Contouring Manning's n over the
  elevation fill is a Manning's n row with its fill off and its contour lines
  on, above the Bed elevation row. Categorical rows cannot be contoured.
- **Labels** draws the attribute's value (or the category label) at the center
  of every cell large enough to hold it, with **Decimals**, **Font size**,
  **Color** and a **Halo** for contrast. Labels disappear as you zoom out; at
  most a few hundred are drawn per view.
- **Each row keeps its own setup.** The rows, their order and their styles are
  saved with the project and in exported `.swmm-style.json` files, and
  **Cancel** in the style dialog reverts them together, added rows included.

**Edges** and **Vertices** work the same way: check an edge attribute
(boundary, length, terrain slope, conveyance, boundary-condition type, stage,
flow, …) or a vertex attribute (elevation, marker, tag, coupled node, coupling
coefficient and area) to color the wireframe or the markers by it, and scale
the edge width or the marker size by a numeric attribute from the row's
**Symbology** tab. The uniform **Mesh Edges** and **Mesh Vertices** rows keep
the plain wireframe and markers; the slope emphasis of the edges lives on the
uniform row.

Projects saved before this change carried **Elevation Bands** and **Elevation
Isolines** as rows of their own. They open as the **Bed elevation** row's
Filled contours and Contour lines displays, drawn at that row's opacity.

The legend overlay and the Legend panel list every shown row: its classes (or
a color ramp for a continuous attribute), its bands and contours, and, for a
categorical attribute, one row per visible category with its label.

\figtodo{19_cell_fill_categories.png, An Infiltration Method row under Cells coloring the Bellinge mesh with its class table and the legend}

#### Blown-out lids {#manual_blown_out_lids}

A coupled node with a **Surcharge Depth** has a sealed lid (see
\ref manual_sealed_lids). While its lid is blown out, the **Coupled Nodes**
row marks the node with a larger marker in the **Blown-out lid color** (red by
default): a diamond, or a triangle when the vertex markers are diamonds. The
marker sits on the vertex mapped to the node, or for a node mapped only to
cells on its first coupled cell, and it is drawn at every zoom. It follows the
run while the simulation is going and the shown frame when you play back or
step through the 2D results, and it goes away once the lid is capped again. Hiding the
**Coupled Nodes** row hides it too.

**Blown-out lid color** and **Blown-out lid size** sit on the **Coupled Nodes**
row beside the coupled-marker settings. The default size, 20 px, is wider than
the 1D junction symbol drawn above the mesh, so the marker shows around the
node. The legend lists a **Blown-out lid** entry while the shown results have
sealed-lid nodes.

\fig{19_blown_out_marker.png, The red blown-out diamond around junction J_MH with the Blown-out lid entry under Coupled Nodes in the legend}

### Saving

| Choice | What the `.inp` carries |
| --- | --- |
| **Inline in .inp** | `[2D_VERTICES]`, `[2D_TRIANGLES]`, `[2D_VERTEX_NODE_MAP]`, `[2D_TRIANGLE_NODE_MAP]`, `[2D_BOUNDARY_CONDITIONS]`, `[2D_EDGE_CONVEYANCE]` and the `[2D_INFILTRATION*]` family, written directly into the deck |
| **External .2dm** | The same sections in a sibling `.2dm`, referenced by `[2D_MESH_FILE] FILE <path>` |

The engine also reads `[2D_INITIAL_VELOCITY]`, `[2D_INITIAL_QUALITY]` and
`[2D_BOUNDARY_QUALITY]`. SWMMVis has no editor for those three — it round-trips
them unchanged, so hand-edited values survive a save.

Layer-level state that is not part of the SWMM model — styling, sublayer
visibility, panel layouts, the active mesh layer — lives in the project's
`.oswp` sidecar beside the `.inp`. See \ref manual_projects.

### Changing flow units with a mesh

The 2D solver, its options and its results are always in SI units. The mesh file is
in its own units: in meters when it carries the `;; UNITS: SI (m)` line, or when the
model is SI; otherwise in feet. A change of **Flow units** (see
\ref manual_units_change) follows these rules:

| Mesh | Change within US or within SI units | Change between US and SI units |
| --- | --- | --- |
| None | allowed | allowed |
| In meters, declared | allowed | allowed; the mesh is left as it is |
| In meters, undeclared (an SI model) | allowed | allowed; the `;; UNITS: SI (m)` line is written so the mesh keeps meaning meters |
| In feet (a US model, undeclared) | allowed | **refused**: the project stays in US units and the message says why |

Mesh vertices and bed elevations, and the 1D map coordinates, are never
rescaled. **Convert values** restates the 2D inputs that are in project units,
as it does the 1D ones. These include boundary flows, stage series and rating
curves, node coupling dimensions, infiltration, curb lengths, 2D loadings and
aquifer parameters. A change within one unit system restates flow values only.

## Tips and gotchas

- **Set the vertical unit before you generate.** A meters/feet mistake produces
  a perfectly valid mesh at the wrong scale and is very hard to spot afterwards.
- **Constrain, don't just refine.** A breakline as a constraint line puts mesh
  edges *on* the feature. Refining everywhere until the feature happens to be
  resolved costs orders of magnitude more cells and still misses the crest.
- **Let planar areas coarsen.** Use adaptive terrain refinement and choose
  **Maximum target cell size → No limit**. Enable extra spacing around model features only where the
  hydraulic model needs that resolution; geometric constraints remain included.
- **One sliver sets the timestep for the whole domain.** The explicit marcher is
  CFL-limited on the smallest cell. If a run is inexplicably slow, set a
  minimum cell size and regenerate.
- **Review accuracy conflicts.** A node forced to a rim elevation can disagree
  with the DEM. More triangles cannot remove a prescribed elevation offset.
- **Keep the angle requirement deliberate.** The default is 30°. Increasing it
  raises cell counts and can cause refinement cascades around difficult inputs.
- **Keep coupling identities.** Nodes are included by default; close clusters
  may couple through cells instead of being forced into separate mesh vertices.
- **Regenerating the mesh invalidates the coupling.** Run **Remap 1D↔2D**
  afterwards; it reports every node it could not place.
- **Burn the channel after generating the mesh.** If a creek refuses to convey
  water, the usual cause is that the DTM never had it — no amount of refinement
  resolves a bed the raster does not contain. Use **Burn Channels…**, then inspect the channel quality
  report and breakline capture to represent the resulting bed and banks.
- **Check the burn report, not just the mesh.** It names every conduit that was
  skipped and why. A channel that silently did not burn looks exactly like a
  channel that did until you read the row.
- **The maximum incision is a unit tripwire.** Set it to something a little
  deeper than your deepest real channel. A meters/feet mix-up then clamps
  visibly instead of quietly cutting a canyon.
- **`NORMAL_FLOW` with slope 0 is a wall.** The engine needs a non-zero
  friction slope for that BC to pass any water: positive drains the domain,
  negative feeds it.
- **Conveyance is not a boundary condition.** Use it on interior edges to model
  berms, curbs and partial blockages; the BC type still applies independently on
  boundary edges.
- **Preview before you apply cell data.** The Preview pass tells you how many
  cells matched and what the sampling produced, and nothing is written until you
  press Apply.
- **Large meshes:** prefer an external `.2dm` over inline (it keeps the `.inp`
  readable and lets several decks share one mesh); leave the Hilbert reordering
  alone, since it is what keeps the renderer and the solver cache-friendly; turn
  off elevation isolines and vertex rendering while editing; and see
  \ref manual_performance for redraw policy and solver threading.

## Related

- \ref manual_layers — adding the DTM raster and the vector layers that shape the mesh
- \ref manual_crs — the project CRS the mesh is built in
- \ref manual_styling — the mesh style panel and its sublayers
- \ref manual_selection — selection behavior shared with the mesh tools
- \ref manual_hydrology — rain gages and subcatchments
- \ref manual_hydraulics — the 1D network the mesh couples to
- \ref manual_data_objects — the time series and curves boundary conditions reference
- \ref manual_water_quality — 2D initial and boundary quality sections
- \ref manual_simulation_options — the *Mesh* and *2D Surface Routing* pages
- \ref manual_running — running a coupled simulation
- \ref manual_results — 2D results layers and animation
- \ref manual_3d_view — the mesh on the ground or at its bed in the 3D view
- \ref manual_profile_plots — mesh and terrain profiles
- \ref manual_analysis_tools — 2D cell time series and the rainfall visualization
- \ref manual_performance — large meshes and redraw policy
- \ref tutorial_2d_inundation — from a DTM raster to an animated inundation map
- \ref tutorial_1d2d_coupling — capped street inlets coupled to a 2D surface
- \ref tutorial_2d_boundaries — edge boundary conditions and edge conveyance
- \ref tutorial_pure_2d — a stand-alone 2D model with system rainfall
