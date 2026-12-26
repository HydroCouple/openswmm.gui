@page manual_3d_view 05A — The 3D View

## What you'll do

See the project in three dimensions: the network at its invert elevations under
a terrain, storage units standing from invert to rim, the 2D mesh at its bed or
painted on the ground, imagery and GIS layers draped on the ground, and results
animated in place. The 3D view shows the same project, layers, styles and
selection as the map canvas (\ref manual_map_navigation). It is another way of
drawing them, not a separate model.

## Where to find it

| Command | Menu | Ribbon tab | Shortcut |
|---------|------|------------|----------|
| **2D Canvas** / **3D Scene** | **View → Map Renderer** | View, **Renderer** group | — |
| **Perspective** / **Orthographic** / **Plan** | **View → 3D View** | View, **3D View** group | — |
| **Lock Plan View** | **View → 3D View** | View, **3D View** group (**Lock Plan**) | `P` |
| **North Up** | **View → 3D View** | View, **3D View** group | `N` |
| **Toggle Perspective / Orthographic** | **View → 3D View** | — | `O` |
| **Sun and Lighting…** | **View → 3D View** | View, **Lighting** group | — |
| **View Controls** | **View** | View, **3D View** group | — |
| **Exaggeration**, **Ground**, **Ground opacity**, **Network**, **2D mesh** | — | View, **3D Display** group | — |
| **Hillshade**, **Elevation Tint** | — | Terrain, **Terrain Display** group | — |

The single-key shortcuts act only while the map has the keyboard focus. The
3D settings of each kind of object are in its symbology (\ref manual_styling):
groups named **Ground marker (3D)**, **Body (3D)** and **Extrusion (3D)**, and
results rows named **Surcharge (3D)**, **Pipe fullness (3D)** and
**Water surface (3D)**. The lighting defaults are on the **3D View** page of
the Preferences dialog (\ref manual_preferences).

\fig{05a_3d_view_overview.png, The 3D view with a terrain; the network at its inverts and the view controls}

## Step-by-step

### Opening the 3D view

On the **View** tab, the **Renderer** group switches the active project's map
between **2D Canvas** and **3D Scene**; **View → Map Renderer** does the same.
Each open project keeps its own choice, and the project file saves it. A new
window opens in the 3D Scene.

Until you move the camera, or the project restores a saved camera, the 3D view
looks straight down on the area the 2D canvas shows and follows it.
**Zoom Extent** frames the whole model in the 3D view as it does on the canvas.

### Moving the camera

These work whatever tool is active:

| Input | Effect |
|-------|--------|
| Right-drag, or `Alt` + left-drag | Orbit about the point under the pointer |
| Middle-drag | Pan |
| Left-drag with the **Pan** tool | Pan; under any other tool a left-drag belongs to the tool (for example the **Select** box) |
| Scroll wheel, trackpad scroll or pinch | Zoom about the pointer, 1.25× per wheel notch |
| Left double-click | Fly to the point, halving the distance; under a tool other than **Pan** the tool gets the double-click |
| Right-click without moving | The tool's right-click, for example its context menu |
| `←` `→` `↑` `↓` | Pan by 10 % of the view; with `Shift`, 2 % |
| `+` or `=` / `-` | Zoom in ×2 / zoom out ×2 |

Moves ease over a fifth of a second. If the operating system asks for reduced
motion, they jump instead.

The camera has three modes:

| Mode | What you see |
|------|--------------|
| **Perspective** | A perspective view. Tilt runs from straight down to just above the horizon. |
| **Orthographic** | The same camera without perspective, so sizes do not shrink with distance. A scale bar shows. |
| **Plan** | Straight down with grid north up, without perspective. A scale bar shows. |

**Lock Plan View** keeps the view in plan, grid north up, until you unlock it.
While plan is locked, the right-drag pans instead of orbiting. **North Up**
turns the view to face north; it is off in plan and while plan is locked.
**Toggle Perspective / Orthographic** switches between the first two modes.

#### The view controls

The view controls sit in a corner of the 3D view. **View → View Controls**
shows or hides them on every 3D map.

| Control | Effect |
|---------|--------|
| Compass | Click to face north; drag to orbit |
| **Perspective**, **Ortho**, **Plan** | Choose the camera mode |
| Lock | Lock or unlock plan view |
| **Terrain display** | A pop-up with **Exaggeration**, **Opacity** and **Hillshade** |
| **Sun and lighting** | A pop-up with **Azimuth**, **Altitude**, **Shading** and **Brightness**, and **Reset** |
| **Collapse view controls** | Fold the controls into a small pill that names the mode; click it to expand them again |

With the keyboard focus in the controls, `←` and `→` move between them,
`Enter` presses one, and `Esc` leaves. A readout gives the eye height, heading
and tilt in **Perspective**, and the heading and tilt in **Orthographic**. It
also credits the imagery and the online terrain shown.

When the whole model is smaller than 24 pixels on the screen, a marker shows
where it is, with a card and a **Fly to model** button.

\fig{05a_view_controls.png, The view controls with the compass; the camera modes and the terrain and sun pop-up buttons}

#### Editing in 3D

With **Lock plan view while editing** checked (Preferences, **3D View** page,
**Editing** group), choosing a tool that places or moves objects in the 3D view
switches to plan view and locks it. Unchecked, the camera stays free and the
view offers the lock in a chip: **Lock plan view for editing?**.

### Choosing the ground

The **Ground** picker in the View tab's **3D Display** group says what the
ground of the 3D view is:

| Choice | The ground |
|--------|------------|
| **Terrain:** *name* | One row per terrain raster of the project. Choosing one also makes it the active terrain (Terrain tab, **Active Terrain**). |
| **2D mesh bed** | The bed of the project's 2D mesh, and the flat plane outside the mesh |
| **Online terrain (Mapterhorn)** | Worldwide terrain downloaded from the free [Mapterhorn](https://mapterhorn.com) service. It needs an internet connection and a map with a real-world coordinate system. |
| **Flat plane (lowest model elevation)** | A level plane at the lowest elevation of the model |

A choice that cannot apply is grayed, with the reason in its tooltip: without a
terrain a single **Terrain** row is grayed, and without a 2D mesh so is
**2D mesh bed**. The first terrain added to a project becomes its ground.

Changing the ground's kind also sets **Network** and **2D mesh** to that
ground's usual placements. On a terrain, also an online one, both go on the ground. On the mesh bed,
the network goes on the ground. On the flat plane, the network goes to its
invert elevations. Switching between two terrains keeps your placements.

#### Online terrain

A project with no terrain and no 2D mesh starts on the flat plane, and the 3D
view asks: **Show online terrain? The area you view is sent to Mapterhorn.**

- **Show** turns online terrain on, for this project and for every later one
  that has no terrain of its own.
- **Not now** keeps the flat plane. The question returns the next time SWMMVis
  starts.

Neither answer is final. Pick **Online terrain (Mapterhorn)** in the **Ground**
picker to show it in one project, or change **Online terrain when a project has
none** in Preferences, **3D View** page, to **Ask**, **Always** or **Never**.
Projects that are open follow the change at once.

Online terrain is shown as the ground only. Elevations you assign, 2D meshes and
profiles use the project's own terrains. The first terrain or 2D mesh added to
the project takes its place. To make a rough 2D mesh from it, save it first; see
\ref manual_save_online_terrain.

**Beyond the project's own terrain.** When the ground is a terrain of the
project, check **Online terrain** under **Beyond the terrain**, next to the
**Ground** picker, to show online terrain where that raster has no data: outside
it and in its holes. Your raster is unchanged where it has data, and over its
last 4 cells it blends into the online terrain. The box is off until you check
it, and only the places your raster does not cover are requested. It is saved
with the project; a project opened by someone whose preference is not **Always**
opens with it off. Your raster is drawn at once and never waits for the download.

Its finest detail is about 19 m at the equator and 10 m at 60° latitude. Heights
come from different surveys around the world, so they can differ from your
model's datum by meters. SWMMVis downloads the terrain again each time a project
is opened and keeps no copy on disk. The service may itself serve a tile that is
up to a week old.

Without a connection the flat plane stays, and the bottom left of the view says
**Online terrain unavailable**. SWMMVis keeps trying.

**Exaggeration** stretches every height in the 3D view, from 1.0× to 50.0×.

Where no imagery covers the ground, its color is the **Surface Color** (stacked
in the same group). **Choose Color…** sets it. **Follow the Map Background**,
the default, uses the 2D map's background. **World Basemap** lays the bundled
world map under the imagery instead.

### Placing the network and the 2D mesh

**Network** says where the network stands:

| Choice | The network |
|--------|-------------|
| **On the ground** | Draped on the ground with its 2D symbols, flat on the plane when the plane is the ground |
| **At invert elevations** | Standing at the model's elevations, nodes from invert to rim. What the ground hides shows through it, ghosted. |
| **At invert elevations, ground see-through** | The same, drawn on top of the ground |

**Ground opacity** sets how much the ground hides what lies under it. At
100 % the network below the ground is hidden. At the default 40 % it shows
through at 60 %.

**2D mesh** says where a 2D mesh and its results are drawn:

| Choice | The mesh |
|--------|----------|
| **On the ground** | Its cells, edges and vertices painted on the ground, so the ground's bumps never cut them; arrows, streaks and particles follow the ground |
| **At its bed elevations** | The mesh standing at its own bed. Where the bed differs from the terrain, the difference shows. |

When the ground is the 2D mesh bed, **2D mesh** is grayed: the mesh is drawn at
its bed.

The order in the Layers panel counts between the 2D mesh and the imagery
layers. A layer above the mesh paints over its cells at its layer opacity; one
below shows under them.

\fig{05a_network_at_inverts.png, The network at its inverts under a terrain at 40 % ground opacity; the buried pipes ghosted}

### Terrain display, sun and lighting

On the **Terrain** tab (shown once the project has a raster), the
**Terrain Display** group holds **Ground opacity** (the View tab's slider),
**Hillshade**, which shades the terrain by the sun (on by default), and
**Elevation Tint**, which tints it by elevation (off by default).

The sun lights the terrain, the pipes and the manholes. Open
**View → 3D View → Sun and Lighting…** or the view controls' sun button:

| Setting | Effect |
|---------|--------|
| **Azimuth** | Where the sun is, clockwise from north: 0 north, 90 east |
| **Altitude** | How high the sun is: 0 on the horizon, 90 overhead |
| **Shading** | How much the sun shapes the relief, pipes and manholes: 0 % is flat, 100 % leaves no ambient light |
| **Brightness** | How bright the sun makes what it lights: 100 % draws colors as they are |

**Reset** returns to the defaults: azimuth 315° (the northwest), altitude 45°,
65 % shading and 100 % brightness. The same four values are on the
**3D View** page of the Preferences dialog, in the **Lighting** group. They
apply to every 3D view and are not saved in the project.

### The network in 3D

With **Network** at either invert-elevation choice:

- **Nodes** stand from their invert to their rim as round bodies. A junction's
  body is 1.2 m across, or 1.25 times the widest section that joins it if that
  is wider.
- **Conduits, orifices and weirs** run at their offsets as solids shaped and
  sized by their cross sections. Pumps, outlets and links without a section are
  lines. Flow-direction arrowheads are drawn as on the 2D map.
- **Storage units** without a footprint are cylinders from invert to rim. The
  **Body (3D)** group of the storage symbol sets the cylinder's **Width**, in
  junction bodies (default 2), and its **Color** (default the storage fill).
- **Storage units with a footprint** stand on it: a prism with its top at the
  rim and its walls down to the invert, in the **Body (3D)** color. The
  footprint is the storage unit's polygon in `[POLYGONS]`, the rows an EPA SWMM
  5.2 project saves under the storage unit's name, with three or more vertices.
  The 2D map draws the same footprint. **Width** does not apply to a prism.
- **Ground markers** show where a node meets the ground (a terrain or a 2D
  mesh's bed). The **Ground marker (3D)** group of each node kind turns them on
  (**Show ground marker**) and styles them: **Style** **Ring** (a ring lying on
  the ground in the kind's shape) or **Glyph** (the 2D glyph, facing the
  screen), **Size**, **Fill color**, **Ring color**, **Ring width** and
  **Opacity**.
- **Labels** are drawn as on the 2D map, over their objects, wherever the
  horizon and the terrain do not hide them.

Selection, the kind and layer opacity, and the results colors apply in 3D as on
the map.

**Subcatchments** lie on the ground with their fill and outline. The
**Extrusion (3D)** group raises each one to a height that encodes a value:

| Control | Effect |
|---------|--------|
| **Extrude by value** | Raise the subcatchments; off by default |
| **Source** | **Attribute**, or **Result**: the shown results layer's subcatchment variable at the current time step |
| **Attribute** | The attribute that sets the height, for example **Area** or **Impervious (%)** |
| **Scale** | **Linear**, **Square root** or **Logarithmic** |
| **Minimum height** / **Maximum height** | The heights, in meters, of the smallest and largest values |
| **Fixed value range**, **Range from**, **Range to** | Map this range to the heights; otherwise the values' own span (a result's over the run) |

\fig{05a_storage_on_footprint.png, A storage unit standing on its footprint beside a storage unit drawn as a cylinder}

### Imagery and GIS layers on the ground

Basemaps and XYZ tiles, WMTS and WMS layers, GIS rasters and GIS polygon
layers (fill and outline) are draped on the ground. A hidden layer, or one at
0 % opacity, is left out.

Each of these layers chooses its own surface. In its symbology, the
**3D display** group's **Drape on** picker offers:

| Choice | The layer lies on |
|--------|-------------------|
| **Follow the 3D Display's Ground** | The Ground chosen in the View tab's 3D Display group (the default) |
| **Terrain:** *name* | That terrain |
| **2D mesh bed** | The 2D mesh's bed, and the flat plane outside the mesh; grayed without a mesh |
| **Flat plane** | A level plane at the model's lowest elevation |
| **Not shown in 3D** | Nothing: the layer draws on the 2D map only |

A layer that names a terrain no longer in the project shows
**Terrain:** *name* **(not in this project)** and follows the Ground until the
terrain is loaded again.

### The 2D mesh and the water surface

The 2D mesh's cell colors, edges, vertices, velocity arrows and flow streaks
are drawn in 3D where **2D mesh** places them. The 2D results' value labels sit
on the mesh as drawn.

The 2D results layer's **Water surface (3D)** row draws the water as a surface
(**Show the water surface in the 3D view**). Its **Water** group sets the
**Type** (**River**, **Clear**, **Floodwater** or **Custom**), the
**Shallow color** and **Deep color**, and the **Clarity**: the depth of water
through which what is under it fades to about a third.

### Results and animation

The 3D view follows the map's time: the playback controls, **Live rendering**
while a simulation runs, and the results layers chosen for the map
(\ref manual_results). The topmost visible results layer colors the network.

Two rows of the 1D results layer draw only in 3D:

| Row | What it draws |
|-----|---------------|
| **Surcharge (3D)** | A cone over each node that **Mark nodes** names: **Surcharged** (head at or over the rim) or **Flooding** (water leaving the node). The **Cone** group sets its **Color** and its **Base** and **Height** in screen pixels, the same at any distance. |
| **Pipe fullness (3D)** | The water in each pipe, filling it to the depth at the current time. The **Fill** group sets the **Water color** and the **Wall opacity**. Pipes fill only with **Network** at either invert-elevation choice. |

Particles from **Particle Tracking** (Analysis tab, **2D** group) move in 3D
too. The **3D** tab of their style sets what they stand on (**Water surface**
or **Terrain**) and a **Height offset** in meters.

\fig{05a_pipe_fullness.png, Pipe fullness during a run: the water in a pipe at its depth at the current time; seen through the pipe wall}

### Selecting and identifying in 3D

The map tools work in the 3D view: **Select** (click, or drag a box),
**Identify** and the edit tools, with their hints over the view.
A click picks, in this order:

1. A network object, when the network stands at its elevations, even under
   the ground. A storage unit on its footprint is picked anywhere on its prism.
2. A 2D mesh cell.
3. A raised subcatchment.

The status bar's coordinates follow the pointer over the view. Hovering over an
object does not show a tooltip in 3D as it does on the map.

### What the project saves

| Saved with the project | Kept by the application |
|------------------------|-------------------------|
| The renderer shown (2D Canvas or 3D Scene) | The sun and lighting |
| The camera, once you have moved it | Whether the view controls are shown or collapsed |
| Exaggeration, ground opacity, Hillshade, Elevation Tint, World Basemap and Surface Color | **Lock plan view while editing** |
| The Ground, Network and 2D mesh choices | |
| Each layer's **Drape on** choice, when it is not the default | |

A project saved before these choices existed opens with the ground and
placements that it showed then.

## Tips and gotchas

- **The network does not show below the ground.** Set **Network** to an
  invert-elevation choice and lower **Ground opacity**, or choose
  **At invert elevations, ground see-through**.
- **Pipes do not fill.** **Pipe fullness (3D)** needs **Network** at an
  invert-elevation choice.
- **A storage unit's Width does nothing.** It has a footprint in
  `[POLYGONS]`, so it stands on that instead of a cylinder.
- **A top at the ground flickers.** Where a storage unit's rim lies exactly at
  the ground, its top can flicker between shown and ghosted.
- **Starting on the 2D canvas.** Set the environment variable
  `SWMMVIS_MAP_RENDERER=2d` before launching, and new windows open on the
  2D canvas.
- **Slow drawing.** The 3D view draws with the graphics device through Metal,
  Vulkan or Direct3D 11. On a software adapter the log warns that rendering
  will be slow. Setting `OPENSWMM_RENDER_PERF=1` logs the adapter and each
  frame's timing (\ref manual_performance).

## Related

- \ref manual_map_navigation — the 2D map canvas
- \ref manual_layers — the layers the 3D view drapes on the ground
- \ref manual_styling — the symbology the 3D view shares with the map
- \ref manual_2d_mesh — the 2D mesh and its bed elevations
- \ref manual_results — results layers, styling and animation
- \ref manual_performance — graphics devices, redraw policy and large models
