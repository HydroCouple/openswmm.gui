@page manual_interface 02 — The Interface

## What you'll do

Learn what every part of the SWMMVis window is and what every command does. This is
a reference chapter — use the tables to find a command, then follow the chapter link
to the chapter that explains the workflow behind it.

## Where to find it

The whole main window. Commands live in three places at once:

- the **menu bar**, where every capability has a menu home, including every
  Mesh 2D tab command under **Model → Mesh ▸**;
- the **ribbon**, a tabbed compact toolbar with captioned groups (Home, View,
  Model, Data, Terrain, Mesh 2D, Features, Analysis), with **Undo**, **Redo**
  and the Command Palette launcher at the right end of the tab strip;
- the **tool wheel** on every map: selection and navigation tools on every tab,
  plus the current tab's map modes;
- the **playback strip** under the map, while the map has results;
- the **Command Palette** (`Ctrl+Shift+P`), which searches all of them by name.

Keyboard shortcuts listed here are the defaults; rebind any of them in
**Help → Keyboard Shortcuts…** (see \ref manual_shortcuts).

\htmlonly
<div class="manual-layout-map" aria-label="Numbered guide to the application window">
\endhtmlonly
\fig{02_window_regions.png, The real application window with its ribbon; project tabs; map; docks and status bar}
\htmlonly
<div class="manual-region-overlay" style="aspect-ratio:1600/920">
<span class="manual-region" style="left:91%;top:5%" aria-label="1 Ribbon">1</span>
<span class="manual-region" style="left:68%;top:12%" aria-label="2 Project tabs">2</span>
<span class="manual-region" style="left:37%;top:15%" aria-label="3 Map canvas">3</span>
<span class="manual-region" style="left:11%;top:14%" aria-label="4 Layers and Object Browser">4</span>
<span class="manual-region" style="left:96%;top:14%" aria-label="5 Properties and Section View">5</span>
<span class="manual-region" style="left:74%;top:82%" aria-label="6 Bottom panels">6</span>
<span class="manual-region" style="left:3%;top:98%" aria-label="7 Status bar">7</span>
</div>
</div>
\endhtmlonly

## Step-by-step

### Window layout

The screenshot above shows a real SWMMVis session with the site-drainage example
open. The numbered overlays identify the regions in the guide below; the underlying
image is an unaltered application capture. Docks can be moved or
tabbed together, so a saved workspace may have a different arrangement.

| Region | How to recognize it | What to do there |
|---|---|---|
| **1. Ribbon tabs and command row** | Home; Model; Data; Features and Analysis across the top, plus Terrain and Mesh 2D when the project has that content; Undo, Redo and the Command Palette at the right end of the tabs | Choose a task family; then use its labeled command groups |
| **2. Project tabs** | Welcome and the model name immediately above the map | Switch projects or return to the Welcome page |
| **3. Map canvas** | The network and subcatchment polygons in the center, with the round tool wheel button near one edge | Navigate; select; draw; inspect layers and results |
| **4. Layers and Object Browser** | Dock tabs listing map layers or SWMM object categories | Choose a layer or find an object by name |
| **5. Properties and Section View** | Values and cross-sections for the selected object | Inspect and edit the model; check the selected object's geometry |
| **6. Bottom panels** | Message Logs; Attribute Table and Simulation Status | Read messages; edit/query tables; inspect simulation progress |
| **7. Status bar** | Engine; flow units; offset mode; coordinates; scale and CRS | Check the active project's units and coordinate context |

**View → Layer Styling Dock** opens the live style editor. Its dock position
can differ from the screenshot because the application remembers your workspace.
The mesh editing controls are on the contextual **Mesh 2D** ribbon tab, shown
when the active project has a mesh; terrain controls are on **Terrain**, shown
when the active project has a raster. Import a mesh or raster to reveal them.

On macOS the **menu bar** is at the top of the display, outside the captured
application client area. On Windows and Linux it normally belongs to the window.
The **Terrain** and **Mesh 2D** tabs appear when the project has the
corresponding layers; the playback strip appears under the map when it has
results.

Docks may be nested, tabbed together, dragged as a group, or floated; the layout is
saved on exit and restored at the next launch. Right-clicking an empty part of the
ribbon row opens a short menu of the dock toggles — the ribbon rows themselves
are managed by the tab strip and cannot be hidden individually.

### The ribbon

The ribbon is one row of buttons under a tab strip; the tools follow the selected
tab. The tab you were last
on is restored at the next launch
(`SWMMVis::MainWindow/CompactToolbarTab`).

Buttons are grouped into captioned **ribbon groups** — a caption under a row of
buttons, closed by a vertical rule, in the ArcGIS Pro idiom. Frequent commands
have large faces (a 26 px icon over a label of one or two lines). Related families
sit in **stacks**: columns of up to two rows, each a small icon beside its label.
Every row is its own button, so nothing in a stack is hidden behind a dropdown.
Every ribbon button shows its label; there are no icon-only buttons on the ribbon.

Each command has exactly one place on the ribbon. The menu bar still lists every
command, and the **Command Palette** finds any of them by name. The tool wheel
repeats a tab's map modes next to the map; those items are the same commands, so
their checked state matches the ribbon.

#### Undo, Redo and the Command Palette

The right end of the tab strip holds **Undo**, **Redo** and the Command Palette
launcher, drawn as a *Search commands* field with its shortcut. They stay visible
whichever tab is current and do not make the tab strip taller.

#### The tool wheel

Every map has a round **tool wheel** button (the hub), on the right edge a quarter
of the way down to start. The hub shows the current tool. Click it and the wheel
springs open: the core tools fly out to an inner ring that opens toward the middle
of the map, and the current tab's map modes sit on an outer ring under a
"*Tab* tools" label. The current tool is filled with the accent color and ringed.
Pick a tool and the wheel folds back into the hub, which then shows that tool.
The hub lies flat on the map and lifts (shows a shadow) only while you point at it.
Point at an item for its name; keep pointing for its shortcut and how to use it.

| Ring | Tools |
|---|---|
| Inner (every tab) | **Select**, **Select by Polygon**, **Pan**, **Zoom In**, **Zoom Out**, **Full Extent**, **Zoom to Selection**, **Measure** |
| Outer, Model tab | **Edit Network**; **Add Node** (Junction, Outfall, Storage, Flow Divider, Virtual Junction, Inlet Junction, LID Node); **Add Link** (Conduit, Pump, Orifice, Weir, Outlet); **Add Catchment** (Subcatchment, Rain Gage) |
| Outer, Terrain tab | **Terrain Profile** |
| Outer, Mesh 2D tab | **Select Cells**, **Select Vertices**, **Select Edges**, **Mesh Profile** |
| Outer, Features tab | **Edit Features**, **Edit Vertices**, **Move**; **Draw** (Point, Line, Polygon) |
| Outer, Analysis tab | **1D Profile**, **2D Profile** |

Home and Data add no outer ring. **Add Node**, **Add Link**, **Add Catchment** and **Draw**
are families: a small corner mark shows they hold more than one tool. The item
shows the member you used last; clicking it lists all of them.

- **Move:** drag the hub anywhere on the map. When the wheel opens near an edge or
  a corner, it slides inward so every tool stays on the map, and it folds back to
  where you left the hub.
- **Fixed positions without dragging:** the hub's context menu, or
  **View → Map Tools Position ▸**, offers the four corners and the middle of each
  edge.
- **Close without picking:** click anywhere off the tools, click the hub again, or
  press `Esc`.
- **Hide:** **Hide Map Tools** in the hub's context menu, or uncheck
  **View → Map Tools**. Every tool stays in its menu and the Command Palette.
- **Keyboard:** `F6` moves focus to the hub (and shows it if hidden); `F6` again
  returns to the map. `Enter` or `Space` opens the wheel on the current tool; the
  arrow keys move around the rings, `Home`/`End` jump to the first or last tool,
  `Enter` or `Space` picks, and `Esc` folds the wheel back to the hub (`Esc` again
  returns to the map).
- **Reduced motion:** with **Reduce motion** on in Preferences (or the operating
  system), the wheel opens and folds without the fly-out.

The wheel is left out of **Export Map** and **Copy View**. Its position and
visibility apply to every project window and persist under `SWMMVis::MapTools`.

#### The playback strip

When the active map has a 1D or 2D results layer (including the live layer of a
running simulation), a strip of playback controls appears directly under the map
(below the project tabs' area, above the bottom panels), where HydroCouple
Composer keeps its time bar. It replaced the Animation ribbon tab and keeps every
one of its options, left to right:

| Control | What it does |
|---|---|
| **Skip Back** | Step back one output time |
| **Play** | Start playback; while frames advance — timed playback or a live run being followed — it shows the pause symbol and pauses (**Pause** stays in the menu) |
| **Stop** | Stop and return to the start |
| **Skip Forward** | Step forward one output time |
| **Cycle** | Restart from the beginning at the end (highlighted while on) |
| Timeline | Drag the thumb or click the track; the shaded band behind the thumb is the look-back window |
| Animation time | The current date and time; type one and press `Enter` to jump to it |
| **Window** | The look-back window in minutes |
| **Speed** | 0.25×, 0.5×, 1×, 2×, 4× or 8× |
| **Show Legend** | The legend box on the map |
| **Show date/time** | The date and time box on the map |
| **Live rendering** | Follow the incoming results of a running simulation |
| **Set Style** | The style dialog for the selected results layer |

Icon buttons stay muted until you point at them; toggles are tinted while on.
Uncheck **View → Playback Controls** to hide the strip even when there are
results; check it to bring it back. The choice persists under
`SWMMVis::Playback/Visible`.

#### Ribbon tabs and groups

| Tab | Groups (left to right) |
|---|---|
| **Home** | **Project** (New; Open; Save; stacks: Save As, Export Map; Copy View) · **Navigate** (Select; Pan; Zoom In; Zoom Out; Full Extent; Zoom to Selection; Identify; Measure) · **Selection** (By Location; Search; stacks: Invert, Upstream; Downstream) · **Import** (stacks: SWMM Output, 2D Results; 2D Mesh, Vector Data; Raster Data, Delimited; Web Layers, WFS; Basemap) · **Run** (Execute; stacks: Pause, Cancel; Simulation Status) |
| **View** | **Renderer** (2D Canvas; 3D Scene) · **3D Display** (**Exaggeration** spin; **Ground** picker: one row per terrain of the project (Terrain: *name*; choosing it also makes it the active terrain), 2D mesh bed, Online terrain (Mapterhorn), Flat plane (lowest model elevation); **Beyond the terrain** check box **Online terrain**: worldwide terrain where the project's has no data; **Ground opacity** slider: how much the ground hides what lies under it (at 100 % the network below the ground is hidden; the default 40 % shows it through at 60 %); **Network** picker: On the ground, At invert elevations, At invert elevations, ground see-through; **2D mesh** picker: On the ground (the cells, edges and vertices painted on the ground), At its bed elevations (the mesh at its own bed; where the bed differs from the terrain the difference shows); the Layers panel's order counts between the 2D mesh and the imagery layers (basemaps, WMTS/WMS, rasters, drawn GIS layers): a layer above the mesh paints over its cells in 3D at its layer opacity, one below it shows under them. A choice that cannot apply is grayed, with the reason in its tooltip; a change of the ground's kind resets Network and 2D mesh to that ground's usual placements (a terrain: both on the ground; the mesh bed: the network on the ground; the flat plane: the network at its inverts), and the first terrain added to a project becomes its ground; stack: World Basemap, Surface Color) · **3D View** (Perspective; Orthographic; Plan; stacks: Lock Plan, North Up; View Controls) · **Lighting** (Sun and Lighting); the 3D view is described in \ref manual_3d_view · **Window** (Panels ▾ — every dock toggle; stacks: Layer Styling, Styles; Welcome) |
| **Model** | **Edit** (Edit Network) · **Nodes** (stacks: Junction, Outfall; Storage, Flow Divider; Virtual Junction, Inlet Junction; LID Node) · **Links** (stacks: Conduit, Pump; Orifice, Weir; Outlet) · **Catchment** (stacks: Subcatchment, Rain Gage; Assign Rain Gages, Snowpack; Unit Hydrograph; **Climate ▾** split button over Temperature, Wind, Snow, Evaporation, Solar Radiation and Frozen Ground) · **2D Mesh** (Generate Mesh) · **Simulation** (Simulation Options) |
| **Data** | **Data Objects** (stacks: Time Series, Curve; Pattern, Transect; Street, Inlet; Aquifer, LID Control; Control Rule) · **Processes** (stacks: Pollutant, Land Use; Reactions, Initial Quality; Water Age, Heat) · **Setup** (Import Features; stacks: User Flags, Project CRS; Text Layers) |
| **Terrain** *(contextual)* | **Active Terrain** · **Vertical Units** · **Invert Offsets** · **Profile** · **Terrain Display** (Ground opacity, the View tab's slider; Hillshade; Elevation Tint) |
| **Mesh 2D** *(contextual)* | **Mesh** (active-mesh picker over Auto-couple Nodes and Remap 1D↔2D; Burn Channels) · **Process** (**Show commands for** picker: Surface Flow, Infiltration, Groundwater, Surface Quality, Snow or Heat) · **Select** (Cells; Edges; Vertices; stack: Clear Selection, Edit in Table) · *the picked process's group* · **Cell Data** (From Raster; From Shapefile) · **Profile** (Mesh Profile) — see \ref manual_2d_mesh |
| **Features** | **Layer** (New Layer) · **Edit** (Edit Features; Delete) · **Draw** (Point; Line; Polygon) · **Modify** (stacks: Add Part, Add Hole; Edit Vertices, Move) — see \ref manual_feature_layers |
| **Analysis** | **Results Layers** (the **1D results** and **2D results** pickers) · **Report** (Summarize; Report; Tabular View; Tabular Results) · **Plots** (Time Series; 1D Profile; 2D Profile; stacks: Rainfall Visualization, Saved Profiles; Saved 2D Sections) · **Network** (stacks: Flow Balance Downstream, Flow Balance Upstream; Travel Time Downstream, Travel Time Upstream) · **Export** (Export 2D Results) · **Toolbox** (Analysis Toolbox) |
| **Extension tabs** | Each loaded GUI extension can add its own named tabs, such as the data extension's **Data** tab for USGS monitoring sites and elevation footprints, which appears beside the built-in **Data** tab |

\fig{02_ribbon_home_tab.png, The Home tab with its Project; Navigate; Selection; Import; Run and Window groups}

\fig{02_ribbon_model_tab.png, The Model tab showing the Edit; Nodes; Links; Catchment and 2D Mesh groups}

\fig{02_ribbon_features_tab.png, The Features ribbon for creating and editing GeoPackage feature layers}

#### Contextual tabs

| Tab | Appears when |
|---|---|
| **Terrain** | The active project's canvas holds at least one raster layer, its map has a real-world coordinate system (so **Online terrain (Mapterhorn)** can be the first DEM), or its 3D ground is online terrain |
| **Mesh 2D** | The active project's canvas holds a 2D mesh layer or a 2D results layer |

A small dot beside the label marks a contextual tab. Both are hidden again as
soon as what brought them goes, and they follow the active project
tab. The playback strip follows the same rule for results layers.

GUI extensions can add their own named ribbon tabs and command groups. An
extension can provide multiple tabs, each with independent visibility and commands.

#### Split buttons

**Climate** on the Model tab is a **last-used split button**. The button's face
mirrors the member you used last, including its checked state, and the arrow opens
the family menu. The tool wheel's families (**Add Node**, **Add Link**, **Add
Catchment**, **Draw**) remember their last-used member the same way.
The remembered member persists under `SWMMVis::Ribbon/LastUsed/<family>`.

#### Narrow windows

Each ribbon row watches its own width. A group is either open or folded; no
button ever loses its label:

| Mode | Appearance |
|---|---|
| **Full** | Large faces with the label under each icon, stacks with the label beside each icon; caption shown |
| **Collapsed** | The whole group becomes one button with the group's icon, its caption and a chevron; clicking it lists the group's commands with their icons and labels |

On the Home tab, **Import** folds first and then **Navigate**; **Run** and
**Selection** never fold. On the other tabs the trailing groups fold first. Groups that host pickers rather than buttons — **Results Layers**, the
Terrain groups, the Mesh 2D pickers — and groups with a single command never
fold. Home needs
about 2200 px to show every group open, so Import is folded in most windows;
Model, Data, Terrain, Mesh 2D and Features stay fully open at 1600 px, and Data,
Terrain, Mesh 2D and Features at 1440 px. The exact widths depend on the
platform font.

Groups are promoted back only after the row has 32 px of slack, so dragging the
window edge across a threshold does not make the ribbon flicker. The **Command
Palette** launcher sits at the right end of the tab strip.

\fig{02_ribbon_compact_modes.png, The Home ribbon row at three window widths showing open and collapsed groups}

#### Mesh 2D tab

The tab holds pickers and commands only; vertex, edge and cell values are edited
in **Properties** and the **Attribute Table**, so the tab keeps its width whatever
is selected. Pick a process to show its commands:

| Process | Commands |
|---|---|
| **Surface Flow** | Edit boundary conditions in **Properties** or the **Attribute Table**; no process command group is shown |
| **Infiltration** | **Infiltration to Selection…** for the selected cells · **Review Ownership…** |
| **Groundwater** | **Groundwater Panel** · **Assign Spatial Values** · **Model Settings** · **State** |
| **Surface Quality** | **Surface Quality…** · **Assign Surface Quality…** |
| **Snow** | **Assign Snow…** |
| **Heat** | **Heat Properties from Raster…** |

See \ref manual_2d_mesh.

#### Terrain toolbar

Shown on the **Terrain** tab.

| Group | Controls | What it does |
|---|---|---|
| **Active Terrain** | **DEM** raster picker | Chooses the DEM used for Z sampling and invert estimation. **Online terrain (Mapterhorn)**, last in the list, downloads the model's area and uses it, see \ref manual_save_online_terrain |
| | **Save Online Terrain** | Downloads worldwide terrain of an area as a raster of the project, see \ref manual_save_online_terrain |
| **Vertical Units** | **Units** combo (m / ft); conversion label; **×** factor spin box | `ModelZ = DEM_Z × factor` — auto-detected from the raster CRS and the project flow units; override when the detection is wrong |
| **Invert Offsets** | **Node Δ** and **Link Δ** spin boxes with unit labels, one above the other | `InvertElev = DEM_Z × factor + Δ`, signed, in model vertical units |
| **Profile** | **Terrain Profile** | Traces a terrain profile — see \ref manual_profile_plots |

### The menu bar

Every table below lists the menu's items in the order they appear, including the
items that are added at run time.

#### File

| Item | Shortcut | What it does |
|---|---|---|
| **New** | `Ctrl+N` | Creates a blank untitled project immediately from your preference defaults — no dialog. See \ref manual_projects |
| **Open** | `Ctrl+O` | Opens a `.inp`; `.gpkg` or `.oswp` |
| **Open Recent ▸** | | Up to 20 previously opened files by short name — full path on the tooltip — followed by **Clear Recent Files** |
| **Close** | `Ctrl+W` | Closes the current tab: a project after its save prompt; the Welcome tab is hidden; an extension's document closes as its **×** does. Project tabs have no **×**, so this and the tab's right-click **Close** are how a model is closed |
| **Save** | `Ctrl+S` | Writes the model back to its own file |
| **Save As…** | `Ctrl+Shift+S` | Writes to a new path; the format comes from the file-type dropdown |
| **Import ▸** | | See the sub-table below |
| **Map Image…** | | Exports the active map view. PNG is written; SVG / DXF / EMF are offered but not implemented and report so |
| **Print** | `Ctrl+P` | Prints the active view |
| **Exit** | `Ctrl+Q` | Quits — each dirty or untitled project gets its close prompt first. On macOS Qt moves this to the application menu |

**File → Import ▸**

| Item | What it adds | Chapter |
|---|---|---|
| **Open SWMM Output** | A SWMM binary `.out` results layer | \ref manual_results |
| **Add 2D Results…** | A SWMM 6 `.h5` 2D results file | \ref manual_results |
| **Add Vector Data** | Any GDAL/OGR vector source | \ref manual_layers |
| **Add Raster Data** | Any GDAL raster source | \ref manual_layers |
| **Add WMS Data** | A WMS / WMTS / WCS service layer | \ref manual_layers |
| **Add WFS Data** | Features from a Web Feature Service | \ref manual_layers |
| **Add Basemap** | A stored XYZ / tile basemap; its **Local File** tab also adds local raster basemaps | \ref manual_layers |
| **Add Delimited Data** | A delimited-text table — as points or as a tabular layer | \ref manual_attribute_tables |
| **Add 2D Mesh…** | An existing `.2dm` mesh | \ref manual_2d_mesh |

#### Edit

| Item | Shortcut | What it does |
|---|---|---|
| **Undo** | `Ctrl+Z` | Undoes the last map/model edit on the **active project's** stack |
| **Redo** | `Ctrl+Shift+Z` / `Ctrl+Y` | Redoes it |
| **Copy** | `Ctrl+C` | Copies the active view to the clipboard |
| **Select** | | Activates the click / rubber-band selection tool |
| **Select by Polygon** | | Selects everything inside a polygon you draw |
| **Invert Selection** | | Selects what was not selected |
| **Select Upstream** | | Traces the network upstream of the selection |
| **Select Downstream** | | Traces the network downstream of the selection |
| **Search** | `Ctrl+F` | Opens the attribute/name search |
| **Edit Existing** | `Ctrl+E` | Toggles the edit session. Must be on to move; reshape or delete existing geometry; adding new features does not need it |

See \ref manual_selection and \ref manual_map_editing.

#### View

| Item | Shortcut | What it does |
|---|---|---|
| **Zoom In** | `Ctrl++` | Zoom-in tool (checkable) |
| **Zoom Out** | `Ctrl+-` | Zoom-out tool (checkable) |
| **Zoom Extent** | `Ctrl+Shift+F` | Fits every visible layer |
| **Zoom To Selection** | `Ctrl+Shift+J` | Fits the union of the selected objects |
| **Pan** | | Pan tool (checkable) |
| **Measure** | `Ctrl+Shift+M` | Measures distances and areas on the canvas |
| **Show Legend** | | Toggles the draggable legend overlay on the active canvas |
| **Map Tools** | | Shows or hides the tool wheel on every map |
| **Map Tools Position ▸** | | Puts the tool wheel in a corner or at the middle of an edge of the map |
| **Move Focus to Map Tools** | `F6` | Moves keyboard focus to the tool wheel's hub; again returns to the map |
| **Playback Controls** | | Shows or hides the playback strip under the map; it appears only while the map has results |
| **Panels ▸** | | The dock toggles, including Time Series, 1D Profiles and 2D Profiles — see the table below |
| **Layer Styling Dock** | `Ctrl+8` | Shows or hides the live layer-styling editor; opening it loads the layer selected in **Layers** |
| **Appearance ▸** | | **System** / **Light** / **Dark**; mirrors the Preferences Appearance page |
| **Command Palette…** | `Ctrl+Shift+P` | Opens the palette |

#### Model

| Item | What it does | Chapter |
|---|---|---|
| **Add Node ▸** | Add Junction · Add Virtual Junction · Add Inlet Junction (street conduits only) · Add Outfall · Add Flow Divider · Add Storage. Every node tool places freely on empty canvas; clicking a conduit inserts the node there by splitting it (outfalls excepted) | \ref manual_map_editing |
| **Add Link ▸** | Add Conduit · Add Pump · Add Orifice · Add Weir · Add Outlet | \ref manual_map_editing |
| **Add Subcatchment** | Draws a subcatchment polygon | \ref manual_hydrology |
| **Add Rain Gauge** | Places a rain gage | \ref manual_hydrology |
| **Climate ▸** | Temperature · Evaporation · Wind · Snow · Solar Radiation — all five open the tabbed Climatology dialog on the matching tab (Solar Radiation opens the Evaporation tab, since solar feeds Hargreaves ET) | \ref manual_climate |
| **Add Text** | Places a text annotation | \ref manual_map_editing |
| **Assign Rain Gages…** | Binds gages to subcatchments and RDII inflows spatially — Thiessen area majority or natural-neighbor weights — previewed first and applied as one undo step | \ref manual_hydrology |
| **Data Objects ▸** | See the sub-table below | \ref manual_data_objects |
| **Import Feature Layer…** | Converts GIS features into SWMM objects with column mapping and update/skip handling | \ref manual_map_editing |
| **Simulation Options…** | The paged `[OPTIONS]` editor | \ref manual_simulation_options |
| **Water Age Sources...** | Initial age of water entering by each source pathway (`WATER_AGE_SOURCES`) | \ref manual_water_quality |
| **Initial Quality...** | Per-node and per-link initial concentrations (`INITIAL_QUALITY`) | \ref manual_water_quality |
| **Reaction System...** | Species; kinetics and the `.rxn` file (`REACTION_*`) | \ref manual_water_quality |
| **Heat Configuration...** | `[HEAT_SOURCES]`; `[HEAT_FLUXES]` and radiative / solar / cloud forcing | \ref manual_water_quality |
| **User Flags…** | Defines the `[USER_FLAGS]` schema | \ref manual_projects |
| **Generate Mesh…** | Opens the 2D mesh generator. A DTM raster is optional — without one; vertex elevations come from junction rim elevations | \ref manual_2d_mesh |
| **Burn Channels…** | Burns selected open-channel sections into the active mesh, with undoable network replacement; no DEM is required | \ref manual_2d_mesh |
| **Set Project CRS…** | Chooses or changes the project's coordinate reference system | \ref manual_crs |
| **Mesh ▸** | Every Mesh 2D tab command, in tab order: **Process ▸** (the six processes, checkable); Auto-couple, Remap 1D↔2D and Burn Channels…; the selection tools, Clear Selection and Edit in Table; Assign Infiltration to Selection… and Review Ownership…; Assign Groundwater… and the groundwater pages; Surface Quality…, Assign Surface Quality…, Assign snow… and Heat Properties from Raster…; From Raster…, From Shapefile… and Mesh Profile. Burn Channels… and the three Assign commands are also at the top of the Model menu | \ref manual_2d_mesh |
| **Terrain Profile** | Traces a terrain profile | \ref manual_profile_plots |
| **Save Online Terrain as Raster…** | Downloads worldwide terrain of an area as a raster, for rough 2D meshes | \ref manual_save_online_terrain |

**Model → Data Objects ▸** — every entry opens that category's editor in *browse*
mode: nothing is created automatically; use the editor's own **Add**/**New**
button. Categories without an editor in this build are shown disabled with a
tooltip naming what is missing.

| Item | Editor |
|---|---|
| **Time Series…** | `[TIMESERIES]` — inline records or an external file |
| **Curves…** | `[CURVES]` — storage; diversion; rating; shape; control; tidal and the five pump types |
| **Time Patterns…** | `[PATTERNS]` |
| **LID Controls…** | `[LID_CONTROLS]` |
| **Pollutants…** | `[POLLUTANTS]` |
| **Land Uses…** | `[LANDUSES]`; `[BUILDUP]`; `[WASHOFF]` |
| **Aquifers…** | `[AQUIFERS]` |
| **Snowpacks…** | `[SNOWPACKS]` |
| **Control Rules…** | `[CONTROLS]` |
| **Transects…** | `[TRANSECTS]` |
| **Streets…** | `[STREETS]` |
| **Inlets…** | `[INLETS]` |
| **Unit Hydrographs…** | `[HYDROGRAPHS]` |

#### Analysis

| Item | Shortcut | What it does | Chapter |
|---|---|---|---|
| **Execute** | `Ctrl+R` | Runs the active project | \ref manual_running |
| **Pause Execution** | | Pauses the selected run — checkable; toggle again to resume | \ref manual_running |
| **Cancel Execution** | `Ctrl+.` | Pauses; then asks whether to stop. Stopping flushes whatever the engine produced to `.out` / `.rpt` and loads the partial results | \ref manual_running |
| **Summarize Results** | | The run summary | \ref manual_analysis_tools |
| **Report** | | The two-panel report viewer over the project's `.rpt` | \ref manual_running |
| **Tabular View** | `Ctrl+Shift+A` | Raises the **Attribute Table** dock and focuses it — it is not a separate window | \ref manual_tabular_results |
| **Plot Time Series** | `Ctrl+T` | Plots the selection; or arms a one-shot map pick | \ref manual_time_series_plots |
| **Plot 1D Profile** | `Ctrl+Shift+T` | Picks a path of nodes and links and plots the HGL profile | \ref manual_profile_plots |
| **Plot 2D Profile** | | Draws a polyline across the 2D mesh: terrain plus the active 2D results layer's animated depth and maximum-depth envelope | \ref manual_profile_plots |
| **Rainfall Visualization…** | | Compares every rain gage's series on one chart | \ref manual_analysis_tools |
| **Flow Balance Downstream** | | Flow balance over the downstream sub-network | \ref manual_analysis_tools |
| **Flow Balance Upstream** | | Flow balance over the upstream sub-network | \ref manual_analysis_tools |
| **Travel Time Downstream** | | Travel time downstream of the selection | \ref manual_analysis_tools |
| **Travel Time Upstream** | | Travel time upstream of the selection | \ref manual_analysis_tools |
| **Show Mass Balance** | | Wired to the same handler as **Report** — opens the same report viewer; the continuity ledgers are sections of the `.rpt`. There is no separate mass-balance dialog | \ref manual_running |

#### Animation

| Item | What it does |
|---|---|
| **Play** | Starts map animation (checkable) |
| **Pause** | Pauses it (checkable) |
| **Stop** | Stops and rewinds (checkable) |
| **Backward** | Steps one frame back |
| **Forward** | Steps one frame forward |
| **Set Style** | Opens the layer style dialog for the layer selected in **Layers**; falls back to the topmost visible layer |

See \ref manual_results.

#### Tools

| Item | Shortcut | What it does |
|---|---|---|
| **Plugins…** | | Read-only listing of every file-format filter — built-in and engine-discovered. See \ref manual_plugins |
| **Style Manager…** | | Browse; apply; save; import and export saved Rule Lists from the per-user style library. See \ref manual_styling |
| **Preferences…** | `Ctrl+,` | The Preferences dialog. On macOS Qt moves this into the application menu. See \ref manual_preferences |

#### Window

Built at run time, so the middle of the menu changes as you work.

| Item | Shortcut | What it does |
|---|---|---|
| **Minimize** | `Ctrl+M` | Minimizes the main window. Individual project tabs cannot be minimized |
| **Zoom** | | Toggles the main window between maximized and normal |
| *(project list)* | | One checkable entry per open project sub-window; the active one is checked. Selecting one activates and focuses it |
| *(open dialog list)* | | One entry per open modeless dialog; most recently used first. Selecting one first clamps the dialog back onto a connected screen; then raises it — this is the recovery path for a dialog left on a monitor you have since unplugged |
| **Bring All to Front** | | Raises every project window; then the main window; then the dialogs |
| **Reset Window Positions** | | Discards saved geometry for the main window and every named dialog and gathers all open windows back onto the current screen. Dock layout; splitter sizes and header state are left alone |

#### Help

| Item | Shortcut | What it does |
|---|---|---|
| **Show Welcome Page** | | Re-opens the Welcome tab |
| **Help** | `F1` (platform help key) | Present in the menu but **not connected to anything** in this build — it does nothing |
| **Keyboard Shortcuts…** | | Opens Preferences on the **Keyboard** page |
| **About** | | The About dialog with the component and license browser. On macOS Qt moves this to the application menu |

\figtodo{02_menu_model_expanded.png, The Model menu expanded with the Add Node; Add Link; Climate; Data Objects and Mesh submenus}

### The document area and its tabs

The center of the window is a tabbed document area. Each tab is one document:

- the **Welcome** tab (see \ref manual_introduction);
- one **project window** per open model, titled by the file name, with a trailing
  `*` while it has unsaved changes.

Tabs are movable. The Welcome tab and documents that extensions open (a script in
the editor, for example) have a close **×**, forced to the right of the tab label
on every platform; closing the Welcome tab only hides it. A project tab has no
**×**: close the model with **File → Close** (`Ctrl+W`), which closes the current
tab, or with **Close** in the tab's right-click menu. Either runs that project's
save prompt.

Each tab's icon says what it holds: a house for the Welcome page, a small network
for a model, and for a document an extension opens, the extension's own icon (a
code page for a Python script) or, when it has none, a plain page.

Each project window owns its own map canvas, model layer, selection manager, undo
stack, results layers and engine handle. Switching tabs re-binds the ribbon, every
dock, and the status-bar widgets to the newly active project — including its flow
units, offset mode, engine version and CRS. Two projects with different unit
systems can therefore be open side by side without interfering.

The document area's background and the Welcome tab track the application theme
(`mdiworkspacechrome`), so the workspace does not flash a light panel in dark mode.

### Dock panels

Dock panels have toggle actions in **View → Panels ▸** and behind the **Panels ▾**
button in the Home tab's **Window** group, which opens the same list, including
**Time Series**, **1D Profiles** and **2D Profiles**. Hiding a plot panel retains its plot tabs so they are available
when you show it again. **Layer Styling** has its own View-menu entry and shortcut.

Panels that share a dock area are tabbed, with their tabs above the panels; the
current tab is underlined in the accent color.

A panel's shortcut belongs to its **View → Panels → Go to Panel ▸** command: it opens the
panel if it is closed and moves the keyboard focus into it, and pressing it again leaves the
panel open. Hide a panel with its toggle in **View → Panels**, which has no default shortcut.

| Panel | Shortcut | What it shows | Chapter |
|---|---|---|---|
| **Layers** | `Ctrl+1` | The layer tree — ordered; groupable; per-layer visibility and opacity; filter box. Clicking a SWMM kind row focuses that category in the Object Browser | \ref manual_layers |
| **Object Browser** | `Ctrl+2` | Every SWMM object grouped by category; with per-category ordering and the **Add New…** entry points | \ref manual_object_browser |
| **Properties** | `Ctrl+3` | The property grid for the current selection. Its title tracks what is selected — *Properties — &lt;name&gt;* or *Properties — &lt;kind&gt; (N features)*. Several 2D mesh elements of one kind are edited together: shared values show, differing ones read **Mixed**, and **Apply** writes the changed fields as one undo step | \ref manual_object_browser |
| **Attribute Table** | `Ctrl+4` | The tabular view of a layer's features; with the attribute calculator and selection sync | \ref manual_attribute_tables |
| **Legend** | `Ctrl+5` | The docked legend for the active canvas's layers | \ref manual_styling |
| **Simulation Status** | `Ctrl+6` | One row per running or finished simulation with progress; selecting a row targets Pause / Stop at that job | \ref manual_running |
| **Message Logs** | `Ctrl+7` | Timestamped Information / Warning / Error messages from the GUI and the engine; auto-scrolled to the newest row | \ref manual_running |
| **Layer Styling** | `Ctrl+8` | The always-open variant of the Symbology tab; edits apply live to the canvas and follow the layer selected in **Layers** | \ref manual_styling |
| **Section View** | `Ctrl+9` | The cross-section drawing for the selected link or transect | \ref manual_object_browser |
| **Groundwater** | | The aquifer under the 2D mesh: zones colored on the map, a soil column you can drag, wells and boundaries, and chemistry for each zone | \ref manual_2d_mesh |
| **Features** | `Ctrl+0` | Editable GIS layers; fields; feature attributes; vertex coordinates and elevation sources | \ref manual_feature_layers |
| **Time Series** | | Time-series plot tabs; hiding the panel retains the plots | \ref manual_time_series_plots |
| **1D Profiles** | | Network profile plot tabs | \ref manual_profile_plots |
| **2D Profiles** | | Mesh profile plot tabs | \ref manual_profile_plots |
| **Analysis Toolbox** | | Tools grouped by plugin and toolset, with text search, tag filters and a shared run history | \ref manual_extensions |

\fig{02_docks_default_layout.png, An example dock arrangement with the Object Browser; Properties; Message Logs and Attribute Table}

Use **Analysis Toolbox** in the **Analysis** ribbon's **Toolbox** group, or open
**View → Panels → Analysis Toolbox**, to browse tools provided by enabled
extensions. Search by name or description, or use **Tags** to check one or more
categories. A tool must match every checked tag. Double-click a tool or press
Enter to open its dockable panel. The same command on an extension's ribbon
opens that panel with its current inputs and selections.

The toolbox's **History** tab collects tool runs for the current application
session. Each tool panel also shows its own results and messages. See
\ref manual_extensions for the Data tools, progress, cancellation and output
handling. The **Overview Map** navigator is not created in this build. See
\ref manual_map_navigation for the supported navigation tools.

### Working with tables in dialogs

To reveal a long label or make room for more columns, drag the divider between
two column headers. The last column can be resized too. Double-click a divider
to fit that column to its contents. Dialogs that remember their layout restore
your column widths when reopened; those widths remain adjustable.

In sortable tables, click a column header to sort ascending and click it again
to reverse the order. The header arrow shows the current direction. Numeric
results sort by value, including statistics and rainfall summaries. Sorting a
profile-path or GIS-sublayer picker keeps each row attached to its original
item, so select the desired row and accept as usual.

Tables whose row order defines the input keep that order: curve points,
time-series entries, pattern factors, transect stations and rule sequences are
examples. Resize their columns in the same way; use the editor's row controls
to change the input sequence. For filtering and selecting objects with a
query, see \ref manual_attribute_tables.

### Status bar

The status bar is a dark ink bar in both themes: captions are muted and values
bright. Left to right, all of these are permanent widgets on the right-hand side of
the bar; transient messages (*Opening &lt;file&gt;…*, tool hints) appear on the left.

| Widget | What it does | Writes |
|---|---|---|
| **Engine** | Picks the engine used to run the **active project**: *SWMMVis 6.0.0-alpha.4*; *SWMM 5.3.0 (Legacy)*; and *SWMM 5.2.4 (EPA)* when its worker is bundled. Disabled until a project is open | Per-project engine selection |
| **Flow units** | `CFS` · `GPM` · `MGD` · `CMS` · `LPS` · `MLD`. Changing it asks whether to convert the model's values or keep them (see \ref manual_units_change); every unit suffix in the UI follows | `[OPTIONS] FLOW_UNITS` |
| *progress* | A stage label plus a bar; arbitrated between simulation runs; project opens and the plain busy spinner |  |
| **Offsets** | `Depth [toggle] Elevation` — the active side is shown bright. Flipping it asks whether to convert the existing link offsets or keep their numbers (see \ref manual_units_change); the prompt is skipped for a model with no links | `[OPTIONS] LINK_OFFSETS` |
| **Coordinates** | Live cursor position in canvas CRS units, in fixed-width figures; with a `Z:` suffix when a terrain raster can be sampled |  |
| **Scale** | Editable combo — pick a preset or type `1:N` |  |
| *CRS* | A button with a globe and the canvas CRS authority code (no caption; its tooltip names it); click to open the CRS picker | Project CRS — see \ref manual_crs |

\fig{02_status_bar.png, The status bar with the Engine; Flow units; Offsets; Coordinates; Scale and CRS widgets}

### Changing flow units or the offset mode {#manual_units_change}

A change of **Flow units** asks first. **Cancel** is the default, and Esc also cancels; either
leaves the model as it was.

- **Convert values** restates every number that carries a unit, so the model stays physically
  the same. That covers lengths, areas, flows, rainfall, control-rule thresholds, and the time
  series and curves by what uses them. It also covers the empirical coefficients whose
  conversion is proven by running the model in both units: weir, orifice and outlet
  coefficients, divider weirs, storage functions, LID drains, groundwater flow, buildup,
  loadings (2D loadings too) and washoff. The prompt says how many values in how many sections
  change, and its **Details** list the control rules with their new thresholds.
- **Keep values** keeps the numbers and reads them in the new units, so the model changes. Use it
  when the numbers were already in the new units and only the label was wrong. This is what EPA
  SWMM does.
- A change within US units (CFS, GPM, MGD) or within SI units (CMS, LPS, MLD) affects flow
  values only.
- Some items cannot be converted safely, so they are left unchanged and listed under **Details**:
  - expressions in treatment, groundwater-flow and control-rule formulas
  - external files such as rain, climate and hot start
  - time series used by objects of different units, or by none

  The same list is written beside the model as `<model>.units_change.txt`.
- Open dialogs are closed and the undo history is cleared. Results from an earlier run keep the
  units of that run. They are marked out of date in the Layers panel until the model runs again.
- A model with no data switches without a prompt.
- A project whose 2D mesh is stored in feet stays in US units (see \ref manual_2d_mesh).

A flip of **Offsets** asks the same way:

- **Convert offsets**: every pipe stays where it is, and its offsets are shown as elevations (or
  depths).
- **Keep values**: the numbers stay and are read the other way, so the pipes move. The prompt
  names any offset that would fall below its node invert; those are set to 0.

In Elevation mode an offset is an elevation, as in EPA SWMM. Editing a node's invert (in
Properties, the Attribute Table or a bulk edit) or attaching a link end to another node leaves
the pipe where it is: only its depth above the node changes. An end that would fall below the
node invert is set to 0, and the status bar names it. A link drawn on a terrain raster sits at
the sampled elevations in either mode. In Depth mode a pipe moves with its node.

### Command Palette

`Ctrl+Shift+P`, or the launcher at the right end of the ribbon tab strip.

A frameless popup with a filter box and a relevance-sorted list of every registered
command — dock toggles and dialog launchers included. Type to filter; `↑`/`↓` to
move; `Enter` to trigger or toggle the selected command; `Esc`, or clicking away,
to dismiss. Commands that are currently disabled are grayed and cannot be
triggered, which makes the palette a quick way to find out *why* something is
unavailable.

\fig{02_command_palette.png, The Command Palette filtered to a few matching commands}


### Keyboard shortcuts

**Help → Keyboard Shortcuts…** opens Preferences on the **Keyboard** page, which
hosts the shortcut editor.

| Control | What it does |
|---|---|
| Filter box | Narrows the command tree |
| Command tree | Every registered command; grouped by category; showing its current binding |
| Key-sequence editor | Records the new binding you press |
| **Assign** | Applies the recorded sequence — live and persisted immediately; there is no separate Apply |
| **Clear** | Removes the binding |
| **Reset** | Restores the selected command's default |
| **Reset All** | Restores every default |
| Conflict label | Explains why an assignment was blocked or warned about |

Conflict policy: an exact duplicate of another command's binding **blocks**
Assign and names the command that holds it; a sequence on the platform-reserved
list only produces a warning. Overrides are stored under `SWMMVis::Shortcuts`,
keyed by the command's stable id, so they survive upgrades. The full default list
is in \ref manual_shortcuts.

\fig{02_shortcut_editor.png, The Keyboard page of Preferences with a command selected and its key-sequence editor}

### Theme

**View → Appearance ▸** and **Preferences → Appearance** are two views of one
setting.

| Mode | Behavior |
|---|---|
| **System** | Follows the operating system's light/dark appearance; live |
| **Light** | Always light: paper surfaces with ink text |
| **Dark** | Always dark: deep navy surfaces |

The theme is a token-driven palette with a blue accent, applied through an
application style sheet on top of Qt's Fusion style: the current ribbon tab is
raised with an accent underline, selected rows get a soft accent fill, and the
status bar stays a dark ink bar in both schemes. Icons are drawn in two tones —
the glyph in the text color with an accent detail — and re-tinted through a
theme-aware icon factory, so they stay legible in both schemes; selected items
show one tone and disabled ones are muted. Changing the mode in either place
updates the other immediately. **High contrast** and **Reduce motion** are on the
same Preferences page (see \ref manual_preferences); neither changes data colors.

### Drag and drop

Drop `.inp` or `.oswp` files from your file manager anywhere on the main window and
they open as projects — several at once if you drop several. Files of other types
are rejected by the drag itself, so the cursor tells you before you let go. To add
GIS data to an open project, use **File → Import ▸** rather than dropping.

### Context menus

**On the map canvas.** There is no general canvas context menu. Right-click is
handled by the active tool: with **Select** or **Edit Vertex** active, right-clicking
a link offers **Delete vertex** / **Delete this vertex** on a vertex and **Insert
vertex here** on a segment; with the mesh vertex tool active it reports the picked
vertex's **Elevation Z**. See \ref manual_map_editing.

**On a layer row in the Layers panel.**

| Group | Items |
|---|---|
| Navigation | **Zoom to Layer** · **Show in Overview** |
| Data | **Open Attribute Table** · **Show Feature Count** · **Plot Time Series…** · **Set as Active Results Layer** (results layers only) |
| Order | **Move to Top** · **Move Up** · **Move Down** · **Move to Bottom** |
| Layer | **Rename Layer** · **Duplicate Layer** · **Remove Layer** |
| Display | **Filter…** · **Set Layer Scale Visibility…** · **Hide Layer** / **Show Layer** |
| Styling | **Properties…** · **Styles ▸** (**Edit Symbology…** · **Copy Style** · **Paste Style**) |

On a **category header** row: **Move Category Up** · **Move Category Down**. On a
SWMM **kind** sub-row: **Show**/**Hide &lt;kind&gt;** · **Properties…** · a list of
that kind's features with **Plot timeseries…**, truncated with a *… +N more (use
Object Browser)* entry.

**On the Object Browser.**

| Row type | Items |
|---|---|
| Category header | **Add New…** · **Sort Category A→Z** · **Reset Category to Default Order** |
| Object | **Edit…** · **Properties…** · **Delete…** · **Move to Top** / **Move Up** / **Move Down** / **Move to Bottom** · **Reset to Default Order** |

Object types whose editor is not yet implemented show **Delete** disabled with an
explanatory tooltip. See \ref manual_object_browser.

## Tips and gotchas

- **The menu bar is the complete surface.** Several commands are menu-only by
  design, and every ribbon command also has a menu entry.
- **A grayed command usually means "no project" or "no edit session."** Add-feature
  tools need an open project; move, reshape and delete need **Edit Existing** on.
- **`Esc` returns to the Select tool**, and the tool wheel's hub then shows Select.
- **Pause and Stop act on the run selected in Simulation Status.** With several
  runs in flight and no selection, they refuse and tell you to pick one.
- **Dock layout is saved with a version stamp.** After an upgrade that changes the
  toolbar structure, an incompatible saved layout is discarded and the default
  layout is used — that is expected, not a fault.
- **If a dialog disappears**, look in **Window** — every open modeless dialog is
  listed there and selecting it pulls it back onto a connected screen. **Reset
  Window Positions** is the blunt instrument for the same problem.

## Related

- \ref manual_introduction — installation and first launch
- \ref manual_projects — projects; saving; undo and multiple open models
- \ref manual_preferences — appearance; shortcuts and defaults
- \ref manual_shortcuts — the default shortcut list
- \ref manual_map_navigation — the canvas tools in depth
- \ref manual_layers — the Layers panel and every data source
- \ref manual_object_browser — the Object Browser; Properties and Section View
- \ref manual_running — the Simulation Status and Message Logs docks in use
- \ref manual_results — the playback strip and map animation
