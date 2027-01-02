# Changelog

All notable changes to SWMMVis are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

Only one pre-6.x tag exists in this repository (`v5.2.4`, the imported
legacy Delphi GUI baseline), so the `6.0.0-alpha.2` and `6.0.0-alpha.3`
headings below are delimited by the version strings in `CMakeLists.txt`
(`PROJECT_VERSION_SUFFIX`) and `vcpkg.json` rather than by tags:
`6.0.0-alpha.2` covers the SWMMVis rewrite up to and including
2026-07-12, `6.0.0-alpha.3` covers everything from the
`6.0.0-alpha.3` version bump to the `6.0.0-alpha.4` bump (2026-09-08),
and `6.0.0-alpha.4` covers everything from that bump onward. No
`v6.0.0-alpha.2` tag was ever cut. Generated with support from
[`git-cliff`](https://git-cliff.org) (config: `cliff.toml`).

## [Unreleased]

- **2D groundwater is marked experimental until it has been validated.** The Groundwater panel, the
  Groundwater Model Settings, Tables and State windows, the Groundwater group in the 2D options and
  the manual now say so. Check its results against measurements or another model before relying on
  them. The aquifers of subcatchments are not affected.
- **The installers ship the engine's HydroCouple components (experimental).** A component run and
  **Open in Composer** no longer need a component library folder: when the field in *Analysis →
  Component execution* is empty, the folder shipped with SWMMVis is used, and the field shows
  where it is. A folder you set is still used first. The folder holds its own copy of the engine
  library, of the same build as the application's. HydroCoupleComposer 2 is still needed and has
  no released installer yet; when only it is missing, the message now asks for it alone.
- **RDII and land use results can be plotted.** A node's RDII is listed in total and by unit
  hydrograph group with its short, medium and long responses; a subcatchment's buildup and washoff
  are listed in total and by land use, for each pollutant. They are in the Plot Variables picker
  and the map's Plot Time Series menu, from the `.out` and from runs kept in a GeoPackage project.
  **Stack Parts** on the plot toolbar stacks the parts of one total. Runs started in SWMMVis keep
  these series when the model has them, so their results files are larger; the model is unchanged.
- **Zoom to Layer works on 1D output, 2D output and mesh layers.** A 1D output layer had no extent,
  so the command did nothing. When a model's coordinate system was corrected after opening, its mesh
  and output layers kept the old one and could not be drawn or zoomed to; they now take the new one.
  When a layer cannot be placed on the map, the status bar and the message log say why.
- **AI provider connections.** *Preferences → AI providers* keeps connections to the AI models you
  have access to, with your own keys, for extensions to use. Keys go into the system's password
  store and never into settings or projects.
- **Extensions can talk to AI providers (SDK 1.15).** `IAiConnections` sends a conversation through
  a connection you added and streams the reply, tool calls included, without giving the extension
  your key. SWMMVis asks before an extension uses a connection for the first time. Preferences
  shows the answers, which can be changed, and the tokens each extension used.
- **Extensions can offer tools to an assistant (SDK 1.15).** `IAgentTools` lets an extension add a
  tool with the kind of thing it does, so that an assistant can ask you before it runs one that
  changes, writes or downloads something. `IObjectProperties` lists an object's editable properties
  and their values.
- **Undoing an extension's edit no longer crashes SWMMVis.** The Properties panel kept reading the
  model that the undo had closed when the same object was selected again.
- **Data Sources is three extensions, installed from the catalogue.** Elevation data, USGS
  observations and NOAA precipitation with design storms are no longer in the installer. Install
  the ones you want from **Tools > Plugins > Browse**; each is updated and released on its own.
  Saved settings, including the USGS key, move to them at the first start. Each has its own
  Analysis Toolbox folder, and they share one optional Data ribbon tab.
- **More than one plugin can be installed from Browse.** After the first installation, the window
  for the next one opened on the empty last page with only a Close button.
- **The catalogue can gain tiers.** SWMMVis knows the new **Official** tier, for HydroCouple
  extensions that are downloaded on request. It shows a listing with a tier it does not know as
  **Community**. Before, one such listing made it refuse the whole catalogue.
- **A newer installed extension replaces the bundled one.** When the version installed from the
  catalogue is newer than the one shipped with SWMMVis and fits it, SWMMVis loads the installed
  one at the next start. Before, the shipped one always won.
- **Browse says whether an extension fits before it is downloaded.** A listing can name the
  extension SDK, Qt and compiler it was built with, and SWMMVis compares them with its own.
- **Extension releases.** SWMMVis releases carry the extension SDK for each platform. The SDK has
  a packaging tool, and a reusable workflow builds an extension on four platforms and drafts its
  release with the manifest the registry reads.
- **A listing's compiled files are compared with the engine.** A registry listing can name the
  engine interface a part was built against and, for each file, the C++ toolchain. SWMMVis
  compares both with the compatibility key of its own engine: **Browse** says when a listing
  was built for another engine, and **Install** takes the file built with the engine's
  toolchain. An engine that publishes no compatibility key leaves such a listing marked as
  checked at installation, as before.
- **Installed file-format plugins reach the engine.** At start, SWMMVis adds the folders of
  installed engine file-format plugins to `OPENSWMM_PLUGIN_PATH`, after any folder already
  named there. An engine that has a plugin search path then lists such a plugin with its own:
  in the file dialogs, in the writer, output and report lists of **Simulation Options**, and by
  id in the model's `[PLUGINS]` table, so the model stores no path. A version is handed over
  only while its folder holds exactly the files of its receipt, unchanged. An engine without a
  plugin search path does not read the variable, and nothing changes there.
- **Wind on the 2D surface.** *Simulation Options → 2D Surface Routing* has a **Wind** tab. Wind comes
  from a speed and a direction time series, or from a program during the run. The tab shows the
  strongest wind in the series with the way it pushes the water, and sets the drag law, the depth
  where the wind fades out and the densities. It is hidden when the engine does not have
  `WIND_STRESS`.
- **Plugins window: Installed and Browse.** **Tools → Plugins…** now has two tabs. **Installed**
  lists file formats, engine process components and SWMMVis extensions, each with where it came
  from. **Browse** lists the HydroCouple catalogue of components, plugins and assistant skills,
  read-only: this version does not install from it. SWMMVis asks before the first catalogue
  request and makes none until you choose **Check now** or **Check daily**; **Preferences →
  Network** has the setting, a **Catalogue address** for an organization's own copy, and **Work
  offline**, which stops it. Privacy statement updated to version 1.2.
- **Install a plugin from the catalogue.** **Install…** on the **Browse** tab downloads a
  listing's files from its author's release page on GitHub, and nowhere else. The download is
  refused unless the catalogue's signature was checked, the file has the size and SHA-256 the
  catalogue lists, the archive unpacks without leaving its folder, and the package is the listed
  identifier, version and kinds. SWMMVis shows what the package holds and asks before anything is
  installed; a **Community** listing asks twice. Plugins are kept per user with a receipt that
  lists every file's SHA-256, and an extension's library is loaded at the next start only while
  it still matches its receipt. **Remove** deletes an installed plugin. **Work offline** stops
  every download. Privacy statement updated.
- **Installed components reach the engine and Composer.** At start, SWMMVis adds the folders of
  installed model components, adapters and workflows to the hosted engine's component search
  path, and the folders of installed compute backends to its backend search path. A version is
  handed over only while its folder holds exactly the files of its receipt, unchanged; otherwise
  the message log names the file. New **Analysis → Open in Composer…** writes a composition from
  the saved model, by the code that builds a component run, to `compositions/<name>/` beside the
  model and opens HydroCoupleComposer's window on it with the installed components in its
  palette. Reading a composition back is not in this version, and an engine file-format plugin
  from the catalogue is not yet connected to `[PLUGINS]`.
- **Plugin updates and revoked versions.** **Tools → Plugins…** gains an **Updates** tab. It
  lists every installed plugin of which the catalogue lists another version; **Review update…**
  runs the same checks and questions as a first install, and the new version then takes the place
  of the old one. Nothing is updated by itself. A version the registry has revoked is switched off
  when a signed catalogue names it and at every start, before anything is loaded: its files are
  moved aside, it is named with the day and the reason in the message log and on the **Updates**
  tab, and it is not offered for installation again. **Browse** counts what is new, what can be
  updated and what was revoked.
- **Plugin catalogue: signature, replay and fit.** A copy of SWMMVis that carries the registry's
  public key keeps a catalogue only when `index.json.sig`, an Ed25519 signature published beside
  it, holds for that key; a kept copy changed on disk is not loaded. SWMMVis carries the
  HydroCouple Registry's key, so a catalogue the registry did not sign is refused; a copy built
  without the key says the signature is not checked. A catalogue older than the one kept is refused
  even after the kept copy is deleted. **Browse** now says whether a listing has a file for this
  computer, in **Status** and under **This computer**.
- **Implicit groundwater step and soil layer spacing.** Groundwater Model Settings: **Time stepping**
  can advance all aquifer cells in one step, with the flow between them solved implicitly
  (`GW_SOLVER IMPLICIT`), and **Layer spacing** sets how the soil layers share the column
  (`SIGMA_LAYERS`). Both are hidden with an engine that does not have them.
- **Separate steps for the soil column and the saturated zone.** Groundwater Model Settings, **Time
  stepping**: with Independent stepping, each cell's column and its saturated zone can take steps of
  their own (`ZONE_CLOCKS SPLIT`). Off by default; it helps fine cells in permeable soil. Hidden with
  an engine that does not have the option.
- **Check margin for independent groundwater steps.** Groundwater Model Settings, **Time stepping**:
  how long a cell may wait for a check after its accuracy limit asks for one (`GW_CHECK_MARGIN`).
  Automatic is the surface Max time step; a smaller margin is usually faster. Hidden with an engine
  that does not have the option.
- **The time integration of the finite-volume solver follows the spatial order (2026-12-24).**
  Simulation Options, Hydraulics: choosing second order selects RK2 and choosing first order
  selects Euler, as the engine does by default. An integrator picked by hand, or named in the
  model, is kept until the order is changed.
- **Scenario Manager.** A project saved as a GeoPackage (`.gpkg`) keeps its history. The **Scenario
  Manager** tab commits revisions, starts and switches scenarios, names milestones, compares two
  revisions on the map and in a table, combines scenarios, updates them from Baseline, and exports
  and applies patch files. The **Scenarios** pane lists scenarios, revisions and runs. **Result
  deltas** colors the map by the change from a baseline run, **Plot vs baseline** plots the selected
  objects against it, and **Control actions** lists what rules and API calls set during a run.
  **Clean up** frees the space old revisions and runs take. These commands are disabled for `.inp`
  models, which open, save and run as before. The Welcome tab has an example with scenarios.
- **Export project.** **File, Export project** writes a copy of a GeoPackage project with the
  input files it stores, to send or archive as one file. The dialog lists any file it cannot include.
- **The Linux packages run on any 64-bit x86 processor.** They are built on Ubuntu 24.04. The newer
  build machine's compiler and libraries needed AVX2 and FMA and a newer glibc.
- **The macOS packages state the lowest macOS they run on: 14 (2026-12-24).** Nothing set a
  deployment target, so every binary was stamped with the build runner's own macOS version and
  the package would not open on anything older. The build workflow now builds SWMMVis, the
  engine, the plug-ins and every vcpkg dependency for macOS 14.0 (`MACOS_MINIMUM`, and the
  triplets in `packaging/macos/vcpkg-triplets`), and a new step,
  `scripts/check_macos_minimum.py`, reads the stamp of every executable and library in the
  package and fails on one that needs anything newer. 14 is what the bundled NumPy needs.
  The optional Metal worker is the exception: its LLVM needs macOS 15.
- **Quitting SWMMVis during a run no longer damages its results.** Quitting in the middle of a 2D run
  could abort the app and leave a `.2d.h5` file that does not open. SWMMVis now waits until the run has
  closed its files, which can take a few seconds on a large model.
- **LID units show all twelve saved values.** Total inflow, surface infiltration, pavement percolation
  and soil percolation, which the engine now saves with `SERIES LID`, can be plotted like the other
  eight. The size estimate in **More results to keep** counts them too.
- **The macOS disk image holds only SWMMVis.** It also showed `include`, `lib` and `share` folders
  with files for developers, and Apple's notary service rejected the image for two unsigned
  libraries in them. The SDK has its own download, and the licenses that were in those folders are
  now inside the app.
- **Roofs can drain straight onto the 2D mesh.** A subcatchment's **Outlet** can now be **2D mesh
  cells**: the cells around its building, found by the run, or cells you choose with their shares.
  Set it in the properties, the attribute table or **Deliver Roof Runoff to Cells…** for many roofs
  at once, each as one Undo step. The map draws lines to the receiving cells and the mesh has a
  **Roof Cells** row. **Create Roof Subcatchments from Buildings…** makes one subcatchment per
  building polygon, and the mesh panel's **Building (hole)** use leaves buildings out of the mesh.
  Needs an engine with `swmm_2d_hole_cells`.
- **A new mesh is not saved while a roof drains to cells chosen on the old one.** The rows kept
  their old cell numbers, so the runoff could land on the wrong cells. Set those roofs to
  **Automatic**; their cells can be chosen again once the new mesh is saved. Roof rows stored in a
  separate mesh file now follow edits; the file's old rows used to come back at the next open. Needs
  MeshKit 0.4.2, which `cmake/FetchMeshKit.cmake` now pins.
- **A model with a subcatchment that has no outlet is no longer saved.** The file could not be
  opened again. The message names the subcatchments.
- **Rainfall by region of the 2D mesh (HydroCouple/openswmm.engine#411).** Simulation Options, 2D
  Surface Routing, Processes: **By region…** beside **Rainfall mode** gives the cells of a region
  tag their own rain gage and factor (`[2D_RAINFALL]`). Other cells follow the rainfall mode. The
  edit is one Undo step. Needs an engine with `swmm_2d_rainfall_tags_set`.
- **The Windows and Linux packages carry the engine's CUDA plugin (2026-12-21).** The build
  workflow installs the CUDA Toolkit's compiler on the Windows and Linux legs (CUDA 13.5; no GPU is
  needed to compile), builds the engine's `openswmm_gpu_cuda` plugin beside its OpenMP one, and the
  existing bundling rules put it and its CUDA runtime library in the installer, the archive and
  the AppImage. The plugin is compiled only and no workflow runs it; it loads on a machine with
  an NVIDIA driver and is skipped elsewhere. The AppImage step keeps the driver's `libcuda.so.1`
  out of the bundle. Needs an engine with `OPENSWMM_GPU_EXTRA_PLUGIN_DIR`; an older `engine_ref`
  is packaged without the plugin.
- **Particle tracking runs in the engine (2026-12-21).** The 2D particle tracer (mesh flux
  reconstruction, random walk, sidecar writer) now lives in `openswmm.engine` as a post-processor
  with a C API (`openswmm_particle_tracking.h`), also bound in the engine's Python and WASM
  packages. **Particle Tracking** keeps its dialogs, panel, layer, report and project settings;
  `runParticleTrace` drives a `SWMM_ParticleTracker` and `ParticleTraceReader` reads the same
  `.ptrace-<n>.h5` sidecars through `swmm_ptrace_*`, so existing traces open unchanged. The GUI
  needs an engine with that header (build gate sentinel `swmm_ptrack_run`); the tracer's numerical
  tests moved to the engine (`tests/unit/output/test_particle_tracker.cpp`).
- **Builds against MeshKit 0.4.1 (2026-12-21).** `cmake/FetchMeshKit.cmake` pins the MeshKit
  0.4.1 release (formerly 0.3.3): 0.4.0's size zones, slope match, shape passes and river cell shape,
  which the meshing panel needs, plus 0.4.1's documentation fixes.
- **A meshing panel beside the map (2026-12-20).** **Generate Mesh** opens a docked panel instead of
  a dialog, so the map stays usable while a mesh is set up. Its eight pages follow the order a mesh
  is set up (**Area and terrain**, **Cell sizes**, **Rivers and channels**, **Terrain fit**, **Pipes
  and nodes**, **Cell values**, **Run log**, **Constraint preview**), each with its everyday settings
  first and the rest under **Advanced**; the manual's chapter 19 maps every old control to its new
  place. One **Layers that shape the mesh** table replaces the boundary, point, line, region and
  corridor pickers: each layer is a mesh area, size zone (no cell touching it larger than its
  size), region, break line, river or channel, or fixed point, and **Draw size zone on map** draws
  one without leaving the panel. **Preview sizes** colours the map by the largest cell the size
  rules allow and estimates the cell count (within about 45% on three example models at a minimum
  angle up to 28°). On **Terrain fit**, **Slope match** keeps vertices whose removal would tilt a
  cell away from the terrain's slope, and **Shape passes** (Cell sizes → Advanced) move free
  vertices toward equilateral triangles; slope match is off by default. Saved meshing settings load
  into the new table unchanged. Needs MeshKit 0.4.0.
- **New meshes default to a 28° minimum angle and 3 shape passes (2026-12-21).** At the former 33°,
  with near-equilateral seeding on, refinement re-meshed open ground several times finer than the
  cell sizes asked: 2.6 to 28 times the cells on the example models, and the river quad strips of
  the channel example were dropped. At 28° the mesh follows the cell sizes, and the shape passes
  win back part of the shape without adding cells. Saved projects and saved preferences keep their
  angle; settings saved before shape passes existed load with them off.
- **Longer river cells, and roughness per river (2026-12-21).** On **Rivers and channels**, each
  corridor has a **Cell shape**: cells this many times as long as they are wide, 3 for a new
  corridor and up to 5, so the rows of quads follow the channel; bank pairs shorten cells at bends.
  A corridor can also have its own **Manning's n**, and **Fit channel cells to the terrain** off
  keeps its cells as laid out where the ground is rough instead of stopping generation. **Conduit
  strip cell shape** (Rivers and channels → Advanced, default 2) does the same for conduit strips.
  Saved corridors keep their along spacing and give the same mesh. Needs MeshKit 0.4.0.
- **An Adaptive Mesh tab for 2D runs (2026-12-20).** *Simulation Options* › *2D Surface Routing*
  gains an **Adaptive Mesh** tab for `[2D_OPTIONS] AMR` and its five settings (terrain tolerance and
  ratio, surface tolerance, adapt interval, coarsest level). The tab shows the mesh's refinement
  tree and offers **Dynamic** only for a mesh generated with the **Hierarchical (refinable)**
  method. It lists the settings the engine refuses under Dynamic (two-stage RK2, Coriolis or
  turbulence, heat transport on the mesh, 2D groundwater, mesh snow, frozen ground), and **OK**
  warns before applying them. A channel burn now drops the mesh's refinement tree and says so,
  since the burned cells no longer match it.
- **The refinement level of an adaptive 2D run (2026-12-20).** The 2D results of a run with
  `[2D_OPTIONS] AMR DYNAMIC` list a **Surface — Refinement level (derived)** field: at each report,
  the tree level of the run cell that holds each mesh cell (0 for a base triangle of the
  hierarchical mesh; a cell the run keeps as authored shows its own level). Add it from the
  styling dialog's field list. Results without the engine's `Mesh2_face_level` dataset list nothing
  new.
- **Online terrain in the 3D view (2026-12-19).** A project with no terrain and no 2D mesh can show
  real relief instead of a flat plane, from Mapterhorn, a free worldwide elevation service that is
  updated regularly. The 3D view asks first, and nothing is downloaded without a yes. **Show** turns
  it on for this and later projects, **Not now** asks again at the next start, and either can be
  changed at any time in the View tab's **Ground** list (**Online terrain (Mapterhorn)**) or in
  Preferences, **3D View** page (**Ask**, **Always**, **Never**). It is shown as the ground only:
  assigned elevations, 2D meshes and profiles use the project's own terrains, and the first terrain
  or 2D mesh added takes its place. The view and exported pictures credit the source, the About
  dialog lists its terms, and the privacy statement says what the service receives. SWMMVis reads
  the tiles itself, so there is no new dependency.
- **Online terrain for rough 2D meshes (2026-12-19).** **Save Online Terrain as Raster…** (Model
  menu and Terrain tab) downloads the worldwide terrain of the model's area, or of what the map
  shows, and adds it to the project as a GeoTIFF that the mesher samples like any other. Three
  levels of detail (10 to 19 m cells worldwide, finer where the service has it) and one value to add
  to the heights for the model's datum. If any tile is missing, nothing is written. The Terrain tab
  now also appears while the 3D ground is online terrain.
- **Online terrain beyond the project's own (2026-12-20).** With a terrain of the project as the 3D
  ground, the View tab's **Beyond the terrain** check box shows online terrain where that raster has
  no data, outside it and in its holes, blended over the raster's last cells. It is off until
  checked, saved with the project, and shown only. **Save Online Terrain as Raster…** can also save
  **A box drawn on the map**, dragged on the 2D map or the 3D view, and can fill the gaps of the
  project's terrain, so that one raster covers the whole mesh.
- **Terrain profiles of online terrain (2026-12-21).** A terrain profile traced with no terrain
  raster, on a map with a real-world coordinate system, plots Mapterhorn's heights along the line
  instead of asking for a DEM. The area around the line is downloaded when the tracing ends and is
  held in memory while the profile is open; nothing is written to disk or added to the map. It
  follows the online terrain preference: at once with *Always* or an online Ground, after a
  question with *Ask*, and not at all with *Never*.
- **Fixed: a crash when the main window was destroyed with a plot tab open (2026-12-21).** A tab
  closed with its project waits to be deleted; the plot dock no longer listens for its end, which
  could come after the dock's own.
- **Mapterhorn as the DEM (2026-12-20).** The Terrain tab's DEM list ends with **Online terrain
  (Mapterhorn)**. Picking it downloads the model and a margin beside the model and makes that the
  active terrain, listed as **Mapterhorn**, so inverts, Z, profiles, imports and meshes use it.
  Picking it again downloads it afresh in place of the earlier one. The Terrain tab now shows for
  any map with a real-world coordinate system, so a project with no raster can start there.
- **The active terrain comes back (2026-12-20).** A project with more than one raster opened with
  whichever of them loaded first as its terrain, and a vertical unit set by hand was replaced by
  the one detected from the raster. It now opens with the terrain and the unit it was saved with,
  and the Terrain tab shows both.
- **Rasters that declare their vertical unit (2026-12-19).** A raster whose band says its heights are
  in meters or feet is read that way. Until now the unit was guessed from the map's coordinate
  system, so heights in meters on a State Plane map in feet were taken for feet. Layer information
  also shows a raster's own description and credit.
- **3D pictures without the buttons (2026-12-19).** Export Map, Copy and Print of the 3D view no
  longer include the compass, the view buttons and the plan-lock chip. The scale bar and the
  credits stay.
- **A Groundwater panel beside the map (2026-12-19).** The 2D aquifer is edited in a dock instead
  of the 2D Groundwater window. **Zones** colors the cells by zone or by a property, outlines the
  chosen zone, follows the map selection both ways, and has a soil column whose water table and
  base can be dragged. **New Zone** works from the selected cells. **Features** places wells, edge
  boundaries, node beds and conduit links from the map, where each shows as a marker that opens it,
  and draws which way the water goes. **Chemistry** sets starting values,
  sorption, decay, dispersivities and, for the first time outside the reaction file, groundwater
  reaction laws (`[REACTION_SUBSURFACE]`) for each zone. Edits apply at once with undo. What the old
  window held is now in **Groundwater Model Settings**, **Groundwater Tables** and **Groundwater
  State**. The Reaction System editor's **Expressions** tab has a switch for **Pipes and 2D
  surface**, **Tanks** and **Groundwater**, and edits the groundwater laws in a table as well.
  Reaction text now follows a change between the light and dark themes while it is open.
- **Dispersion on the 2D surface is set in Simulation Options (2026-12-19).** The 2D Surface
  Routing page gains a **Transport** tab with the **Transport on the mesh** boxes, moved from
  Processes, and a new **Dispersion coefficient (m²/s)** (`[2D_OPTIONS] DISPERSION`, 0 is off).
  Before, it could be set only in the `.inp` or through the engine API. The conduit dispersion
  settings on the Quality page are unchanged.
- **A hierarchical terrain refinement method for the 2D mesher (2026-12-19).** Mesh
  generation's **Terrain refinement method** gains **Hierarchical (refinable)**: the mesher builds
  the base mesh at the target cell size, then splits the cells whose terrain error exceeds the
  elevation tolerance level by level, up to the **Largest refinement level** (1 to 4), through the
  engine's own refinement forest (2:1 balance, green closure); every new midpoint takes the
  composite terrain elevation, and the Averaged DEM reference is averaged at the finest cell size
  by default. The mesh is written with its refinement tree (`[2D_REFINEMENT]`, MeshKit 0.3.3) so
  the engine can coarsen it later; a base mesh with quads is refused and automatic quads are off
  for the run. The summary names the cells the level cap left above the tolerance.
- **Changing the flow units now offers to convert the model's values (2026-12-16).** The
  status-bar Flow units choice used to change the option only, so a CMS model switched to CFS kept
  a 0.6 "ft" pipe, a 2 "ac" subcatchment and a 10 "in/hr" rain series while its inverts and lengths
  were restated. The change now asks first: **Convert values** restates every number in the new
  units through the engine (the model stays physically the same; control-rule thresholds follow
  their attribute, shown under Details), **Keep values** keeps the numbers for a model whose
  values were already in the new units, and **Cancel** (the default) changes nothing. Items that
  cannot be converted safely (expressions, external files, time series used by different kinds of
  inputs, empirical coefficients without a proven rule) are left unchanged and listed in a report
  written beside the model. A 2D mesh stored in feet keeps the project in US units. Open dialogs
  close and the undo history is cleared by the change. A model with nothing to convert switches
  without asking. A change is refused while the project's simulation runs. Results from an earlier
  run keep that run's units; the Layers panel marks them with a warning icon whose tooltip says the
  flow units changed after the run, until a new run rewrites them (2026-12-17).
- **The link offset switch asks before it switches (2026-12-16).** Depth ↔ Elevation now prompts
  first with **Convert offsets** (pipes stay where they are), **Keep values** (the numbers stay and
  are read the other way, so pipes move) and **Cancel** (the default); the prompt names the links
  whose offsets Keep would set to 0 because they fall below their node invert. Previously the mode
  switched first and Esc rewrote every offset.
- **In Elevation offset mode a pipe stays where it is when its node changes (2026-12-16).** Editing
  a node's invert (Attribute Table, bulk edit, Properties panel, node type conversion) or attaching
  a link end to another node keeps every attached conduit, orifice, weir and outlet at its
  elevation, as EPA SWMM does; before, the pipe moved with the node. Reversing an orifice, weir or
  outlet keeps its crest at its elevation too (2026-12-17); before, the crest kept its height above
  the from-node, so it moved to the other node's invert. An end the new invert rises above is set
  to 0, as SWMM does at run time, and the status bar names those links. Undo puts the invert and
  the offsets back. Depth mode is unchanged.
- **Map labels, theming and annotations on a link offset follow the offset mode (2026-12-17).** A
  label, a graduated or categorized style or a text annotation on Inlet or Outlet Offset uses the
  elevation in Elevation mode, as the Attribute Table and the Properties panel do; before, it
  always used the depth above the node. Changing the mode updates the labels, classifies a style
  on an offset again and recolors the map (a Keep values change used to leave the old colors).
  Importing conduits with offsets taken from terrain now gives the same pipe position in both
  modes; in Elevation mode those offsets used to come out as 0.
- **Unit labels follow the model's units (2026-12-16).** Result plots, the plot pickers and the
  map's Plot Time Series menus name a flow in the run's flow units (GPM, MGD, LPS, MLD; before,
  every flow read ft³/s or m³/s), and the map menus no longer label every run in US units. The
  style and label field lists name lengths and areas in the project's units (they always read m
  and ha). The Snow Packs editor shows one unit per field (in/hr/°F or mm/hr/°C, not "in or mm",
  "deg F or C"). The Attribute Table reloads its values, not only its headers, when the units
  change. The Time Series Editor names a series' unit in its column header and on the chart's
  value axis, taken from what uses the series (mm/hr for a rain gage's intensity, the flow units
  for an inflow, ft or m for an outfall stage; 2026-12-17). A series nothing uses, or one that
  inputs of different kinds share, shows no unit or "mixed".
- **The 2D mesh legend names a mesh length in the mesh's own units (2026-12-19).** A cell, edge or
  vertex row colored by bed elevation or another length took the project's unit, so in a US
  project with a mesh declared in meters (as a CMS model converted to CFS leaves it) the legend
  read [ft] over values in meters. It now reads [m], as the mesh attribute table does. The user
  manual describes the flow-units and offset prompts, the EPA SWMM elevation behavior and the 2D
  rule (The Interface, Map Editing, Hydrology, Simulation Options, 2D Meshes, appendix A7 and the
  tutorials).
- The mesh groundwater ET choice (`GW_ET`) is described as what it now is in the engine (2026-11-29): whether soil ET is taken at the top of the unsaturated column. Capillary rise is part of the recharge law under every choice, so the `CAPILLARY_RISE` item reads "accepted; the same as None" in the simulation options, the mesh groundwater dialog and the groundwater assignment dialog.
### Added

- **The 2D mesh in the 3D view is drawn as geometry.** On a terrain the mesh's cells, edges, fields
  and selection are real triangles on the ground instead of a tiled image draped over it, so cell
  edges stay sharp at every zoom, a terrain refinement only moves them, and a change of selection
  touches only the selection buffer. Where the terrain is finer than the mesh, the cells are painted
  onto the ground under each pixel (a decal): bumps between a cell's corners never cut it, and what
  lies on the cells stays over the terrain's detail.
- **Selecting in the 3D view picks the mesh surface under the cursor** (a mesh-only pick), with the
  selected vertices and edges shown in 3D as in 2D.
- **The 1D results layer is a selection target of its own.** With the model layer hidden, the select
  tools' click and rubber band, the 3D click, Identify and the Attribute Table work on the results
  layer: Identify lists the displayed step's values, and the Attribute Table gains a column with the
  displayed step's value (NULL where the run has none).
- **Particle Tracking for 2D results** (Analysis > Particle Tracking; a dock panel beside Layer
  Styling, one per project). It releases mass-carrying particles into saved 2D results and walks
  them between the saved frames by advection plus random-walk dispersion, on the cells' edge fluxes
  (`Mesh2_edge_flux`, which the file must hold) so that no mass crosses a wall. Release geometry:
  points picked per click on the 2D map or in the 3D view, a drawn line or polygon, the cells
  selected on the 2D results layer, or an existing feature layer's features. Each geometry row has
  a check box: while it is on, the geometry stays drawn on the map and in the 3D view, whatever
  tool holds the map, and is released from; off, it is kept but idle, until removed. Released as a
  pulse over a duration or at a constant mass rate. Dispersion: constant coefficients, Elder (from
  the depth and Manning's n), the saved eddy viscosity, or Fischer (0.011 U²W²/(h u*) for a given
  channel width, with Fischer's transverse factor). Mass decays at a first-order rate, while
  stranded too by choice; arrival targets count the particles and the mass that reach them. The
  tool is disabled while a simulation runs and reads only the saved results.
- **A particle trace is its own layer in the 2D Results group**, backed by a sidecar
  `<results stem>.ptrace-<n>.h5` beside the results and saved with the project; several coexist.
  Its rows are Particles, Release geometry (removable on its own, with Undo) and Concentration, the
  mass per cell, filled on the map and on the 3D water. Each row has its own Symbology tab with a
  graduated or categorized color by attribute, marker, line and size-by-value styling, a legend and
  save/load. In the 3D view the particles stand on the water surface or on the terrain, with a
  height offset, both saved with the project; the release geometry draws there too.
- **Particle Trace Report** on a trace's row in the layer tree: tables of the mass balance at each
  output frame, what each release source placed, and the arrivals at each target (count, share,
  mass on arrival, travel time from each particle's release).
- **The 3D view colors the pipes and nodes with the flow balance and travel time rows.** Each
  shown row, bottom first, colors the links and nodes it reaches as 2D paints them: a link in the
  row's color at its one width, solid; a node in its color and diameter, round; over a results
  row's feature only when the trace row lies above it in the layer order. The row's and its parts'
  opacity apply.
- **Save As can copy the mesh.** When a project's 2D mesh is a separate file (such as a `.2dm`)
  and you save as an `.inp`, a *Save As Options* box offers to copy the mesh next to the new
  project as `<new name>.<extension>`. The new project then points to the copy and saves mesh
  edits there, leaving the original project's mesh untouched; without the copy it points to the
  original file, as before. The box remembers the choice, except when the mesh has unsaved
  edits: then it starts checked and says that unchecking writes the edits into the original mesh.
- **Pipe fullness in the 3D view.** The results layer's symbology gains a *Pipe fullness (3D)*
  row: wherever the network stands at its inverts, each conduit's tube shows how full it is at
  the displayed time step (the water level by the Profile Plot's rules, seen through the pipe
  wall), and a dashed hydraulic grade line runs above the crown where the head is over it. The
  row sets the water color, the wall opacity and a fill style: solid, or one of Qt's thirteen
  hatch patterns drawn in a hatch color over the water. The grade line has its own stroke: a
  line style (Qt's dash patterns, drawn as the 2D map draws them, or a custom pattern), color,
  width, dash scale and caps.
- **Subcatchment extrusion in the 3D view.** The model layer's Subcatchments symbology gains an
  *Extrusion (3D)* group that raises each subcatchment to a height encoding a value: one of its
  attributes, or the shown results layer's subcatchment variable at the current time step,
  scaled linearly, by square root or logarithmically between a minimum and a maximum height,
  over the data's range or a fixed value range.
- **Custom dash patterns and line caps for results links.** Under the Graduated and Categorized
  renderers, a results layer's link rows (Conduits and the others) gain *Caps* (flat, square or
  round; round by default, as links have always been drawn) and a *Custom* line style whose
  *Dash pattern* lists dash and gap lengths in line widths, such as `4 2 1 2` (one to four
  pairs; a list that cannot be drawn is refused). The 2D map and the 3D view draw them alike.
- **A checkbox for the engine's `FV_LTS_CROWN_TIER` option.** Simulation Options → Routing &
  Hydraulics → Finite Volume → *Finite volume stepping* gains *Keep newly surcharged pipe cells
  on the finest tier*, checked by default (the engine's YES). It is enabled only under FV routing
  with local time stepping on, and only when the installed engine reports the key; an older
  engine leaves it disabled and unwritten. The manual's simulation options chapter lists the row.
- **Editors for the engine's `RUNOFF_ODE_SOLVER`, `LAZY_SOURCE_LANDING` and `INFIL_MEMORY`
  options.** Simulation Options → Models gains the runoff ODE solver (LEGACY, the legacy
  Cash-Karp step, or EXACT, the ponded-depth equation's exact solution), and the 2D page the
  lazy source landing (STEP or REBUILD, in the marcher group) and the infiltration memory
  (APPLIED or OFFER, beside the infiltration destination). Each editor is enabled only when the
  installed engine reports the key and is written only then, so an older engine's model files
  are untouched; the manual's simulation options chapter documents the three rows.
- **Restart from a saved state.** Simulation Options → Files gains a *Restart from a saved state*
  group for the engine's `[RESTART]` section: choose a GeoPackage or HDF5 file, a run and a saved
  state from the file's list, and whether it gives initial conditions or continues the original
  run; and record this run's states into a GeoPackage or HDF5 file at the end, at dates or at an
  interval. A restart source is protected from being overwritten by a run. The file is read in
  the background. A run that continues a saved state with binary results keeps the previous
  `.out` beside the new one, as native implicit runs do.
- **Cross-section geometry option** (GUI issue #15). Simulation Options → Routing & Hydraulics →
  Routing gains *Cross-section geometry* for the engine's `XSECT_GEOMETRY`: *Legacy tables*, EPA
  SWMM's lookup tables, or *Exact circles (experimental)*, which compiles circular and force-main
  sections as a true circle. The choice is saved with the model, so a run uses it, and
  Preferences → Simulation Defaults sets it for new projects. The editor is disabled on an engine
  without the option.

### Fixed

- **A model with no `[MAP]` section opens in local coordinates.** A model file that names no
  coordinate system and has no `[MAP]` section (one that holds only a 2D mesh, for example) was
  taken for latitude and longitude: the mesh was drawn in the wrong place and the log filled with
  projection errors. It now opens as Local (m) or Local (ft), from its flow units. When the model
  has no node coordinates the map zooms to the 2D mesh once it loads, and a project file saved
  while the fault was present no longer restores the wrong coordinate system or view.
- **Select by Location no longer crashes on Intel and AMD computers** when the targets are nodes
  spread over more than about 2 km (2,100 map units).
- **Zooming a profile on Linux keeps the profile in view.** GCC 15.2, which builds the Linux
  package, produced wrong arithmetic for it; SWMMVis is now built without fused multiply-adds.
- **The 3D view's surcharge cones follow the profile plot.** A cone stands on a node only while
  its head is at or over its rim plus its surcharge depth (the profile plot's flooding glyph), for
  any node but an outfall and under any routing. They followed the engine's surcharge statistic,
  the head over the highest pipe crown, which in a surcharged sewer marked most nodes. The style's
  rule reads "Surcharged (head at or over the rim)".

- **Zooming to an object in the 3D view moves in to it.** Zoom To Selection, Zoom to Object and the
  zooms of the object browser, the attribute table and the statistics dashboard often only centered
  the object, and in a tilted view on high ground could leave it out of sight or put the camera
  under the ground. The object now fills the view with a small margin, and a node shows about 10 m
  of ground around it. On the 2D map these zooms keep their margins.
- **Zooming to a node or link from the 1D profile works in the 3D view.** A double-click, or *Zoom
  to on map* in the right-click menu, moved only the 2D map under the 3D view, and did nothing for
  a node in either. It now zooms whichever view is shown; the 2D map uses its usual margins.
- **An imagery layer above the 2D mesh in the Layers panel paints over the mesh in 3D.** A basemap,
  WMTS/WMS, raster (a DEM's symbology included) or drawn GIS layer placed above the mesh used to be
  drawn under the mesh's cells whatever the tree said; it now covers them at its layer opacity, and
  one below the mesh shows under them, as on the map.
- **Model symbol edits show in the 3D view at once.** Changing a model kind's symbol (its fill
  and outline colors, size, shape or flow arrows) redraws the 3D view's network and labels
  immediately; the 3D view used to keep the old symbols until the next geometry or renderer
  change. Only a subcatchment symbol edit repaints the subcatchments draped on the terrain, so
  editing a node or link leaves the drape as it is. Extensions hear each symbol edit as a style
  change.
- **Save As keeps the copy's 2D results apart from the original's.** A 2D results file left at
  its default name, `<project name>.2d.h5` beside the project, is renamed after the new project,
  so running the copy no longer overwrites the original project's results. A results file you
  named yourself keeps its name, and the save warns when both projects would write it. It also
  warns for each other output both projects would write (`[FILES] SAVE` files and `[RESTART]`
  record files).
- **An edited inline mesh with infiltration saves as a GeoPackage.** The save failed with "mesh
  file has 0 vertices".
- **Saving as a GeoPackage (`.gpkg`) or HDF5 (`.h5`) file keeps the whole project.**
  - The save is prepared and checked like an `.inp` save, then written to the file. It keeps
    generated and imported meshes, mesh and infiltration edits, and `[PLUGINS]` rows; a generated
    mesh no longer has to be saved as an `.inp` first.
  - The file carries a copy of every input file the model reads (rain, time series, climate,
    hot start, initial quality and others), so it still opens and runs after it is moved. Files
    the model writes stay named relative to it.
  - The project settings are written to `<file name>.oswp` (for example `flood.gpkg.oswp`), so
    the file no longer takes the settings of an `.inp` with the same name.
  - Reopening the file brings back its 2D mesh layer. Runs protect its input and output files,
    and Save As warns when both projects would write the same output.
  - Save As refuses the project's feature store, or a file an open layer reads, as the
    destination.
  - The Bellinge example saves as a GeoPackage again: its two rain gages share one rain file,
    and the save failed on the rain table's key (engine fix).
  - Save As `.inp` from an opened `.gpkg` or `.h5` writes the input files the container carries
    beside the `.inp`, under their own names, and the `.inp` reads those copies. Before, it named
    the container's copies, so it stopped working once the container was moved. A different file
    that already has the name is kept: the copy gets the `.inp`'s name as a prefix, and the save
    warns. An identical file is reused (engine fix).
- **Culvert codes 12 and 22 read as HDS-5 gives them:** code 12 is "45 deg flare; 0.043D top
  edge bevel" (it read 0.43D) and code 22 "18.4 deg (3:1) wingwall flare" (it read 8.4 deg), in
  the application and in the manual's culvert code table. The codes themselves are unchanged.
- **HDF5 models open and run, and GeoPackage projects run.** The model layer and the simulation
  runner now name the engine plugin for `.h5`, `.hdf5` and `.gpkg` files; the runner opened every
  project with the text reader.
- **A GeoPackage project with scheduled hot-start saves saves again** (engine fix: the save failed
  with a foreign-key error at commit).
- **Self-sizing dialog columns keep their sizing after a reopen.** A dialog's saved layout was
  restored before the dialog was laid out, and the restore made every column fixed-width, so
  columns that stretch or fit their text froze at their unlaid width (Preferences → Keyboard
  showed a narrow Command column). Those columns now keep their sizing, which also repairs
  widths already saved that way; the other columns stay resizable and remembered.
- **Chart Properties' Legend → Position row is a list of positions again** instead of a plain
  value.
- **Buttons open in a Properties or Attribute Table cell fit their row.** The "summary — Edit…"
  buttons (Cross Section, Inlets, External Inflows, Land Uses, User Flags and the others) and the
  Properties grid's reset button were cut off at the bottom since the refreshed interface made
  buttons 28 px tall; in a row they now take the row's height.
- **The cross-section editor's shape tiles draw open channels correctly.** RECT_OPEN,
  TRAPEZOIDAL and IRREGULAR tiles now show their bottom line (only the top is open), and long
  names such as RECT_TRIANGULAR and MOD_BASKETHANDLE are no longer cut short.
- **The cross-section editor opens at a usable size** (three columns of shape tiles, the
  dimensions and the preview side by side) instead of a small scrolling window; a size you
  give it is still remembered. The conduit's shape tile stays in view when the editor opens at
  a remembered size or is resized.
- **Eleven more dialogs remember their size and layout between openings**, among them Model
  Check, Checkpoints, Hot Start Inspector, Channel Burn, Groundwater Assignment, Surface
  Ownership and the time series layer browser.

### Changed

- **Tooltips share one layout.** Every tooltip wraps at a readable width instead of running across
  the screen on one line, with the name in bold above its description, spaced paragraphs and lists,
  and the theme's rounded corners. Line breaks that had been typed into about forty texts are gone.
  The map's hover tip shows an object's type in the tooltip's own text color, which is easier to
  read.
- **The 3D ground's opacity sets how much it hides what lies under it.** The terrain, mesh bed or
  flat plane draws solid against the sky; the Ground opacity slider (View > 3D Display, and the
  Terrain tab's Terrain Display group, one value) sets how strongly the network below the ground
  shows through: at 100 % it is hidden, at 0 % it draws whole over the ground. The default is 40 %,
  which keeps the former look. A project saved with the former opacity of 100 % opens with the
  network hidden under the ground until the slider is lowered. The 2D mesh and 2D results layers'
  opacity in the Layers panel now scales their colors in the 3D view as it does on the map.
- **Flow balance and travel time runs report in the status bar.** A run no longer raises a
  window-modal progress box: it shows as a "Flow balance / travel time" entry in the status bar's
  progress area with a Cancel analysis button beside it, and the message log records the run. A
  failure keeps its warning box and adds an Error row; starting a run while one is going posts a
  busy notice instead.
- **Mesh picking is grid-backed.** Vertex and edge picks walk the paint grids (about 7x faster for
  vertices and 280x for edges on a 115,000-cell mesh) and still work, through a full scan, while a
  progressive load has no grids; an interior edge returns the clicked cell's half; box and lasso
  selection use true overlap of the cells and edges (a box touching a corner selects the cell); the
  pick tolerance follows Preferences and the pixel footprint of the canvas.
- **Mesh cells are numbered along a Hilbert curve.** The build fetches MeshKit `v0.3.2` (from
  `v0.3.0`), whose native, Python and WebAssembly meshers deliver cells in Hilbert order by default
  (`JobOptions::hilbertOrder`) and compute quad centroids by signed areas, so cells that neighbor
  each other on the map sit close together in the mesh files SWMMVis writes and the engine reads.
  MeshKit `v0.3.1` is skipped: it was tagged without its version bump and has no wheels.
- **The 3D view's water ripples run at 60 frames per second** (they ran at 30), so their motion
  no longer steps.
- **The water in the 3D view looks like water, near and far.** By day, in a tilted view, it mirrors
  a blue sky with white clouds that its ripples break up, over a darker body, and the sun glitters
  on it. The waves wander and break instead of crossing in a regular weave, and far off, where a
  ripple is smaller than a pixel, the water takes more of the sky and shows the streaks the wind
  draws. Seen from straight above it keeps its colors. Only the sky and clouds are mirrored, not
  banks or buildings.
- **Document tabs show what they hold.** Each tab in the document area has an icon: the Welcome
  page, a model, or an extension's document, which shows the icon its view sets (a plain page when
  it sets none).
- **Model tabs have no close button.** A model is closed with the new **File → Close**
  (`Ctrl+W`; the platform's Close key), which closes the current tab, or with **Close** in the
  tab's right-click menu; both run the save prompt. The Welcome tab and extension documents keep
  their close buttons. The Close key no longer belongs to each tab as well, which made it
  ambiguous, so it did nothing, whenever two tabs were open.
- **A refreshed interface.** New light and dark color schemes with a blue accent, applied by an
  application style sheet: a raised current ribbon tab, dock tabs above their panels, flat
  document tabs, soft row selection and a dark status bar in both schemes (captions Engine,
  Flow units, Offsets, Coordinates and Scale; the CRS chip without a caption). The ribbon has
  two-row stacks and every button keeps its label; a group that does not fit folds into one
  labeled button (Compact mode is gone; on Home, Import folds first, then Window; Run and
  Selection never fold). Data Objects, Processes and Setup move from Model to a new **Data**
  tab. The Analysis tab's profile button and menu entry read **1D Profile** and **Plot 1D
  Profile**, and the results pickers **1D results** and **2D results**. The command icons are
  redrawn in two tones on one grid. The Welcome page is rebuilt as cards: New Project and Open,
  recent files with their folder and date, the Learn links, which now include **Report an
  Engine Issue**, **Report a GUI Issue** and **Email Support** (support@hydrocouple.org), and
  the examples by category. Preferences → Appearance shows the three theme modes as preview
  cards, with the High contrast and Reduce motion help under their pickers. Shortcuts, action
  ids, settings and data colors are unchanged; the manual's interface and preferences chapters
  are updated, and most of its figures show the new interface.

- **The 1D groundwater editors use tabs.** The Aquifer editor shows its inputs on **Soil**,
  **Conductivity**, **Evaporation** and **Elevations & Losses** tabs, and the Groundwater
  Exchange editor its fields on **Connection**, **Lateral flow** and **Custom expressions** tabs,
  instead of every option on one page. The aquifer name, warnings and illustration stay visible
  from every tab.

- **Plot number formats: a format list, a decimals spin box and a custom format list.** Chart
  Properties, the 1D and 2D profile Display Options, the transect chart, series point labels and
  Preferences → Plots show three rows per axis instead of one list of fixed presets: **Number
  format** (General (%g), Decimals, Significant figures, Scientific, Engineering, Thousands
  separators or Custom), **Decimals** (0–10) and **Custom format** (an editable list of printf
  formats, used by Custom). New charts default to **General (%g)**. Saved 2D profile sections and
  series styles keep how they rendered: an old preset loads as its format, and a custom format
  string that used to win over the format loads as Custom. Preferences now also keeps the
  Scientific, Engineering and Thousands defaults, which it used to drop on save.

- **The Snow Packs editor uses tabs.** Its inputs move off one long page onto **Snowmelt**,
  **Removal** and **UEB site** tabs. Snowmelt is a grid with one row per value and a column per
  surface (**Plowable**, **Impervious**, **Pervious**), so the three surfaces compare side by
  side; the name and model stay above the tabs.

- **A culvert code chooser replaces the culvert code list.** A conduit's **Culvert Code** cell,
  in Properties and in the Attribute Table, shows its code with an **Edit…** button that opens a
  chooser instead of a list of 58 labels. Every FHWA HDS-5 inlet is drawn as a tile under its
  family heading; the codes whose HDS-5 chart is for a barrel like the conduit's are drawn
  normally and the rest dimmed, though still selectable. Beside the tiles the chosen code is
  described (its inlet, HDS-5 chart and scale, and the barrel the chart is for) and drawn in
  front, plan and section views, on the conduit's own cross-section with its rise and span when
  the code suits it. **OK** writes the code and **Cancel** leaves it. The Attribute Table's
  **Apply "Culvert Code" value to N selected rows…** opens the same chooser. With several
  conduits selected in Properties, one choice writes them all in one undoable step, and when
  their codes differ the chooser opens with no code chosen. The manual's hydraulics, Object
  Browser, Attribute Table and reference table chapters describe it, with a new figure.

- **General axis labels show just enough digits.** An axis in General keeps `%g` when every
  tick is a round number; otherwise it shows the fewest decimals that tell neighboring ticks
  apart (a rainfall axis to 4.905988 reads 0.00, 1.23, 2.45, … rather than 0, 1.2265, 2.45299, …),
  and it follows range and tick-count changes. Axis ranges are unchanged; point labels, tables
  and the other formats are unaffected.

- **The Bellinge 2D example derives its exchange areas.** `examples/bellinge_2d` now sets
  `[2D_OPTIONS] COUPLING_AREA AUTO`, so each junction's orifice area comes from its largest
  connected conduit instead of the mesh's 1 m² and 2 m² placeholder rows, which drained and
  spilled in turn at junctions held at the rim. Simulation Options → 2D Surface Routing →
  Coupling's **Head equalization** default now reads **Default (on)**: the engine now caps every
  junction exchange by default, not only the weir / orifice law.
- **Both compute backends are chosen on System / Performance.** Simulation Options → System /
  Performance has a **Compute backends** group with one choice for the 1D finite volume network
  and one for the 2D surface, saved with the model as before (`FV_BACKEND` and `[2D_OPTIONS]
  BACKEND`); the 2D choice is enabled only while the 2D module is on, like the 2D page. The 2D
  page's Performance tab, which held only its backend, is gone, and the Finite
  Volume tab's remaining group is **Finite volume stepping**. A backend this machine cannot use is
  marked **(not installed)** with the engine's reason as its tooltip and stays selectable. With a
  device backend chosen for the 1D solver, a note says what it changes (global time stepping,
  structure flows held over each routing step) or why the CPU solver will run instead, and the
  controls it overrides are shown disabled with their saved values kept. The 1D choice no longer
  offers Auto, and **Min parallel cells** is removed: neither did anything. A model saved with
  `AUTO` shows CPU and keeps `AUTO` until edited.

- **The groundwater base interval is Automatic by default.** In 2D Groundwater → Options, the
  independent clock's **Base interval** has an **Automatic** box, checked for new and existing
  models that never set it. The engine then uses 1 s, and 0.125 s for the cells that exchange
  with 1D nodes. Clear the box to type one interval for every cell; only a typed interval is
  saved.
  Needs an engine with `GW_BASE_STEP AUTO`; with an older engine the box is hidden.
- **Large 2D result frames take less of the GUI thread.** On meshes over 250,000 cells, a new
  frame's corner depths are no longer copied into every display triangle; the map, flow streaks
  and point queries read the frame's compact copy instead. On a 6-million-cell mesh, publishing a
  frame fell from about 8 ms to under a millisecond, and the GUI thread's work per frame from
  23–28 ms to 16–20 ms.

- **MeshKit is built from its own repository.** The in-tree copy, `libraries/meshkit`, is
  removed. The build fetches MeshKit `v0.2.0` from
  [HydroCouple/Meshkit](https://github.com/HydroCouple/Meshkit), or uses `MESHKIT_SOURCE_DIR`
  or a sibling `../MeshKit` checkout when one is present. Release builds accept only the
  pinned tag (`MESHKIT_REQUIRE_PINNED=ON`). MeshKit's own CI replaces the `meshkit-native.yml`
  workflow, and the mesh chapter of the manual links MeshKit's native API and Python
  documentation at that tag.
- **Full shallow water is the default 2D momentum equation.** The 2D options page marks
  **Full shallow-water** as the default and selects it for a model without
  `MOMENTUM_EQUATION`, matching the engine. Tutorials 3, 4 and 6 now set local inertial explicitly, because
  their quoted volumes and screenshots come from local-inertial runs. Requires the
  matching engine update.
- **2D mesh files open faster.** The mesh reader makes one pass over the file's bytes
  instead of decoding it to text and splitting it twice. A 10 M-cell mesh opens 3.9×
  faster with a 23 % lower peak, and every value reads as before.
- **Component runs no longer open the whole 2D mesh first.** Before a component run, the
  launcher reads only the model's start and end times; it used to parse the whole mesh
  (about 3.5 s and 3 GB at 10 M cells). A broken mesh is now reported by the component
  run itself. Requires the matching engine update.
- In the mesh generation dialog, the source-specific geometry limits moved from
  **Quality → Boundaries** to their own page, **Source limits**, so every Quality page
  fits without scrolling. While the default geometry policy is **Use existing trimming
  settings**, the page says why its limits are unavailable and links to that policy.
- The finite-volume **Slot celerity** shows two decimals, so an SI model reads the
  engine's default of 100 ft/s as 30.48 m/s rather than 30.5. Requires the matching
  engine update.
- Coupled FREE outfalls discharge to the 2D surface without surface backwater or
  return flow. Tailwater Relaxation is inactive for FREE and retains its stored
  value; discharge spreading remains active. Other boundary types keep their
  existing surface-tailwater interaction. Requires the matching engine update.

### Added

- **Frozen Ground editor.** **Model → Climate → Frozen Ground…** edits the
  engine's `[FROZEN_GROUND]` rows by subcatchment and `[2D_FROZEN_GROUND]` rows
  by mesh tag (a ground layer that freezes and thaws and limits infiltration).
  Edits are a draft until Apply; both pages are validated, written together and
  put back if a write fails. The subcatchment Properties panel shows a
  read-only **Frozen Ground** row with ground temperature, frozen share and
  infiltration factor. Requires the matching engine update.
- **Frozen ground in the grid, and in results.** The ten values of a
  subcatchment's own `[FROZEN_GROUND]` row are editable as **Frozen Ground: …**
  rows in the Properties panel and as Attribute Table columns, with undo and
  multi-selection; a blank value means the `*` row applies, the first value
  entered creates the row, and clearing one removes it. **Frozen ground
  fraction** and **Frozen ground temperature** are new subcatchment result
  series, and the matching per-cell fields of the 2D results file can be mapped.
  Requires the matching engine update.

- **Initial water surface elevation for 2D cells.** A cell's starting water can be
  given as an **Initial HGL** instead of an initial depth: in the mesh generation
  dialog (**Initial condition**, mesh-wide and per region), the mesh attribute
  table, the properties panel and cell styling. It is stored in the new
  `[2D_INITIAL_HGL]` section. The engine converts the elevation to a depth and a
  cell whose bed is above it starts dry. Requires the matching engine update.
- **Hot-start save format.** The scheduled hot-start saves table has a **Format**
  column (Auto / Legacy / Native) backed by the engine's `[FILES] SAVE HOTSTART …
  LEGACY|NATIVE` keyword. Native keeps water age, reaction species, the aquifer,
  storage-node LIDs and snow across a restart; rows read from existing files stay
  Auto. New rows start as Native when the engine reports state only the native
  file keeps (`swmm_hotstart_legacy_omits`) or the model has a 2D mesh — so 1D
  models with reaction species or water age now start Native too.
- **Land-use buildup and washoff tables list reaction species.** Bulk species of the
  reactions component appear after the pollutants and are edited through the same
  engine rows; wall species, which cannot build up, are not listed.

- **Burn Channels…** is a separate operation on an existing generated or imported
  mesh. Local cavities and regularized channel quads replace the old burn stage
  in Generate Mesh. The tool preserves mesh attributes and boundary conditions,
  reports quality and fallback warnings, supports atomic mesh/network Undo/Redo,
  and optionally stages a burned DEM and report for project Save.

- **Feature layers by role, with dropdowns for coded fields**
  (`workplans/FEATURE_LAYER_ROLES_AND_FIELDS_PLAN_2026-09-30.md`, Part A). One role registry
  (`feature::featureRoleSpecs()`) now defines, per role, the geometries, the fields, their types,
  defaults, units, descriptions and value lists, and the fields an older layer may still carry. The
  New Feature Layer dialog starts from the role: it offers the role's geometries, lists its fields
  with checkboxes and editable defaults (required fields cannot be unticked), keeps custom fields
  across a role change, and adds a custom-field editor for Text / Integer / Real / Yes-No / Choice
  columns. Fixed value lists (`cells`, `hsg`, `bc_type`) are edited with a dropdown in the Features
  dock grid and in the Attribute Table; time series and curves list the project's own; tags and
  land uses suggest the values already in the column; lengths show the project unit; a value
  outside the list stays visible, in the warning color, and is never dropped; boundary-condition
  parameters the row's type does not read are grayed. Defaults, descriptions and value lists are
  stored in the GeoPackage (defaults with any GDAL; descriptions and value lists with GDAL 3.8 or
  later), where any GDAL-based reader sees them. An "Update fields to role…" action in the Features dock
  previews and applies, as one undo step, the renames, additions and metadata a layer needs to
  match its role; retired columns holding values are only removed when ticked.
- **"Open Attribute Table" on layer-tree rows** (Part B): feature, GIS vector and tabular layers
  open their own table; the SWMM model opens its current object type, an object-type row opens
  that type, and a 1D results layer's object types open with that run's statistics; a 2D mesh
  opens its cells, and its vertices / edges / boundary-condition / fill rows open the matching
  table. Rows without a table show the entry disabled.
- **Export from the layer tree to GIS formats** (Part C). One dialog (GeoPackage by default;
  Shapefile, GeoJSON, FlatGeobuf, KML, CSV, DXF and File Geodatabase where the GDAL build writes
  them) exports SWMM object types (the 11 spatial types, optionally with a run's statistics,
  optionally the selection only), feature and GIS vector layers, the 2D mesh as cells / edges /
  vertices with their parameters and boundary conditions, and rasters to GeoTIFF; it can
  reproject, and can add exported vector layers to the map. Choice columns carry INP tokens and, in a
  GeoPackage, their value lists; Shapefile exports write a `_fields.csv` with each short name's
  full name, label and unit. Exports run off the GUI thread with progress and Cancel, and a cancel
  or failure leaves no files behind. An export never replaces a file the project has open or the
  project's features GeoPackage, and a folder is never taken for a file. SWMM object exports
  re-import through Import Feature Layer's Auto-match.

- **Terrain break lines: curbs, building walls and banks become mesh edges** (`Model → Generate
  Mesh`, terrain tolerance > 0 with a DTM). The terrain pass now also traces the lines along which
  the DEM bends by more than the terrain tolerance — the principal curvature of largest magnitude,
  thinned across the line, grown by hysteresis and chained, each point placed on the sub-pixel
  peak so a step lands on the boundary between its two pixels (`mesh::TerrainBreaklineExtractor`,
  read in the same streamed pass as the terrain size field). The generator lays a constrained edge
  along each line where it keeps clear of every other constraint: lines are cut back from the
  domain and hole rings, conduits and breaklines, structured patches, node vertices and each
  other (longest first), simplified within a quarter of the minimum cell size (or ¾ pixel), split
  where they fold back, and dropped when shorter than four minimum cells. They are alignment
  only: they do not refine the size field, never bound holes or region tags, and are not boundary
  edges for BC editing. One tolerance keeps one meaning — how far the ground may depart from a
  plane before the mesh has to follow it — and it should sit above the DEM noise (3–4 σ). A window
  over 512 M pixels skips the tracing with a logged warning.
- **Cell shape "Quads on open ground, triangles at terrain features"** — the new default (dialog and
  2D Defaults preference `MeshCellShape`, migrated from `MeshTrianglesOnly`). Quadtree cells where
  the terrain asks for cells finer than twice the minimum cell size are split into triangles,
  fringe cells touching a terrain break line are left as triangles, and open ground stays quads.
  Without a DTM or terrain tolerance it meshes exactly like "Quads where possible".

- **Channel burn-in — open-channel bathymetry enforced in the DEM before meshing**
  (`Model → Generate Mesh → Channel Burn-in`). A DTM rarely resolves a channel: an aerial
  survey sees the water surface rather than the bed, and a 1 m raster cannot hold a 3 m ditch
  at all, so a mesh built straight from the terrain routes the flood plain and misses the
  channel that carries the flow. The model already knows that channel's shape — it is the
  conduit's cross-section — so the burn reconstructs each selected conduit's bed from it and
  writes it into a **copy** of the DTM. The source raster is never modified. Within a
  user-set forced half-width the section REPLACES the terrain, even where that raises it;
  beyond it the section may only ever LOWER the terrain, which is what stops a cross-section
  extended upward or into the flood plain (a common 1D stability device, not terrain) from
  inventing a levee. IRREGULAR sections are rebuilt from the raw `[TRANSECTS]` pairs so a
  natural channel keeps its asymmetry, and elevations are taken as a shape re-anchored on the
  interpolated invert rather than as an absolute survey datum, which keeps the burn consistent
  with the 1D hydraulics by construction. Burning BEFORE the mesh run is what makes the rest
  work: terrain-adaptive thinning keeps points where the surface bends, so a burned channel
  densifies its own banks, and the corridor can be meshed as streamwise quads carrying the
  transect's left-overbank / channel / right-overbank Manning's *n* per cell. Burned conduits
  optionally leave the 1D network — their conveyance now lives in the mesh, so keeping them
  would route it twice — and their boundary nodes become ungated coupled outfalls at the
  channel bottom, all in a single undo step. Each run writes `terrain/<dem>_burned_<hash>.tif`
  plus a per-conduit report CSV naming both vertical units, so the result can be differenced
  against the original and every skipped conduit says why.
- **Three new manual appendices, each pinned to the source it documents** —
  *A7 Reference Tables* (units, Green-Ampt soil characteristics, NRCS soil groups, SCS curve
  numbers, depression storage, Manning's *n* for overland flow / closed conduits / open channels,
  urban-runoff water quality, all 57 FHWA HDS-5 culvert codes, entrance-loss coefficients, and the
  23 elliptical and 102 arch standard pipe sizes); *A8 Error and Warning Codes*, generated from the
  engine's `src/engine/core/ErrorCodes.hpp` and covering all 171 codes — 128 engine errors,
  21 engine warnings and the 15 + 7 API codes that the status panel prints in brackets and that no
  legacy appendix ever listed; and *A9 Object Property Index*, a router from each object kind to the
  chapter that documents its properties and the `.inp` sections it writes.
- **`scripts/manual_docs_audit.py`** with three checks that can each fail CI: `crosswalk` (every
  heading of the retired legacy manuals is accounted for, resolved through `git show` so it keeps
  working after the deletion), `property-labels` (all 141 user-visible property labels from the
  node, link, subcatchment and rain-gage adapters appear somewhere in the manual) and
  `culvert-codes` (A7 matches `src/ui/properties/culvertcodes.cpp`), plus `pipe-sizes` against the
  engine's `xsect_tables.hpp`. `scripts/gen_error_catalogue.py --check` gates A8 against the engine.
  The docs workflow now also runs `manual_figures.py audit`, which was never wired into CI.
- **A *Build this model from scratch* variation in the site-drainage tutorial**, the one workflow
  the retired basic tutorial covered that nothing else did — building a 1D network on an empty map.

### Fixed

- **A GeoPackage project keeps its finite volume settings.** Saving a project as a GeoPackage
  kept only the pressure closure of the finite volume options, so the 1D compute backend, the
  order, the limiter, the time stepping choices and the cell length came back as defaults on
  reopening. The engine now saves all of them. Projects saved earlier reopen on the defaults, as
  they did.

- Linux packages pick up the engine's GPU plugin whatever its backend; they took the OpenMP
  plugin only, so a CUDA engine build was packaged without its plugin. Windows and Linux packages
  also carry the CUDA runtime library when the engine install provides one.

- **Windows: the Rainfall Visualization dialog no longer flashes, and it and the time
  series editor no longer open dark for ordinary series.** Their chart series always took
  Qt Charts' OpenGL path, which on Windows makes Qt re-create the window on an OpenGL
  surface. On Windows a series now takes that path only above 50,000 points; other
  platforms are unchanged. Read from the code and covered by a test; not yet confirmed on
  screen.

- **Saving mesh edits no longer fails on meshes with shared edges.** The engine takes
  boundary conditions on exterior edges only, and the mesh sync still sent a boundary write
  to every edge, so Save reported that mesh edits could not be synchronized. The sync now
  writes boundary conditions to exterior edges only, pushes the conveyance of a shared edge
  once (from its lower-numbered cell, which the engine mirrors to the other side), and warns
  if an interior edge carries a boundary condition, which is not saved.

- **The complete 2D tutorial model's rating curve is written as water-surface stage.**
  The engine reads a rating curve's x values as stage, and `DOWN_RC` was written as depth
  above the bed, so the curve drained its boundary cell dry under every momentum
  equation. It keeps its shape and now starts at the edge's mid-bed elevation, 100.75 m.
- **Simulation Options › Files paths survive a Save As to another folder.** Paths
  the page wrote (hot-start saves, rainfall, runoff, RDII, inflows, outflows, the
  USE hot start) went to the engine relative to the input file, with nothing to
  anchor them, so a Save As elsewhere wrote them relative to the old folder. Editing
  any one scheduled hot-start save did this to all of them. The page now hands the
  engine absolute paths, which the input-file writer emits relative to wherever the
  file is saved, and still shows them relative to the project.
- **Style Manager → Apply to layer now restyles the map** (user feedback batch 3, C1). The
  library file was loaded into the layer's rule list in place, which replaced every rule with
  fresh objects that carried none of the layer's hooks; the renderers never reached the painter
  and the next read of the rule list rebuilt it from the untouched live renderers. Model and 1D
  results layers now re-attach and apply whatever lands in the list, and keep that list.
- **Graduated and Categorized panels store the attribute they show** (C3). With no attribute on
  the renderer the combo auto-selected its first row ("flow (m³/s)") while the renderer, and every
  exported `.swmm-style.json`, still carried an empty `classifyAttribute`.
- **Labels no longer print 17-digit numbers** (C4). Numeric fields and numeric `{tokens}` default
  to six significant digits (a slope reads `0.00412346`); Layer Properties → Labels → **Decimals**
  fixes the places (`Auto`, `0`–`10`), is saved with the project, and 1D results labels honor it.
- **Object Browser Move Up / Move Down step past hidden empty categories** (C5) instead of
  swapping with one the tree does not show, which looked like nothing happening.
- **Property-panel spin boxes step by the field** (C7): Length by 1, Manning's n by 0.001,
  offsets by 0.1, with the field's decimals and range, matching the Attribute Table instead of
  one 0.1 step and six decimals for every number.
- **Names with spaces are refused where they are typed** (C10). `Total Nitrogen` was saved as
  `Total` (the `.inp` format is whitespace-delimited), the GUI kept the long name, and every
  lookup between the two failed. Pollutant, land use, aquifer, snow pack, LID control, street,
  inlet, transect, curve, pattern, time series and control-rule names, and network renames,
  now reject whitespace, `;`, `[` and `]` with a message naming the character.
- **New subcatchments and rain gages honor Preferences → Naming** (C12); the two tools
  hard-coded `Sub` and `RG`.
- **GPU rendering applies the subcatchment outline width** (C13); outlines were a one-pixel
  line regardless of the Symbology value. They are now pixel-width quads like link bodies and
  node outlines, and a width of 0 draws no outline.
- **A conduit's only bend (or one of two) can be deleted** (C15). A guard meant for whole
  polylines refused to shorten a one- or two-vertex interior list, while deleting several
  selected vertices at once bypassed it; subcatchments keep their three-vertex minimum.
- **The documentation workflow never ran on `swmm6_gui`** — its push trigger listed only
  `main`, `master` and `dev`, so the published site had not been rebuilt from the working branch.
  Its `deploy-docs` job also had no event guard while `build-docs` runs on `pull_request`, so a
  pull request would publish to the live Pages site; it is now `push`-only.
- **All eight Part V tutorials were excluded from the published site** — `EXCLUDE_PATTERNS`
  carried `*/manual/tutorials/*`, which dropped the pages as well as the models, leaving the eight
  `\subpage tutorial_*` entries in the manual's table of contents dangling. Narrowed to
  `*/manual/tutorials/models/*`; `*.inp` is not in `FILE_PATTERNS`, so the models were never at risk.
- **A malformed cross-reference in chapter 24** — `\ref manual_running:` absorbed the trailing
  colon into the reference token and rendered as literal text.
- **Printing and copying are documented from the code rather than from legacy prose** — one
  printable thing (the active map canvas), the platform dialog as the only page setup and preview,
  and the gotcha that the printed image is an on-screen-resolution grab enlarged onto the page.

- **Layer-tree reordering follows the tree and works for category headers** — the
  category rows' Move Up / Down and drag-drop were indexing an all-categories list with the row
  among the *visible* categories, so with any category empty the wrong (usually empty) group moved
  and nothing happened. Category headers now drag and have Move to Top / Up / Down / to Bottom;
  layer Move Up / Down / to Top / to Bottom act within the layer's category; a layer can no longer
  be dropped on another category (forbidden cursor instead of a silent z-order jump); sublayers
  drop *between* rows as well as onto them, and their moves are undoable. The moved row stays
  selected after each move; drag is disabled while the filter box has text.

### Changed

- **Size, outline, marker and label controls under every renderer** (user feedback batch 3,
  C2). The Graduated and Categorized panels gain a collapsed **Base symbol & labels** group
  bound to the same per-kind style the Single Symbol panel edits; class color still comes from
  the ramp or categories, and **Size by value** grays the static size while it owns that axis.
- **Preferences → Rendering → Network Symbols** (was *Links & Nodes*, C14) adds **Rain Gage**
  (marker size, fill, outline pen) and **Subcatchment** (fill, outline color and width) rows.
  They seed new model layers and follow later edits only where a layer still carries the
  inherited value; a layer styled on its own keeps its style.
- **The Object Browser's data-object context menu drops "Properties…"** (C6): it only replayed
  the selection a left-click already routes to the Properties panel. **Edit…** and **Delete…**
  remain.
- **Mesh regions read `h` and `cells`; corridors read `width`** (FEATURE_LAYER_ROLES plan §4).
  A Region layer now carries the target cell size `h` (older layers' `quad_spacing` is still read)
  and `cells` — "auto" (quads where the region is four-sided) or "triangles" — which the mesh
  dialog passes to the triangle engine per region; an unknown value is logged and treated as
  "auto". The quad engine's `max_area`, `min_cell`, `quad_mode`, `quad_aspect` and `quad_angle`
  are retired: old layers keep them and still mesh, and "Update fields to role…" offers to rename
  and remove them. The mesh dialog's layer pickers list layers of the right geometry with the
  role's layers first, and a Corridor layer preselects its `width` field.
- **Mesh generation on a triangle engine with a guaranteed minimum angle; quads only along
  features** (`workplans/MESH_TRIANGLE_ENGINE_PLAN_2026-09-30.md`). This supersedes the quadtree
  core and the quad-heavy cell shapes described below. The whole domain is a constrained Delaunay
  triangulation refined by Ruppert/Shewchuk rules in our own kernel (no Triangle library): every
  triangle has a minimum angle at or above the new **Minimum angle** setting (default 30°, 20–33°)
  except where two inputs meet at a small angle, and neighboring triangles' longest edges differ by
  at most 1/sin θ (2 at 30°). Cells grade smoothly from the feature size out to the coarsening cap,
  whose default rises from 4 to **20** × the cell size, so open ground is really coarse (a 1 km²
  city block set: 36 k cells instead of 1.1 M). Quads appear only where they line up with a feature:
  four-sided quad regions, corridors (line layers with a width), streets and ditches between facing
  DEM break lines (**Quads between facing break lines**, on by default) and an optional **Conduit
  quad strip width** that lays a strip along each conduit with the conduit on its middle row.
  Constraint lines that cross (pipes crossing in plan) or come closer than the refinement floor share
  vertices instead of failing or leaving slivers, and conduit alignments stored backwards or with a
  stray vertex are unfolded first. Inside the cone of a DEM step that becomes a mesh edge, the
  terrain tolerance no longer forces fine cells.
- **Mesh generation rebuilt on a quadtree core with a constrained-Delaunay fringe**
  (`workplans/MESH_OVERHAUL_PLAN_2026-09-29.md`). The size field is now one graded function
  h(x) = clamp(min(cell size + (ratio − 1)·d, terrain-error size, region size), min cell,
  cell size × coarsen factor), gradation-limited so neighboring cells never differ by more
  than the size ratio at the fine scale, and the core is a 2:1-balanced quadtree sized by
  that field — so the longest-edge ratio between neighboring core cells is bounded at 2 by
  construction, and the fringe between the core and the constraints (domain rings, holes,
  conduits, breaklines, corridors) is a constrained-Delaunay triangulation refined with size
  hints so it grades into the core within 2.1. Terrain detail enters through an error field
  (`mesh::TerrainSizeField`: a dyadic block pyramid over the DEM keeps a block only while it
  deviates from its bilinear plane by less than the terrain tolerance) rather than through a
  thinned point cloud, so a 1 M-cell mesh builds in a few seconds and the result no longer
  depends on the thinner's sampling. The Generate Mesh dialog's Quality tab is replaced by
  eleven controls in four groups — Resolution (cell size, coarsen factor, size ratio, minimum
  cell size, terrain tolerance), Shape (quads or triangles, grid angle, quad-region layer and
  subcatchment override), Corridors, and Boundaries (trim turn angle, trim deviation) — and
  the matching 2D Defaults preferences migrate the old MeshMaxArea / MeshThinningOn /
  MeshSimplifyEpsM values. Cell shape is a single choice: quads (the quadtree plus paired
  fringe triangles) or triangles everywhere.
- **Terrain alone now grades the mesh** — the size field used to need a vector feature (a conduit, a
  hole, a node) before it would build, so a DTM-only domain meshed at the uniform cell size and
  ignored the terrain tolerance. Without features every cell now starts at the coarsening cap and
  the terrain term refines it. The terrain size field also takes the minimum over each 3×3
  neighborhood of its output, so a step lying exactly on a block boundary refines both sides of
  itself instead of one.
- **Smoother fringe grading around constraints** — constraints are resampled at the smallest size
  within one size of each point (as the core sizes its cells), core cells near a constraint are at
  most twice its spacing, fringe refinement keeps clear of core fronts (no slivers against them),
  constraint vertices carry the same grading hint as core fronts, and fringe triangles are graded
  against their neighbors (2×). On a 1 km² block grid of 0.16 m curbs (1.2 M cells in ≈ 6 s) the
  longest-edge ratio is 1:1 at the median and above 2.1 on 0.003 % of faces (max 2.33); minimum
  angle 24°. The quadtree now tests constraints before resampling (same geometry, far fewer
  segments), which halves generation time in line-heavy scenes.
- **Polygon boundaries can be trimmed by straightness** — `mesh::trimByStraightness` drops a
  vertex when the turn there is below the trim angle and the chord stays within the trim
  deviation of the original line, on domain rings, hole rings and auxiliary breaklines; the
  deviation is measured against the original vertices so repeated removals cannot drift, and
  vertices shared with other constraints are protected. Coupling lines (conduits) are never
  trimmed, only resampled at the minimum cell size.
- **Triangle (Shewchuk) is no longer vendored.** Its role is taken by an in-tree constrained
  Delaunay kernel (`mesh::ConstrainedDelaunay`, exact orientation and in-circle tests from
  Shewchuk's public-domain `predicates.c`, the only remaining vendored file), which also
  backs the natural-neighbor interpolator. The About dialog credits the predicates instead.

- **The canvas layer stack is kept grouped by category and the order is saved per project** —
  `MapCanvas::addLayer` inserts a new layer at the top of its own category group instead of the
  top of the stack, so the tree is an exact picture of the paint order; the category order moved
  from a global QSettings preference (`layerTree/categoryDisplayOrder`, no longer read) to the
  `.oswp` canvas block (`layerGroupOrder`), and the stack order itself is now persisted there too
  (`layerOrder`, matched on reopen by layer type + source + name and applied as layers arrive).
  Raster layers still composite beneath all vector layers regardless of group order.
- **Simulations run on a private thread pool, seed `THREADS 0`, and tell the engine about the GUI's
  own threads** — the engine step loop shared the global `QThreadPool` with the per-tick map-render and
  contour jobs; File ▸ New and the preferences reset wrote `THREADS = <all logical CPUs>`, which
  bypasses the engine's performance-core clamp; `OPENSWMM_HOST_RESERVED_THREADS=3` is exported at
  start-up so the engine counts the GUI, render and IO threads before deciding to spin-wait. On macOS
  the app holds an `NSProcessInfo` activity for the length of a run (no App Nap), and the bundled
  OpenMP plugin no longer resolves Homebrew's `libomp` ahead of the bundled one (two OpenMP runtimes in
  one process). Live 2D slots skip their repaint while the layer is hidden.
- **Simulation Options — contextual tabs instead of one long column per page** — the five densest
  sidebar pages now group their controls into inner tabs, and a tab that does not apply to the
  current selection grays out with a tooltip saying why rather than disappearing, so a gated option
  stays discoverable. Changing a selector while you are looking at the tab it just disabled moves
  you to the nearest usable tab. *Models / Processes* becomes **Domains & Processes · Modules ·
  Flags**; *Dates & Times* becomes **Simulation Window · Time Steps · Events**; *Routing &
  Hydraulics* becomes **Routing · Dynamic Wave · Finite Volume · Unsteady Friction**; *Quality &
  Transport* becomes **General · Eulerian ARD · Lagrangian (LARD) · Reserved Species**; *2D Surface
  Routing* becomes **Hydrodynamics · Wetting & Drying · Coupling · Processes · Performance &
  Output**.
  The *Routing & Hydraulics* page drops from roughly 35 controls in one scrolling column to at most
  13 per tab.

- **Simulation Options — two selectors move into page headers** — `FLOW_ROUTING` was built on
  *Models / Processes* and wired on *Routing & Hydraulics*; it now lives in the *Routing &
  Hydraulics* page header, above the tab bar, because it gates three of that page's four tabs.
  *Models / Processes* keeps a read-only one-line mirror with a link across, so there is still one
  key and one editor. `QUALITY_SOLVER` gets the same treatment on *Quality & Transport*.

- **Simulation Options — `SKIP_STEADY_STATE`, `LAT_FLOW_TOL` and `SYS_FLOW_TOL` move** from *Dates
  & Times* to *Routing & Hydraulics ▸ Routing*, the tab that applies under every solver. The engine
  tests for a steady period from the main routing step with no routing-model guard, so the flag is
  honored under kinematic wave and steady flow as well as dynamic wave; putting it on the Dynamic
  Wave tab would have implied otherwise.

- **Simulation Options — the 2D Surface Routing and Quality & Transport sidebar rows now gate.**
  The 2D row follows the 2D-module toggle on *Models / Processes ▸ Modules* as before; the Quality
  & Transport row is new, and grays out on a model with no pollutants, no water age and no heat.

- **Preferences — Rendering and Simulation Defaults gain tabs; two sidebar rows fold away.**
  *Rendering* becomes **Labels · Links & Nodes · GPU · 2D Mesh Edges**. The *Dynamic Wave Defaults*
  and *2D Defaults* rows fold into *Simulation Defaults* as **Processes & Modules · Hydraulics &
  Schedule · Time Steps & Tolerances · Dynamic Wave · 2D Solver · 2D Coupling & Rainfall · 2D
  Mesh** — fifteen sidebar rows become thirteen. Every setting still writes the same key; nothing
  was dropped. Neither page needs a scrollbar at 1280x800 any more, on any tab.

### Fixed

- **The bundled Bellinge example declares its coordinate reference system** — the deck shipped with no
  `[OPTIONS] CRS`, so the model layer fell back to `[MAP] Units`, which this deck sets to `NONE`;
  `localFromMapUnits()` turned that into a local, unprojected CRS. The example therefore opened with
  no real spatial frame — basemaps, WMS layers and the EPSG:4326 DEM had nothing to transform
  against — and because the fallback resolves to "Local (m)" rather than "Untitled (Local)" the CRS
  picker never prompted, so nothing pointed at the problem. Only the `.2dm` header carried the truth,
  in a `;; SOURCE_CRS:` tag that is parsed into `MeshData::sourceCrsTag` but never applied to a layer.
  The deck now declares `CRS EPSG:25832` (ETRS89 / UTM 32N), which is what its eastings and northings
  have always been. `BellingeExample.DeclaresTheProjectedCrsAndAgreesWithTheMesh` gates both the deck
  key and its agreement with the mesh tag so the two cannot drift apart again.
- **Examples added to the bundle now reach the Welcome page on an existing install** — the Welcome
  page lists a per-user mirror of the bundled examples, and the startup sync that fills that mirror
  returned early whenever its marker file already matched the application version. The bundled payload
  changes within a version on every development build, and on any release that adds examples without
  a version bump, so the ten SWASHES cases were copied into the bundle but never into the mirror, and
  the panel kept showing the three examples seeded on Sep 5. The sync now walks the payload on every
  startup; the walk was already incremental (one size-and-mtime check per file, copying only what
  changed), and on the real payload the steady-state cost measures at about 5 ms. Known limitation,
  now documented in the seeder contract: an example removed from the bundle is not pruned from the
  mirror.
- **SWASHES example decks share one plan frame per case** — the eighteen `1d_dynwave.inp` and
  `1d_fv.inp` decks had no `[COORDINATES]` section, so every node of a case drew at the origin, one
  on top of another, when the example was opened; and once they had one, the 1D chain ran along the
  bottom wall of the case's 2D strip rather than through its middle, because the straight 2D meshes
  were written on `y ∈ [0, W]` while the bend meshes (and the new 1D chains) were centered on `y = 0`.
  The QA suite's generators (`swasheslib.gen1d`, `swasheslib.gen2d`) now use one frame: the
  centerline is `y = 0` in every deck, a straight channel runs along the x axis with each node at its
  true chainage `x_i = i·dx`, straight 2D strips are written on `[−W/2, +W/2]` as the bend meshes
  already were, and anything sacrificial sits past the outlet on the centerline — the closed-basin
  spillway outfall at `(L+dx, 0)` and the dry dummy 1D pair each 2D deck carries at `(L+dx, 0)` and
  `(L+2dx, 0)` with conduit Length equal to its plan distance. The 2D shift is applied only to the
  written vertices (bed and initial conditions are still sampled in the analytic frame), so it is a
  pure translation: rerunning the bump-shock and Ritter 2D decks before and after gives bit-identical
  depth histories, maxima, continuity volumes and internal step counts. All twenty-six decks open in
  the engine, and `SwashesExamples.DecksShareOneFrame` now gates the frame on the shipped payload.
- **The `.inp`'s `[OPTIONS] CRS` is the coordinate system of record, on open and on save** — two
  fixes. On open, a CRS in the `.inp` now beats the `.oswp` sidecar's copy; the sidecar's value
  applies only when the `.inp` carries none, where before it silently re-labeled a model whose
  `.inp` had since been assigned or reprojected to a different CRS. On save, the layer's *assigned*
  CRS is written to `[OPTIONS] CRS` whichever path assigned it: the CRS picker, Simulation Options,
  a canvas reprojection, or the sidecar. The reprojection path used to reach only the engine's
  spatial frame, which the `.inp` writer did not read, so a reprojected model was saved with its
  NEW coordinates under the OLD `CRS` line and reopened in the wrong place. A CRS the open merely
  defaulted (from `[MAP] UNITS` or the preferences' EPSG code) is never written back, so a model
  that carried no CRS stays that way. Companion engine fix: `swmm_spatial_set_crs` and
  `swmm_options_set("CRS")` now fill both engine stores, and `swmm_get_crs` and the writer fall
  back to the spatial frame, so a GeoPackage-opened model keeps its CRS through an `.inp` save.
- **Closing one project while another stayed open could crash later on any dock toggle** — the
  layer tree, its model and the terrain toolbar kept a raw pointer to the closed project's map canvas,
  and the MDI activation flip that any widget show/hide triggers sent `QObject::disconnect` through it
  (the only crash on record in the September diagnostic reports; it is not a memory leak). They hold
  `QPointer`s now, rebind on `destroyed`, and the main window moves the docks to a live project before
  the closing one announces `aboutToClose`. `test_layertree_canvas_rebind`.
- **Long live 2D runs no longer grow memory without bound or stall the GUI** — the live 2D history was
  capped in frames only (a 155k-cell mesh reached ~9 GB before thinning); a byte budget
  (*Preferences ▸ Simulation ▸ Live 2D history budget*, default 1024 MB) thins it to 75 %, the runner
  skips a tick's 2D bundle while two are still queued (`2D ticks skipped (GUI busy)` in the runlog), the
  message log keeps 20 000 rows and each job 5 000 warnings, one contour job runs at a time, the
  label-texture cache is evicted past 512 entries, and the engine handle is closed on every exit path
  of the worker.
- **Live comparison charts re-read only the new tail of each series per tick** — every series was
  resolved in full on every progress tick (a full-mesh copy per frame for 2D velocity / edge-flux /
  rainfall series), which is what let the GUI thread fall behind the runner on long runs.
- **`FV_SCALAR_SCHEME` was silently discarded** — the Scalar scheme combo on *Quality & Transport ▸
  Eulerian ARD* was laid out and tagged but neither read from nor written to the engine, so it
  always showed MUSCL and every edit was lost on Apply. Both halves are restored.

- **The CRS Change… and Detect from coordinates buttons on *Spatial & CRS* did nothing** — the page
  builder returned before reaching its two `connect()` calls, so the buttons were built, laid out
  and never wired. The manual's "Known gap in this build" note for that page is retired with them.

### Added

- **Type exact X, Y and Z for a feature's vertices** — the Features dock gains a **Vertices** section
  listing every vertex of the single selected feature, one row per vertex, addressed by part and ring
  so interior rings and multi-part geometries are reachable (ring `exterior` is the outline, `hole N`
  an interior ring). All three ordinates are editable inside an edit session. An X or Y edit is gated
  on `FeatureGeometry::validate` exactly as a drawn commit is, so a move that self-intersects a ring
  or pushes a hole outside its exterior is refused and the cell reverts; the ordinate the user did
  *not* touch is read from the geometry rather than from its sibling cell, so the six-decimal display
  cannot quietly quantize a coordinate nobody edited. Each edit is one non-mergeable
  `EditFeatureGeometryCommand` — the same undo step the same move produces by dragging, per the rule
  that nothing writes to a feature layer outside a command. On a 3D layer a blank Z clears that
  vertex back to unsampled (NaN, never zero), and when the Z source is a raster or the 2D mesh the
  dock says plainly that a typed Z survives only until the next resample, and that changing X or Y
  re-samples it when "Re-sample when a vertex moves" is on. Geometries above 10,000 vertices are not
  listed — those are edited on the map. Reverses
  `workplans/MESH_DIALOG_TABS_AND_FEATURE_LAYERS_PLAN_2026-09-07.md` §4.4 ("the property adapter
  shows per-vertex Z read-only") at the user's request; the plan carries a dated amendment in §4.4
  and a B6 status note in §7.
- **EPA SWMM 5.2.4 is a selectable engine** — "SWMM 5.2.4 (EPA)" joins the status-bar engine picker
  and the Preferences default (MULTI_ENGINE plan V2 M-1/M-2). The build fetches the 5.2.4 sources
  by **pinned tag** (`OPENSWMM_ENGINE_524_TAG`, default `v5.2.4-swmmvis.1`, from
  `HydroCouple/openswmm.engine` branch `build-v5.2.4`; a sibling checkout at
  `../openswmm.engine.v524` or `../swmm5.2.4/openswmm.engine.5.2.4` is used when present, and CI can
  pass `FETCHCONTENT_SOURCE_DIR_OPENSWMM_ENGINE_524`), populates source only — the branch's own
  CMake is not parent-safe — and compiles `src/solver/*.c` + the SWMMVis worker statically into
  `openswmm-legacy-worker-5.2.4` with the branch's floating-point policy (`-ffp-contract=off
  -fno-fast-math` / `/fp:precise`), so the bundled worker reproduces the numbers the 5.2.4 parity
  gate certifies (13/13 decks byte-identical to the branch's own `runswmm`). Bundled beside the
  5.3.0 worker on all three platforms; `SWMMVIS_ENABLE_ENGINE_524=OFF` drops it. The runner now
  looks workers up by version (`openswmm-legacy-worker-<version>`, the unversioned name only for
  5.3.0) and a version with no worker fails naming the missing file instead of running another
  engine. The 5.2.4 branch carries the backports the worker needs — unknown sections and options
  skipped with a warning (stock 5.2.4 stops with ERROR 205 on the `[USER_FLAGS]`/`NODE_CONTINUITY`
  the compat writer removes anyway), `swmm_setWarningCallback`, `swmm_getRunningMassBalErr` (a
  pure getter: the end-of-run one it mirrors adds node storage into the per-node continuity
  column), `swmm_ENDDATE`, and a per-period `fflush` so Live 1D tails it. `cmake/EngineVersions.cmake`,
  `cmake/LegacyEngineWorker.cmake`; `test_simrunner_legacy_524`.
- **Ten SWASHES analytical-verification examples on the Welcome page** — cases from Delestre et al.
  (2013), *SWASHES: a compilation of shallow water analytic solutions for hydraulic and environmental
  studies* (doi 10.1002/fld.3741), each shipping the decks its case supports — `1d_dynwave.inp`
  (dynamic-wave routing, the default open target), `1d_fv.inp` (finite-volume routing) and
  `2d_explicit.inp` (2D shallow-water mesh) — alongside `reference.csv` with the closed-form depth
  and unit discharge, and a `README.md` covering geometry, boundary conditions and comparison times.
  Coverage spans well-balancedness (lake at rest), the three steady bump transitions, MacDonald
  friction profiles with and without rainfall, a pseudo-2D varying-width hydraulic jump, wet- and
  dry-bed dam breaks, and 2D radial wetting/drying. Input files only — no results or reports ship.
  Decks are generated by the openswmm.engine SWASHES benchmark suite and imported byte-for-byte via
  the new `scripts/import_swashes_examples.py`. On a machine that had already run an earlier build
  of this version the ten cases did not appear until the example-seeding fix under *Fixed*.
- **Welcome page examples are grouped and scrollable** — `example.json` gains a `category` field, and
  the Example Projects panel now renders one collapsible header per category inside a scroll area
  with each group's entry count. Uncategorized examples (and every legacy flat `.inp`) collect under
  **Getting Started**, which leads the list expanded; named categories follow alphabetically,
  collapsed. A directory example holding several `.inp` files and no `.oswp` opens its
  alphabetically first deck, while the copy still carries the whole folder.
- **Export 2D Results** — a new Export group on the Analysis ribbon hands a finished 2D run to GIS,
  as ESRI Shapefile, GeoPackage or GeoTIFF rasters. The dialog offers depth, water surface
  elevation, the two velocity components and speed; any set of time steps (with All / None /
  Current buttons and an "Every Nth" stride for a long run); and the whole-run maxima. Output is one
  file or layer per variable, with one field or raster band per selected step (`t0001`…, named after
  the DBF's 10-character limit) plus `max`, and a `_times.csv` sidecar mapping every field back to
  its frame index and datetime. Maxima come from the engine's own `ENVELOPES` datasets where the
  file carries them — those track the solver's refresh cadence, so they catch peaks that fall
  between reported output frames — and otherwise from a scan of every frame. Vector output writes
  one polygon per mesh cell, triangle or quad, taken from the engine's cell connectivity rather than
  the renderer's display fan. Raster output interpolates the cell-centered values onto the pixel grid
  by natural neighbor, inverse distance weighting over the k nearest cells, or a per-cell
  Green–Gauss gradient reconstruction limited to the neighboring cells' range; every method
  resolves the containing cell first, so a pixel outside the mesh stays NoData instead of being
  extrapolated across a hole. Dry cells can be masked to NoData, and everything is written in the
  model's own units and CRS.

- **Junction on Conduit** — a new Nodes-group tool that splits a conduit at the clicked point and
  inserts an ordinary junction, alongside the existing Virtual Junction and Inlet Junction tools.
  Virtual junctions require DYNWAVE routing, so this is the only split available to models routed
  with steady or kinematic wave. Undo re-fuses the pair. Conduits only — pumps, weirs, orifices and
  outlets have no length to divide, and the tool says so in the status bar.

### Fixed

- **Opening Simulation Options on a 1D model no longer dirties the project** — pressing Apply (or
  OK) with no edits wrote `IGNORE_2D YES` into any deck that carries no 2D sections. The 2D-module
  checkbox has two different meanings on the two sides of the dialog: reading it back from a model
  with no mesh leaves it unchecked to *describe* the model, but the write turned that description
  into a *preference*, inventing an "ignore 2D" the user never asked for and marking the project
  modified. `IGNORE_2D` is now written only once the checkbox carries a real intent — a stored
  per-project preference, or the user actually toggling it — and the same condition guards the
  preference itself, so an inferred state can no longer promote itself to an intent on the next
  Apply. The engine reports `IGNORE_2D` as `NO` by default and never serializes it, so the key's
  presence cannot be used to tell the two apart.

- **Double-click now closes a drawing on the point clicked** — the subcatchment, feature-layer
  polygon/line and 2D cell lasso tools discarded the double-clicked vertex, on the mistaken
  assumption that Qt delivers two presses for a double-click (it delivers `Press, Release, DblClick`,
  so only one press ever reached the tool). Beyond the missing corner, this silently created
  *nothing* whenever the dropped vertex left the shape below its commit floor — a triangle drawn as
  click, click, double-click, or a two-click feature line.
- **STREET conduits render correctly in the profile plot** — `swmm_link_get_xsect` reports `geom1` as
  a table *index* for STREET and IRREGULAR, and the profile adapter was assigning it to the conduit's
  max depth. A street on the first street of a model therefore drew as a zero-height tube with its
  crown line on top of its invert. Depth now comes from the engine's own section geometry, resolved
  through the same helper the Section View uses.
- **Open channels are drawn open in the profile plot** — every conduit was previously given a closed
  crown line regardless of cross-section, so open channels (RECT_OPEN, TRAPEZOIDAL, TRIANGULAR,
  PARABOLIC, IRREGULAR) read as box culverts and the HGL fill was clamped to a soffit that does not
  exist. Streets additionally carry a pavement brush on the gutter line, themeable as
  `streetInvertBrush`.

### Removed

- The mesh drape (`MeshDrape`) and its test: superseded by the geometry and the decal.
- **Credits and build leftovers for dependencies the engine and mesh generator no longer use.**
  Help → About no longer lists CVODE (SUNDIALS) or the Shewchuk geometric predicates, and their
  license texts are gone from the app; the manual's component table matches. The CI engine build
  stops requesting the hypre feature and `OPENSWMM_WITH_HYPRE` (the engine dropped hypre and
  SUNDIALS on 2026-07-29), and the Windows bundle no longer looks for SUNDIALS DLLs.
- **Cell shape and grid orientation mesh options and the quadtree core** (`mesh/meshquadtree`
  and its test). The triangle engine above has no background quad grid to shape or rotate; the
  `MeshCellShape` preference is no longer read.
- **The Triangle library, the DTM thinner and the quad-region option set** — `vendor/triangle`,
  `mesh/dtmthinner`, `mesh/pslgminsize`, `mesh/meshminsizecleanup`, `mesh/meshcrossfield`,
  `mesh/meshquadpoints`, `mesh/meshquadmerge`, `mesh/meshsubmap` and `mesh/trirefinehook`,
  with their tests and manual harnesses. Quad regions keep a spacing, an alignment angle and
  a tag; the Mapped / Submapped / Free / TrianglesOnly modes, the quad-everywhere lattice
  controls, the minimum-size policy, the sub-scale cleanup and the triangle-pair merge are
  gone, as is the terrain-density size input. The mesh stage cache format is bumped to 3 (no
  terrain stage). `mesh::DTMRaster` keeps the thinner's raster sampling half for elevation
  readback.
- **The four legacy EPA-derived documentation trees** — `docs/user-guide/`, `docs/reference/`,
  `docs/basic-tutorial/` and `docs/inlet-tutorial/`: 179 tracked files, ~165 of them Delphi-era
  screenshots of EPA SWMM 5.x. They had already been excluded from the Doxygen build and were dark
  on the published site. Every one of their 220 headings is accounted for in
  `docs/LEGACY_MANUAL_CROSSWALK_2026-09-19.md` as ported, superseded, retired or engine-owned,
  and `manual_docs_audit.py crosswalk` keeps verifying that after the files are gone.

## [6.0.0-alpha.4] — 2026-09-08

### Added

- **Live 1D/2D profile plotting no longer hangs the UI on long runs** — the 2D results layer
  coalesces a tick's four pushes into one `timeRangeChanged` (only when the range grew) and one frame
  load per event-loop turn (it used to fire the range twice and load the frame 3–4 times per tick);
  `maxDepthPerVertex()` is incremental (a live run used to re-read every frame on every tick, O(T²)
  over the run); the live source caps its history (Preferences → Simulation → "Live 2D history cap",
  default 2000 frames, older half thinned 2:1) instead of growing without bound; per-cell depth
  series read one value per frame instead of copying the mesh; the 2D profile dialog resamples at
  most once per second and the 1D profile re-reads its attribute tracks at most once per two seconds
  while a run streams.
- **Simulation runs are the last point of failure capture** — the runner's worker is wrapped so
  nothing thrown inside it (out-of-memory included) can escape the future and terminate the
  application: it becomes `finished(false, 99, "Simulation worker threw during <phase>: …")`. A step
  that returns an error now keeps the engine's specific message and error list ("Routing diverged
  (step at <sim time>): …" for a numerical abort) instead of whatever `end()` left behind. Every run
  writes an append-only `<report stem>.runlog.txt` (phases, failure, outcome). The Simulation Status
  dock shows the failure as a red, copyable child row (right-click → Copy on any cell), the
  application guards event delivery (`notify()`: logged + one throttled message box) and installs a
  terminate handler that names the uncaught exception in the log. The runner also absolutizes its
  .inp/.rpt/.out before pinning the working directory (a relative .inp used to fail to open).
- **Simulation Status: "2D Solver" and "LTS Tiers" columns** — the runner reads the engine's
  `swmm_2d_get_run_stats` once after start and on every progress tick, so a 2D run shows which backend
  it is on (CPU marcher vs Kokkos plugin), its momentum closure and the live LTS tier occupancy
  (tooltips carry the full label, substep count and every tier's share). The engine's
  `2D solver: …` advisory reaches the Message Log through the warning path.
- **Mixed triangle/quadrilateral 2D meshes (tri-quad)** — `workplans/TRI_QUAD_MESHING_PLAN_2026-09-06.md`,
  paired with the engine's `[2D_QUADS]` / `MOMENTUM_EQUATION` work (engine
  `plans/HANDOFF_2D_TRIQUAD_FULLSWE_2026-09-06.md`). *Uncompiled in the authoring environment —
  syntax-checked against Qt 6.2 / GDAL headers only; see the handoff.*
  - Data model: `MeshTriangle` carries `v3` (a quad when ≥ 0), `vertexCount()/vertex(k)`;
    `mesh/meshcellgeom.h` is the single source for the edge rule `edge k = (v[(k+1)%nv], v[(k+2)%nv])`,
    the padded stride-4 edge slots (`edgeSlot`), and the Begnudelli–Sanders sub-triangle split
    (`cellGeom`) every renderer / hit-test / profile / contour uses — what the map shows is what the
    engine stores.
  - I/O: `[2D_QUADS]` read/write (cells triangles-first, byte-identical all-triangle output), BC rows on
    a quad's fourth edge, conveyance on quad edges; HDF5 results reader accepts `Mesh2_face_nodes [n,3|4]`
    (+ `_FillValue`, `Mesh2_face_nv`) and exposes cells, the display fan and a face map; live engine
    results use the `swmm_2d_cell_*` API and stride-4 edge arrays; SMS 2DM (`ND/E3T/E4Q`) import,
    converted to the section format on import.
  - Rendering / analysis: mesh and results layers draw quads as their two sub-triangles with true
    polygon outlines; vertex reconstruction weights 1/nv per incident cell; RT0 velocity over nv faces;
    attribute table "Vertices" column; cell statistics (quad count, quad angles, bed non-planarity);
    min-size cleanup never touches quads; Hilbert reorder keeps triangles before quads.
  - Generation: "Merge triangle pairs into quads" (greedy quality pairing, never across breaklines /
    boundary / BC edges, tag- and attribute-consistent) and "Structured quad patches" (four-corner
    transfinite and swept-channel patches stitched into the Triangle PSLG as constrained holes) in the
    mesh generation dialog; 2D options tab exposes `MOMENTUM_EQUATION` and `RECONSTRUCTION_ORDER`.
  - Tests: new `test_meshquadmerge`, `test_meshpatch`, `test_sms2dmreader`; mixed-mesh cases added to the
    mesh layer, results, reader/writer, reorder, cleanup and edge-count suites.
- **Mesh generation: PSLG quad regions (Mapped / Submapped / Free) with cross-field aligned lattices,
  template + blossom pairing, cleanup/smoothing; quad-quality metrics (scaled Jacobian, rectangularity,
  aspect); tri-pair merge defaults tightened to 60°/120° and re-scored** —
  `workplans/QUAD_MESHING_REDESIGN_PLAN_2026-09-06.md`. Verified on macOS arm64 / Qt 6.9.3 / clang:
  full build, the mesh suites green, no-region output byte-identical to `2991931`, and the engine runs a
  generated mixed deck at rest (max |Δh| = 0 over 1442 steps) with 2D continuity 0.000 % on a sloping
  storm; see `tests/output/quad_redesign_2026-09-06/README.md`.
  - `MeshGenerator::addQuadRegion` + `quadRegionReports()`: a closed ring inside the domain becomes a
    constraint loop; Auto classification picks Mapped (4 corners → polyline transfinite,
    `makeMappedPatch`), Submapped (rectilinear outline → `mesh/meshsubmap.h` grid decomposition) or Free
    (4-RoSy cross field `mesh/meshcrossfield.h` → frontal lattice `mesh/meshquadpoints.h` → Triangle with
    refinement suppressed inside → template + Edmonds-blossom pairing `mesh/meshquadmatch.h` → doublet /
    diagonal-swap cleanup and guarded smoothing `mesh/meshquadcleanup.h`). Marker-0 terrain Steiners
    inside a Free ring are dropped; junctions pin the lattice; invalid regions are skipped with a
    `skipped: …` report line. The mesh is unchanged when no region is added.
  - `mesh/meshquadquality.h` (header-only): scaled Jacobian, rectangularity, aspect, skew, convexity,
    `QuadQualityBounds` (60°/120°, SJ ≥ 0.866, aspect ≤ 2), `quadScore`; `QuadStats` gains min SJ,
    median rectangularity, max aspect, non-convex count, irregular interior vertices and an SJ histogram.
  - Tri-pair merge (`QuadMergeOptions`) now defaults to 60°/120°, `minScaledJacobian` 0.866,
    `maxAspect` 2 and ranks candidates by `quadScore`.
  - Dialog: *Quad regions (PSLG)* group (region layer with `quad_mode` / `quad_spacing` / `quad_aspect`
    / `quad_angle` / `tag` attributes, subcatchment IDs, default mode / spacing / aspect / alignment),
    one `[Mesh][quad] region i: …` log line per region.
  - Tests (plan §7 gates 1–8): `test_meshquadquality`, `test_meshquadregion`, `test_meshcrossfield`,
    `test_meshquadpoints`, `test_meshquadmatch` (blossom vs brute force on 200 random graphs),
    `test_meshquadcleanup`, `test_meshsubmap`, `test_meshquadregion_e2e` (writes
    `tests/output/quad_redesign_2026-09-06/e2e_report.txt`); polyline transfinite / mapped-patch cases in
    `test_meshpatch`; manual click-through in `tests/manual/mesh_quad_redesign/README.md`. One known
    limitation is recorded as `QEXPECT_FAIL` in the e2e suite: a junction pinned inside a Free region
    leaves a seam of ≈ 12 % triangles around it (≥ 85 % quads asserted). Two gaps found by the suite were
    fixed before hand-off: marker-0 Steiners within h of a Free ring (outside as well as inside) are
    dropped so Triangle never splits the ring segments, and smoothing guards every quad against the
    0.866 floor rather than only the incident minimum. With no region added the generator output is
    byte-identical to HEAD `2991931` (`tests/output/quad_redesign_2026-09-06/bitcheck/`).

- **Inlets editor rebuilt, and the Inlet Junction node.** The Inlets editor
  is three-pane (design list / name, type and grouped property tree / a
  to-scale plan-and-section drawing with dimension callouts that follows the
  selected type: Grate, Curb Opening, Slotted, Custom, the COMBO sweeper) with
  undo, rename-collision refusal and an impact prompt on delete; designs now
  load from the engine instead of showing defaults. *Inlet Junction* joins
  the Nodes group: the Add tool splits a STREET conduit at the click and opens
  a setup dialog (design, capture node, count, clogging, flow restriction,
  local depression, placement), *Convert To ▸ Inlet Junction* promotes a
  junction between two same-section street conduits, deleting one offers to
  re-fuse the conduits, and the node has its own property adapter (read-only
  approach street, crown elevation, degree), symbology row, identify popup
  and profile-plot glyph. Conduits get an inlet-usage form (design → capture
  node) on their *Inlets* row, and a dashed connector is drawn from each inlet
  (conduit midpoint or junction) to its capture node. *Street* and *Inlet*
  join the Model ribbon's Data Objects group after *Transect*. Requires an
  engine that ships `swmm_node_is_inlet`; older engines hide the feature.
  (`test_inlet_editor`, `test_inlet_junction_layer`.)

- **Runs on a SWMM 5.x engine use a SWMM 5 profile of the model.** Run
  writes `<stem>.swmm5.inp` next to the run outputs through
  `swmm_model_write_compat` and feeds the 5.x worker that file: virtual and
  inlet junctions become ordinary junctions (an inlet junction keeps its
  inlet as an `[INLET_USAGE]` row on its approach conduit), v6-only sections
  and option keys are left out, `FV` routing and `DYNAMIC_SLOT`/`TPA`
  surcharge are mapped, and every substitution the engine reports is logged
  as a run warning. The project's `.inp` is untouched. Previously the worker
  read the canonical file and failed on `[VIRTUAL_JUNCTIONS]` /
  `[INLET_JUNCTIONS]` with ERROR 205/209.

- **Aquifer editor and Groundwater Exchange editor.** *Aquifer* joins the
  Model tab's Data Objects group (left of *LID Control*); the rebuilt
  `AquiferEditorDialog` is three-pane (list / grouped form / live two-zone
  illustration built by `buildAquiferDiagram`) and now edits the monthly
  upper-evaporation pattern, applies soft validation and deletes through
  `swmm_aquifer_delete` with an impact prompt (previously deletion never
  reached the engine and the pattern was dropped on save). Subcatchments
  gain an *Aquifer* picker row/column (`DataObjectRef::Aquifer`); the
  Groundwater compound row/cell opens the new `GroundwaterExchangeDialog`
  (receiving node, surface elevation, A1/B1/A2/B2/A3/Twgr/Hstar and the
  `[GWF]` LATERAL/DEEP expressions via `GwfExpressionEdit` — engine
  vocabulary completion + per-keystroke `swmm_gwf_validate_expression`),
  replacing the Groundwater page of `SubcatchCompoundEditDialog`. Nodes get
  a read-only *Groundwater Sources* row/cell (`gwsourcesummary`) whose
  Edit… opens the exchange editor for the discharging subcatchment, and
  node-delete prompts list affected subcatchments. `SWMMAquiferPropertyAdapter`
  is no longer a stub. Requires the engine `[GWF]` API. Plan:
  `workplans/AQUIFER_GROUNDWATER_EXCHANGE_GUI_PLAN_2026-09-05.md`; manual:
  aquifers and groundwater section.

- **Live 1D results (6.x engine and legacy workers).** While a run is in
  progress the `.out` is opened live (`SWMMResultsLayer::openResultsLive`,
  engine `swmm_output_open_live`) on the first progress tick whose header is
  on disk and re-counted on every later tick (`refreshLive`, emitting
  `totalTimeStepsChanged` + `periodsAppended`). The results layer, animation
  range, comparison plots (`ComparisonPlotDialog::appendChartTails`, also
  wired to 2D `timeRangeChanged`) and profile plots
  (`ProfileSourceFetcher::appendTail` + `ProfileBuilder::appendPeriods`) grow
  with the run; on finish the same layer adopts the footer in place — no
  swap, no jump. Toggle: Results toolbar " 1D" checkbox → preference
  `liveResults1DEnabled` (default on). Plan:
  `workplans/LIVE_1D_RESULTS_PLAN_V2_2026-09-03.md`.

- **Separate "Profile" and "2D Profile" on the Analysis tab.** The 2D
  surface profile is now its own action (`actionPlotProfile2D`, Analysis
  menu ▸ Plot 2D Profile, ribbon Plots group) instead of a dropdown
  override on Plot Profile, which is network-only again. New themed
  `Profile2D` glyph — the Profile sectional block with a triangulated
  surface — shared with the Mesh 2D tab's profile-trace tool, which was
  using an unthemed raw resource icon.

- **Profile ground-line source option.** `ProfilePlotOptions::groundSource`
  (Auto / NodeRims / Mesh2D / TerrainDEM) replaces the "Use terrain DEM"
  checkbox. Auto — the default — samples the 2D mesh vertex elevations
  (barycentric) at the path stations whenever the project has a mesh
  layer, else falls back to the rim-to-rim line; explicit choices override.
  The line re-samples when a mesh layer is added/removed or its vertices
  are edited. The 2D inundation band fills up from whichever ground is
  drawn. Sampled ground (mesh or DEM) only shapes the soil BETWEEN nodes:
  every node keeps its 1D rim (invert + max depth, crown-clamped) and
  manhole notch exactly as in the pure-1D profile.

- **More axis number-format styles.** The axis format enumerator (profile
  Display Options, chart properties, Preferences ▸ Plots) gains
  Scientific (2/3/4 decimals), Engineering (12.35e+03; 2/3 decimals) and
  Thousands (locale group separators; integer/1/2 decimals) presets on top
  of the decimals / significant-figure ones. `NumberFormat::format`
  renders every style exactly; `printfSpec()` (Qt `QValueAxis` labels)
  degrades Engineering to `%e` and Thousands to `%f`, since Qt axis labels
  are printf-only.

- **2D inundation overlay on the 1D profile plot.** When the project has
  an active 2D results layer, the profile samples its water surface (mesh
  bed + barycentric depth) at the same densified stations the terrain
  ground line uses. While the overlay is on, the drawn ground line is the
  mesh bed interpolated at those stations (not the rim-to-rim line; an
  enabled terrain DEM still takes precedence), and a translucent band
  fills from that ground line up to the 2D WSE with a line on top — only
  where the water surface stands above the ground, and beneath every 1D
  element so the network's own HGL stays intact. Animates with the profile cursor (the dialog steps
  the 2D layer itself, so a hidden layer still updates). Toggle via the
  toolbar's "2D Inundation" button or Display Options ▸ "Show 2D
  inundation" (`ProfilePlotOptions::show2DInundation`, plus pen/brush
  properties); default on. Dry / off-mesh / no-data stations leave gaps.

- **2D right-click plotting uses the 1D-style context menu.** Right-clicking
  a 2D cell selection, a mesh edge, or a mesh vertex now pops the same
  `AttributePickerMenu` used for nodes/links (one entry per attribute plus
  "All attributes") instead of the cell checkbox dialog / the fixed two-item
  edge menu / the depth+HGL-only vertex entry. Entries the results source
  can't serve are grayed out with a tooltip.

- **2D cell rainfall series.** New plot attributes `Rainfall (2D cell)`
  (mm/hr, from `/Mesh2_face_rainfall`) and `Rainfall volume (2D cell)`
  (cumulative m³, from the engine's new `/Mesh2_face_rain_cum`).
  `Mesh2DH5Reader::readFaceFieldAt` / `hasFaceField` read any named
  per-face dataset with a probe-once presence cache; older files gray the
  entries out. Live runs serve the same two fields from
  `EngineMesh2DSource` (per-tick `SimulationRunner::twoDRainfallAvailable`
  via the engine's `swmm_2d_get_rainfall_bulk` /
  `swmm_2d_get_rain_volume_bulk`), so the entries are enabled during
  rendering, not only after the HDF5 swap-in.

- **Heat Configuration editor (G4g)** — Model ▸ Heat Configuration… edits
  `[HEAT_SOURCES]` inlet temperatures (with per-node DWF/external-inflow
  overrides), `[HEAT_FLUXES]` module toggles, and the H6a
  `[RADIATIVE_FLUXES]` / `[SOLAR_RADIATION]` / `[CLOUD_COVER]` forcing
  across five tabs. Dependency-light against `openswmm_heat.h`, the
  writeIfChanged discipline throughout (an untouched OK writes nothing and
  invents neither `[HEAT_SOURCES]` rows nor cloud cover), authoring limits
  mirror the engine parser, and the COMPUTED-shortwave option is gated on
  an explicit site. Unblocked by the engine's IO3a–IO3c save chain: edits
  survive `swmm_model_write` on every model. ~~Known gap recorded: the
  engine exposes no getter for a bound shortwave/cloud timeseries NAME, so
  those combos rebind behind a "(keep current series)" placeholder.~~
  **Gap closed (2026-09-01):** the engine gained the name getters
  (`d868b2c3`), and the shortwave/cloud combos now display and preselect
  the bound series; OK rebinds only when the selection actually moves.

- **Water quality and transport reach the GUI.** Simulation Options gains a
  **Quality & Transport** page exposing the quality solver choice (legacy,
  Eulerian ARD, Lagrangian) and the transport keys — water age, quality
  substepping, dispersion — that the engine grew alongside it. Species become
  first-class result attributes: themeable on the map like any built-in
  quantity, and present in every plotting surface (the variable pickers, the
  time-series charts, the comparison plots), with a saved species selection
  that warns and degrades gracefully when the run it reloads against no
  longer carries that species. Water age gets its editors: a **Water Age
  Sources** dialog for the initial state and boundary ages, reachable from
  the model menus, and an age constituent in the node inflow editor —
  hours-labeled, with the MASS units choice gated off and a CONCEN fallback,
  since an age inflow is a concentration statement. (`ebf28ae`, `dcc20e6`,
  `f5e0d9b`, `bc4e07c`, `dae4bad`, `7a5f732`, `9e63357`, `94ff3b5`.)

- **Minimum cell size for mesh generation.** Constraining lines and polylines
  force Triangle to emit cells at whatever scale the input geometry contains —
  GIS vertices centimeters apart, two alignments passing within a hair, conduits
  meeting at a sharp angle — and on the 2D solver one sliver sets the CFL
  timestep for the whole domain. The Generate Mesh dialog gains a **Minimum Cell
  Size** group (Quality tab) that enforces a floor by conditioning the input
  PSLG before triangulation: constraint polylines are resampled to a minimum
  segment length, vertices closer together than the minimum are merged, endpoints
  that nearly touch a line are welded onto it, sharp corners are blunted, and
  sub-scale hole rings are dropped. Tagged SWMM nodes never move and are never
  merged into each other, so coupling identity is preserved; conduits shorter
  than one cell are demoted to point constraints and couple through the existing
  post-generation node mapper. A second, optional post-meshing pass collapses
  leftover slivers that Triangle inserted on its own, protecting every
  constrained edge and coupled vertex. Geometry changes, domain area before/after,
  and any location that still cannot hold a cell of the requested size are
  reported in the generation log. **Defaults to off**, so existing projects
  reproduce their current mesh exactly.

### Fixed

- **Offset Mode toggle and ELEVATION-mode round-trip.** The status-bar
  toggle read `Elevation [ ] Depth` while its checked state meant ELEVATION,
  so the knob sat beside the wrong label; it now reads `Depth [ ] Elevation`
  (DEPTH = default = left/off, matching legacy `DefOptions`). Offsets and
  crests in the Attribute Table and Properties panel are now shown and edited
  in the file's convention (`ui/linkoffsetdisplay.h` adds/removes the node
  invert; the engine store stays in depths), the convert prompt maps onto
  that store the way legacy `UpdateOffsets` does (Yes = same physics, No =
  same numbers reinterpreted) and covers weir/outlet crests, and the model
  layer restores authored From/To on adverse-slope conduits after open so a
  save no longer flips them. New `test_offsetmode_roundtrip` on
  `offset_authored_fixture.inp`.

- **2D results land on top of the 2D mesh in a foot-based CRS.** Two faults
  stacked. The engine writes 2D result coordinates in SI meters whatever the
  model's unit, and the results layer treated them as model units — so a model
  in EPSG:2249 (US survey foot) drew its inundation at ~0.3048x scale, pulled
  toward the CRS origin, while the `.2dm`-backed mesh layer sat correctly. And
  the results layer never reprojected at all: `onCanvasCRSChanged` discarded
  its argument and the geometry rebuild applied only a Y-flip, so terrain and
  inundation also separated whenever the canvas CRS differed from the model's.
  The layer now divides by the `metres_per_model_unit` factor the engine 6.0+
  `/crs` variable declares, then reprojects model CRS → canvas CRS through the
  same batched OGR path `SWMM2DMeshLayer` uses. Results written by an older
  engine (and the live in-process source, which has no metadata channel) carry
  no declaration; for those the factor is derived the way the engine derives
  it — `FLOW_UNITS`, suppressed by a `;; UNITS: SI (m)` mesh header — and one
  warning is logged, so existing `.2d.h5` files render correctly without
  re-running. (Issue #155.)

- **External file references are now relative for every kind of file.** Saving a
  model already rebased rainfall, timeseries, climate, interface and hot-start
  paths against the destination directory, but four slots were written verbatim:
  the external `.2dm` mesh, the 2D `OUTPUT_FILE`, per-unit LID report files, and
  the 2D mesh reference emitted by the GUI's own mesh writer. The mesh writer
  computed its token by prefix match, so a mesh kept in a *sibling* folder — the
  usual reason to keep it out of the model directory — was written as a
  machine-specific absolute path instead of `../shared/terrain.2dm`. All four now
  go through the same relativization as everything else, `../` forms included.
  `[PLUGINS]` paths stay absolute by design: they name installed libraries, not
  model data.

- **A dangling 2D mesh reference survives Save As.** When the external `.2dm`
  could not be loaded there was no mesh in memory to write alongside the new
  `.inp`, yet the reference was copied through unchanged — so it silently
  re-resolved against the *destination* folder, found nothing, and the saved
  model opened 1D-only with no diagnostic. It is now re-anchored to keep naming
  the file it originally pointed at. When the mesh *is* loaded the existing
  behavior is unchanged and now covered by tests: the mesh travels with the
  `.inp` and the original `.2dm` is never overwritten.

- **Climate file was opened against the working directory.** `[TEMPERATURE] FILE`
  was opened using the token as authored rather than its resolved path, so a
  relative reference resolved against the process CWD instead of the model
  directory. `ClimateFileReader::open` returns `false` in that case and nothing
  checked it, so the run proceeded with no climate data at all — a clean-looking
  result with silently missing evaporation and temperature. It now opens the
  resolved path and warns when the file cannot be read.

- **`WRITE_ABSOLUTE_PATHS` set through the API had no effect on the save.**
  `swmm_options_set_ext(engine, "WRITE_ABSOLUTE_PATHS", "YES")` fell through to
  the generic extension-option map instead of the real project option, so the
  save still wrote relative paths while the emitted deck declared `YES` — and the
  *next* open honored it. The key now sets the option it names.

- **Portability warnings only appeared on Save As.** A plain Save skipped the
  pre-save portability check entirely, so cross-volume or missing references went
  unreported unless the user happened to use Save As. Both routes now run it.

- **Time Series editor showed absolute paths for file-backed series.**
  `setProjectAnchor` had no caller anywhere in the application, leaving the
  relative-display path unreachable — the editor showed a raw absolute path even
  though the token written to the `.inp` was relative. The anchor is now carried
  on the timeseries registry and follows the project through a Save As.

- **Per-region mesh area bounds were silently ignored.** Triangle honors
  `[2D] REGION` area bounds only when its `vararea` flag is set, and that flag
  is set only by a bare `a` switch — but the generator emitted the numeric
  `a<maxArea>` form whenever a uniform cap was configured, which suppressed it.
  Region bounds now take effect when the refinement size function is installed
  (minimum cell size enabled), and are clamped up to the refinement floor so a
  region cannot request cells below the configured minimum. Projects that set
  both a uniform max area and per-subcatchment region areas may see a higher
  cell count than before, because the region bounds are now applied.

- **Attribute tracks under the profile plot.** The profile plot dialog gains a
  collapsible pane of stacked mini-charts ("tracks"), one per selected result
  attribute — node depth, head, volume, lateral/total inflow, overflow; link
  flow, depth, velocity, volume, capacity — each with its own y-axis, plotted
  along the path and sharing the profile's x-axis: zooming or panning either
  pane moves both, column-for-column. Tracks animate with the simulation clock
  and show a min/max envelope band for the primary source; overlaid comparison
  sources are tinted with their scenario color. Pick attributes from the new
  "Tracks" toolbar menu; style pens, track height, titles and envelopes from
  the new Attribute Tracks tab in Display Options. The pane collapses by
  dragging the splitter, via the toolbar toggle, or automatically when no
  attribute is selected — and remembers its state.

- **Window menu lists open dialogs, plus "Reset Window Positions".** Modeless
  dialogs (plots, editors, options panels) are ordinary top-level windows that
  can be dragged onto any monitor, so on macOS they could become genuinely
  unreachable — a natively-stacked dialog does not appear in Mission Control.
  The Window menu now lists every open dialog, most recently used first, and
  selecting one moves it back onto a connected screen *before* raising it.
  **Reset Window Positions** discards all saved window geometry and gathers the
  main window and every open dialog onto the current screen; layout state that
  is not position data (splitter sizes, header widths, dock/toolbar
  arrangement) is preserved.
- **Opt-in pure-Qt dialog stacking.** Set `OPENSWMM_DIALOG_STACKING=qt` (or the
  `Window/DialogStacking` preference) to keep dialogs above the main window by
  re-raising them on activation instead of attaching them as native macOS child
  windows. Dialogs are then fully independent windows that cannot be dragged
  off-screen by the window they were attached to. Defaults to the previous
  native behavior on macOS.

### Fixed

- **Moving one plot dialog no longer moves another.** Opening a time-series
  plot from a profile plot glued the two windows together: on macOS every
  modeless dialog was attached as an AppKit child window of its Qt parent, and
  child windows move rigidly with their parent. Dialogs are now attached to the
  nearest ordinary window instead, skipping any dialog in the parent chain, so
  windows that are parented to each other for lifetime reasons — the profile
  overlay plot, and the Display Options dialogs of the profile, mesh-profile and
  raster-profile plots — move independently again.
- **Windows can no longer be restored off-screen.** Saved geometry was accepted
  whenever its center point landed on any connected screen, which still allowed
  a window restored from a larger display to be too big for the current one, or
  to have its title bar — the only drag handle — tucked under the menu bar. The
  restore now picks the screen the window most overlaps, shrinks it to fit, and
  guarantees a grabbable portion stays visible. The main window is clamped this
  way too; previously its geometry was restored with no validation at all.
- **Time-series plots opened from the map no longer hijack the profile plot's
  overlay.** A recursive child lookup matched the profile-parented overlay
  dialog, because the profile plot is itself a descendant of the main window.
  The two dialogs also shared one saved-geometry key and so fought over their
  position; the overlay now stores its own (existing saved positions for it are
  reset once).

- **Zoomable, pannable section diagrams.** Every section/profile/LID diagram
  now supports scroll-to-zoom about the cursor, middle-button drag to pan, and
  middle double-click to zoom to extents. Zoom scales the geometry only —
  labels keep their point size, so zooming spreads the drawing out from under
  crowded dimension text rather than magnifying the crowding. The view is
  preserved while values are edited and reset when the subject changes.
- **Illustrated LID layer diagrams.** LID controls are drawn with material
  patterns (stippled planting media, open gravel outlines, angular base-course
  aggregate, paver joints, drainage-mat lattice, hatched native soil), planting
  appropriate to the type (shrubs for bioretention and rain gardens, turf for
  green roofs and swales), ponded water to the berm, a perforated underdrain
  drawn in section at its offset, and inflow/infiltration arrows. Each of the
  eight types also gets its own illustration — a rain barrel with lid and roof
  leader, a green roof with deck and parapets, a paved surface for permeable
  pavement, a trapezoidal channel for a vegetative swale, a geotextile wrap for
  an infiltration trench, and a disconnected downspout for rooftop
  disconnection — so the type is legible at a glance rather than only from the
  combo box.

- **Section View dock + engine-accurate cross-section drawings (Slice SP).**
  New dockable **Section View** panel (View ▸ Panels ▸ Section View, tabbed
  behind the Property Browser) draws the selected object as a vector diagram
  with labeled dimensions and leader lines: links get a true-shape
  cross-section (full depth, max width, invert/crown elevations, A/R/W
  readout) and a longitudinal profile (both structures, ground line, barrel at
  its real offsets, length + slope); nodes get a manhole profile with every
  connecting pipe drawn at its own invert offset, plus a plan-view compass
  inset of link headings. The same drawing now backs a live preview pane in
  the **cross-section editor** and a per-type layer-stack diagram in the
  **LID control editor**. Geometry is sampled from the engine's
  `swmm_xsect_*` API (`swmm_xsect_width_of_depth_array`), which the GUI had
  never consumed, so the drawing is the geometry the solver uses rather than
  an approximation — and the 26 hand-drawn `*_xsect.svg` shape thumbnails are
  replaced by procedurally rendered, theme-aware icons from that same code.
  Street cross-sections are drawn at full fidelity from the engine's
  `[STREETS]` table, so they render while the model is still being edited;
  irregular (transect) and custom sections render in the cross-section editor
  at any time and in the dock once the model has been validated or run.
- **Five cross-section shapes surfaced.** `BASKETHANDLE`, `SEMICIRCULAR`,
  `FORCE_MAIN`, `CUSTOM` and `DUMMY` are now in the shared shape/geom table
  (`xsectshapegeom.h`), so they appear in the shape picker, the Property
  Browser and the Attribute Table. `CUSTOM` is withheld from the picker until
  a shape-curve picker exists (its geom2 is a curve index).

### Changed

- **Model toolbar `Draw` group split** into *Subcatchments*, *Rain Gages* and
  *Annotation*; the Data Objects menu lists *Streets* and *Inlets* after
  *Transects*; `inlet.svg` redrawn (curb + grate) and `inlet_junction.svg`
  added.

- **Profiles no longer exaggerate slope to fill the pane.** The link profile
  used independent axis scaling stretched to fill the drawing area, which tied
  the vertical exaggeration to the pane's aspect ratio — the same 0.25 % pipe
  read as ~1.3 % in a short dock and ~2.7 % in a tall one, with nothing on the
  drawing to say so. The exaggeration is now derived from the model's own
  proportions — a reach naturally 27:1 long-to-deep, drawn towards a 6:1
  target, asks for 4.4x and snaps down to 4x — so it is identical at every
  dock size. It caps at 10:1 and the achieved V:H is stated on the drawing. A
  short or steep reach comes out at true scale with no distortion at all. The Section View dock gains a **V:H** selector (Auto, 1:1,
  2:1, 5:1, 10:1, 20:1, 50:1) for an explicit choice.
- **Section outlines are sampled on a cosine-spaced depth ladder** instead of a
  uniform one, at a higher default density (240 intervals). Width changes
  fastest at the invert and the crown, so a uniform ladder put the fewest
  points where curvature is highest and left circular and egg-shaped pipes
  visibly faceted top and bottom.

### Fixed

- **Welcome screen painted in the wrong theme, and model tabs floated over
  it as small framed windows.** Three separate causes, all landing on the
  welcome tab.

  `QMdiArea` snapshots its backdrop brush once in its constructor and has
  no `PaletteChange` handling, so the theme installed after the main window
  was built never reached it — and `welcomeWidget`, a plain `QWidget` that
  paints no background of its own, showed that stale brush across the whole
  tab.

  That same transparency is why a model tab appeared *over* the welcome
  screen after welcome → model → welcome. In `TabbedView` `QMdiArea` never
  hides the outgoing sub-window: `_q_deactivateAllWindows` only calls
  `showNormal()` on it and counts on the incoming maximized window to cover
  the viewport. The model therefore stays in the viewport as a 200×150
  framed child, correctly z-ordered *underneath* the welcome — but a
  welcome that paints nothing is not a cover, so the user saw a detached,
  undocked model window through it. `welcomeWidget` now fills with
  `QPalette::Window` (already the `surfaceWindow` token the backdrop uses,
  so the screen looks unchanged, and re-read at every paint so the
  Appearance switch still tracks).

  Finally, Qt hands the maximized state over only from a predecessor that
  is both maximized *and* visible. Hiding the welcome tab in place (startup
  toggle off, or the tab's X) broke that chain and left the next tab in
  Normal state. The two document-open boundaries and the tab-close path now
  maximize the incoming window themselves, which repairs that lifecycle
  edge without making ordinary tab switching anything but a plain switch —
  so a welcome tab the user dismissed stays dismissed.

- **Cross-section editor never showed the transect picker for IRREGULAR
  conduits.** `LinkCompoundEditDialog` compared the shape against a stale
  literal `19`, which is `VERT_ELLIPSE` under the 6.0 `SWMM_XSectShape`
  numbering — `SWMM_XSECT_IRREGULAR` is `21`. Opening the dialog on an
  irregular conduit therefore hid the transect name picker and left the raw
  geom1 index visible. All shape comparisons in that file now use the named
  `SWMM_XSECT_*` / `openswmmvis::kXsect*Id` constants.

- **Bundled Bellinge 2D example with copy-on-open.** The Welcome page's
  Example Projects panel now understands directory-per-example bundles (an
  `.inp` + `.oswp` + data sidecars + optional `example.json` manifest for the
  display name/description) alongside the legacy flat `.inp` examples, and
  ships the Bellinge coupled 1D/2D urban flood model (mesh, 11-year rain
  record, SRTM DEM) under `examples/bellinge_2d/`. At startup the bundled
  payload is seeded into the per-user data dir
  (`QStandardPaths::AppLocalDataLocation/examples`, version-marker fast
  path), and clicking an example always copies it to a user-chosen folder
  before opening — the baseline is never opened in place, so simulation
  results can't overwrite it.
- **Add Basemap ▸ Local File**: local image basemaps (GeoTIFF/PNG/JPEG/BMP)
  with world-file + CRS assignment via GDAL PAM, rendered through the
  existing raster tile pyramid.

### Fixed

- **Object Browser now refreshes when data objects are added, removed, or
  renamed** (time series, curves, patterns, aquifers, …), including staged
  edits not yet flushed to the engine; the mesh-editing toolbar's BC
  time-series/curve combos and coupled-node dropdown refresh likewise.
- **Application settings identity is now set before the main window is
  constructed**, so all settings land in one file. One-time effect: saved
  window layout and recent-file lists from earlier builds reset.

## [6.0.0-alpha.3] — 2026-07-29

Continues the SWMMVis rewrite from `6.0.0-alpha.2`. The bulk of this
cycle is the **Mesh Tiled LOD** effort — moving the 2D mesh layer onto
the scene-graph renderer with a progressive, off-thread load — plus a run
of mesh-generation robustness fixes found on real regional datasets, mesh
persistence across save/reopen, and the first GIS-layer round-tripping.

### Added

- **2D mesh layer on the QSG path, with a progressive off-thread load.** The
  mesh renderer (`SWMM2DMeshQSGRenderer`) is now instantiated at the bottom of
  the scene-graph stack (mesh → 2D results → 1D network), owning the frame
  under the same single-owner rules as the 2D results renderer; a masked mesh,
  or a visible 2D results layer forced onto the CPU, keeps the mesh on the
  `QPainter` fallback so stacking order can never invert.
  `SWMM2DMeshLayer::qsgOwnsRendering()` gates
  `SWMM2DMeshGraphicsItem::paint()` so the two pipelines never double-paint.
  Controlled by preference `Rendering/QsgMeshEnabled` (default on), a
  Preferences → GPU Rendering checkbox, and the `OPENSWMM_QSG_MESH=0` env
  kill-switch. `attachMesh2DLayersAsync` replaces the synchronous 2D-mesh +
  prior-run HDF5 auto-load in `finalizeSingleINPOpen`, moving the `.inp`/`.2dm`
  parse and the scene-geometry build onto a `QtConcurrent` worker (36 s
  combined on the 5M-triangle baseline). A `deferHeavyGeometry` mode then
  splits the build itself: the constructor produces only scene triangles,
  bbox, z-range, vertex dots and the LOD pyramid so the layer joins the canvas
  and renders its coarse levels at once, and
  `finishSceneGeometryAsync()` builds the deduplicated wireframe edges,
  spatial culling grids, vertex adjacency and boundary-condition slots on a
  worker, swapping them in on the GUI thread under a revision check against
  mid-build CRS reprojection. Both renderers force the pyramid until the
  spatial grids exist, then switch on `sceneGeometryReady`. On the
  9.4M-triangle Virginia mesh the terrain now appears at ~43 s (31 s parse +
  12 s display build) instead of ~88 s, with the remaining ~44 s in the
  background.
- **Stage-by-stage load narration in the Message Log.** A long open previously
  showed "Opening …" and then silence. The open chain now reports every stage
  to the Message Log and status bar — loading the 1D network on a background
  thread, "Applied project settings from `<oswp>` (N ms)", "Scanning `<inp>`
  for a 2D mesh …", worker-thread parse counts and timings, scene-geometry /
  spatial-index / LOD-pyramid build times, layer adoption, and a "No 2D mesh
  sections in this model." closure for 1D-only models — mirrored to the
  `openswmm.load.mesh` logging category.
- **Per-layer zoom thresholds for the mesh wireframe and vertex dots.** The
  wireframe and vertex markers now appear automatically once cells project
  large enough on screen and stay hidden at far zoom, where they are sub-pixel
  noise. The vertex sublayer defaults visible and the LOD gate — not a hidden
  flag — keeps the far view clean; the `QPainter` fallback gained the same
  projected-cell-area gates the QSG path already applied. Both are per-layer
  configurable via `SWMM2DMeshLayer::edgeZoomMinCellPx` /
  `vertexZoomMinCellPx` (minimum on-screen cell size in pixels, `0` = always
  draw), surfaced as "Show edges at:" / "Show vertices at:" spins in the mesh
  style editor's Display group (range 0–40 px/cell in 0.5 steps) and read by
  the QSG path through `Qsg2DLodInputs::edgeMinCellAreaPx` /
  `markerMinCellAreaPx`. The defaults are edge 3.0 and vertex 6.0 px/cell
  (9 px² and 36 px² of projected cell area), and all three LOD buckets — Far
  included — apply the same threshold gate, so the documented "0 = always show
  when enabled" contract holds across the whole zoom range while the defaults
  still suppress dense million-scale wireframe when zoomed out. The 2D results
  renderers keep their 200 px² marker default, above the Mid bucket's 160 px²
  ceiling, so the gate is a no-op for them. Verified on a dense 80k-triangle
  grid: zero dark ink at full extent, a clear wireframe at ~10 visible cells,
  a raised threshold suppressing it and a `0` threshold forcing it on.
- **Classification editor for mesh terrain fill and elevation bands.** The mesh
  style editor edits both the terrain fill and the elevation contour bands
  through the shared `ClassificationEditor`, so instead of a high/low color
  pair there is a ramp/band selector with invert, Continuous vs. Classified
  mode, a method choice (equal interval / quantile / natural breaks (Jenks) /
  std-dev / logarithmic / exponential / manual), class count, custom min/max
  range, an "Auto-classify from data" resample button, and an editable
  Lower/Upper/Color/Label bin table. Each editor binds through a
  `SublayerSchemeBinding` around the fill/band style's
  `scheme()`/`setScheme()`, mirroring `swmm2dresultsstylepanel`; the sample
  provider feeds the new `SWMM2DMeshLayer::elevationSamples()` (per-vertex z,
  strided to ≤200k so resample stays responsive on multi-million-vertex
  meshes) and the range provider feeds `zMin()`/`zMax()`. The editor is
  regrouped into Terrain fill (classification), Hillshade, Elevation contour
  lines, and Filled elevation bands; terrain defaults to Continuous, bands to
  Classified.
- **Re-runnable "Remap 1D↔2D" operation, decoupled from mesh generation.**
  Mesh generation now produces geometry only; a separate mapper assigns model
  nodes to it and can be re-run from a toolbar action beside Auto-couple, with
  Add-missing / Re-map-all modes and a summary of vertex/cell/shared/skipped/
  outside counts. `mesh::mapNodesToMesh` claims the nearest coincident vertex
  once, else resolves point-in-triangle over a spatial grid (edge-inclusive,
  lowest index wins), else reports the node unmatched; interior nodes couple to
  their containing cell and several nodes may share one cell, defaulting to
  Cd 0.65 / area 2.0 m². A node already coupled to its own vertex is reported
  skipped rather than also cell-coupled, since two coupling points for one node
  exchange twice. Grid boxes and probes are inflated by the tolerance —
  `MeshSpatialGrid` drops zero-area bboxes on rebuild and rejects zero-area
  query rects, so degenerate point rects index and match nothing. Cell
  couplings round-trip through `MeshResult::cellCouplings`,
  `SWMM2DMeshLayer::applyCellCouplings` (a wholesale swap returning the
  previous rows so an undo command can restore them), `InpMeshWriter`'s CD/AREA
  rows, `InpMeshReader`, and `MeshEngineSync`. Also adds
  `mesh::computeCellAreaStats` (min/max/mean/median) as four rows on the layer
  Metadata tab.
- **Boundary-aware DTM terrain seeding.** Terrain Steiner candidates were
  sampled over the domain bounding box with no awareness of the PSLG, so pixel
  centers landing arbitrarily close to constrained boundary/hole/conduit
  segments (or to mandatory SWMM node vertices) forced slivers that the `-q`
  quality pass then split into clusters of tiny cells hugging the boundary. The
  worker now rejects candidates outside the domain rings, inside a hole ring,
  within a buffer of any constrained segment (segment spatial hash + clamped
  point-to-segment distance), or within the buffer of a mandatory Steiner
  vertex, logging per-category reject counts. The buffer defaults to auto =
  0.5 × effective terrain spacing, exposed as a "Boundary buffer" spin with an
  `(auto)` special value. An optional "Max boundary edge length" control
  splits domain/hole ring edges into equal parts after RDP simplification
  (pure vertex insertion), off by default. The segment hash bins each
  constrained segment in ≤ `bufferDist` chunks, so total insertions are
  O(len/buffer) rather than O((len/buffer)²) for a diagonal segment, with the
  3×3 query unchanged and still exact; the point-in-ring test is a y-banded
  odd-even crossing over all rings, so each candidate visits only edges near
  its scanline (both validated against brute force, 0 mismatches over 50k
  random queries), and a 20M-chunk ceiling makes any future unit slip warn and
  skip only the near-segment rejection instead of running unbounded, with chunk
  counting in `double`/`qint64`. Generation logs `stageMark()` wall times for
  every heavy step (thinning, reprojection, Poisson, each boundary-filter
  phase, Triangle) with chunk/cell/insertion counters, names the running
  sub-stage in the progress text rather than resting on one percentage through
  the heavy stretch, and polls Stop every 64k candidates in the rejection
  loop. On the Bellinge
  subcatchment-union domain the filter takes 62,701 candidates to 37,630
  (24,546 outside, 469 near-segment, 56 near-node).
- **Cancellable, gradable Triangle refinement.** A refinement hook is supplied
  through Triangle's `EXTERNAL_TEST` / `triunsuitable()` extension point, so
  `vendor/triangle/` stays untouched (the symbol is left undefined in
  `triangle_lib` and resolved at the final link). Three capabilities ride on
  it: **cancellation** — refinement was previously uninterruptible, leaving the
  Stop button dead for its whole duration; the hook polls a caller predicate
  and, once canceled, reports every triangle suitable so the bad-triangle
  queue drains and `triangulate()` unwinds through `triangledeinit()`
  (deliberately not a `longjmp`, which would leak the mesh pools — the
  dominant allocation in the pipeline at ~200 B per output vertex), with
  latency bounded by one poll stride; **progress**, which Triangle otherwise
  gives no way to observe; and **a graded size function** — a single global
  `-a<area>` forces one element size everywhere and is the main driver of
  output vertex count on large domains, so `targetAreaAt` lets the caller
  refine only where it matters, superseding `GenerationOptions::maxArea` and
  omitting the global `-a` so the two cannot fight (per-region
  `RegionMarker::maxArea` is unaffected). The hook is stored thread-locally
  behind an RAII guard, since `triunsuitable()` takes no user-data pointer and
  concurrent triangulation must stay correct.
- **Polygons with holes.** A shared `RingPolygon` model in `EditGeometry` with
  a robust interior-point hole seed; GIS vector polygon interior rings render
  as holes through a new `QGraphicsPathItem` (odd-even fill); and 2D mesh
  generation seeds hole regions with a guaranteed-interior point instead of the
  vertex centroid, which could fall outside a non-convex ring and fail to carve
  the hole.
- **Loaded GIS raster and vector layers persist in the project.** Saving now
  records GDAL raster and OGR vector (shapefile, GeoPackage, …) data layers in
  the `.oswp` under a new `gisLayers` array, keyed by source path relative to
  the `.oswp` plus name/visibility/opacity (and the OGR sublayer name for
  vectors); on load they reopen through the same async GDAL/OGR path as
  File → Add Layer and re-add themselves to the canvas on completion,
  mirroring the existing basemap serialize/deserialize. Known gaps: GIS-layer
  symbology is not yet persisted, z-order among GIS layers may differ after an
  async reopen, and WCS/tile-pyramid layers are not covered.
- **Attribute Table support for externally loaded GIS feature layers.** The
  Attribute Table was bound only to the SWMM model plus CSV/TSV tabular
  layers, so imported OGR feature layers (Shapefile/GeoPackage/GeoJSON) had no
  attribute view. A read-only `GISVectorAttributeTableModel` caches a layer's
  fields and features, feature layers are listed in the category dropdown as
  "Features: `<name>`", and the existing source-multiplexing path is reused;
  the delete action no-ops on a non-SWMM source.
- **Feature layer → SWMM objects import dialog.** Tools → Import Feature
  Layer… converts GIS vector features into SWMM objects: points →
  junctions/outfalls/storage/dividers/rain gages, polylines →
  conduits/pumps/orifices/weirs/outlets. Column→attribute mapping with a
  required unique-ID column and JSON presets, three combinable link-endpoint
  strategies (from/to columns, spatial snap, auto-create junctions), a
  skip-or-update conflict policy with independent attribute and geometry
  toggles, a worker-thread dry-run preview, and the whole import as a single
  undo macro (`SetAdapterPropertiesCommand` routes attribute writes through the
  `SWMM*PropertyAdapter` `Q_PROPERTY` system). The planning core
  (`importplanning`) is Qt-Core-only.
- **Delete from the Object Browser and the Attribute Table.** The Object
  Browser context menu gains "Delete…": spatial leaves (junction/outfall/
  storage/divider, conduit/pump/orifice/weir/outlet, subcatchment, rain gage)
  route through the existing `DeleteObjectCommand`, so deletion is undoable and
  node deletion cascades its links exactly as on the map; data-object leaves
  (curve, time series, transect) route through a new undoable
  `DeleteDataObjectCommand` that snapshots the provider's full state, removes
  it via its registry, flushes the engine, and restores it on undo. Data types
  with no engine delete API yet (patterns, pollutants, aquifers, snowpacks, LID
  controls, streets, inlets, land uses, hydrograph groups, control rules) show
  a disabled action. The Attribute Table gains the matching path: Delete /
  Backspace or the right-click action over selected rows, behind a
  confirmation dialog, over a dialog-free `AttributeTablePanel::deleteObjects()`
  core plus `categoryIsDeletable()` so the delete path is unit-testable
  without a modal — mirroring how `selectionAsTsv()` is structured.
- **`MINIMUM_STEP` field and a fast-run preset in the Simulation Options
  dialog.** Adds the previously-missing `MINIMUM_STEP` spin box under
  Hydraulics → Solver, plus a one-click "Apply fast preset" button on the
  Performance tab that sets `THREADS=8` and `MINIMUM_STEP=1.0 s` — the
  conservative fast recipe for 1D/2D-coupled models, ~2.6× faster than
  as-shipped with mass balance as good as or better, benchmarked on the
  Bellinge coupled model. The recipe is factored into a testable static
  `fastPresetValues()` locked by a unit test.
- **VFR cell-closure controls on the 2D simulation-options page.** A "Cell
  closure (wetting / drying)" group exposes `CELL_CLOSURE` (Flat | VFR) and
  `FACE_RECONSTRUCTION` (Mean | VFR face) combos plus a `VFR_MIN_WET_FRAC`
  spin box, wired through the existing `swmm_options_get_ext` /
  `set_ext` path so the engine remains the source of truth and save/run
  round-trips through the engine writer. The engine's shipped default is
  FLAT/MEAN — VFR is measurably slower (1.64–3.3× on the engine's inundation
  benchmarks with the analytic Jacobian active) and therefore opt-in for
  shallow-water cases — so the controls hydrate to Flat/Mean on open.
- **Editable rainfall scale factors.** The gage rainfall scale factor and the
  two new per-subcatchment rain/snow scale factors are surfaced in both edit
  surfaces: the Property Browser (adapter `Q_PROPERTY`s with 1.0-safe
  hand-written getters and `> 0` write guards) and the Attribute Table
  (`ColumnSpec` columns with function-pointer setter dispatch). Refs #95.
- **Degree-day snow columns in the RDII decay editor.** Companion to the
  engine's `[RDII_DECAY]` degree-day snow model: the hydrograph editor's
  exponential-decay table grows from 8 to 11 columns with a per-response Snow
  checkbox plus `snow_T` and `snow_ddf` cells that stay grayed until both
  Active and Snow are checked (the existence-is-active convention).
  `applyRdiiDecaySet()` gains defaulted `snowOn`/`snow_T`/`snow_ddf`
  arguments forwarded to the extended `swmm_rdii_decay_set` C API, and readers
  are updated for the extended `swmm_rdii_decay_get` signature.
- **Friendly default name for new untitled projects.** File → New named the
  instance from a temp file called `swmmvis-untitled-<GUID>.inp`, so the layer
  tree showed a long GUID. The temp `.inp` is now `untitled_swmm_instance.inp`
  (its base name becomes the instance's display name), with a numeric `_N`
  qualifier added only when that name is already taken by an open instance or a
  lingering temp file.
- **Startup and snapshot environment hooks.** `SWMMVIS_OPEN_ON_STARTUP=<path.inp>`
  opens a model at launch with no UI interaction;
  `SWMMVIS_STARTUP_SNAPSHOT=<path.png>` zooms to full extent once the mesh lands
  and grabs the main window (canvas plus Message Log dock), with
  `SWMMVIS_STARTUP_SNAPSHOT_ZOOM=<factor>` to zoom into the mesh center first;
  and `SWMMVIS_SNAPSHOT_MESHSTYLE` / `SWMMVIS_SNAPSHOT_SIMOPTS` grab the
  mesh-style and Simulation Options dialogs. Added to make scene-graph rendering
  verifiable without screen-recording permission, since the offscreen QPA cannot
  read back scene-graph pixels — but usable for any scripted capture.

### Changed

- **Mesh Symbology tabs de-duplicated.** The mesh Symbology editor showed two
  overlapping surfaces: the "Mesh / TIN" tab (`MeshHillshadeEditor`, with the
  `ClassificationScheme`-based color-band editors) and a "Sublayers" tab whose
  `SymbolStyleAdapter` grids re-exposed the same fill, contour bands and
  contour lines through a flat low/high color model. That model cannot
  represent a scheme, so it duplicated fill/line editing and — for contour
  bands, sharing one `ContourBandStyle` scheme — fought the Mesh/TIN editor
  last-writer-wins. `SWMM2DMeshLayer::styleSubjects()` no longer exposes the
  fill, contour-band or contour-line sublayers; those are edited solely by the
  Mesh/TIN classification editors, so the color band, scale and sampling are
  applied one way across the QSG and `QPainter` paths. The Sublayers section
  now carries only Mesh edges and Mesh vertices, and the three controls that
  lived only in the removed adapters — "Show elevation labels" (isolines),
  "Smooth band boundaries" (bands), and a terrain "Fill opacity" spin — move
  into `MeshHillshadeEditor`, wired through `IsolineStyle::setLabels`,
  `ContourBandStyle::setSmoothBands` and `MeshFillSublayer::setOpacity`.
- **Simulation Options uses a list sidebar; Labels tab and mesh dialog
  scroll.** The wide `QTabWidget` in Simulation Options is replaced by a
  settings-style `QListWidget` sidebar plus `QStackedWidget`, mirroring
  `PreferencesDialog`: each `build*Tab()` now returns its page and
  `addCategory()` registers the sidebar row and wraps the page in a scroll
  area. The 2D-module toggle grays the "2D Surface Routing" list row rather
  than a tab, since `QStackedWidget` has no per-page enabled state; the Files
  page keeps its inner sub-tabs, and `readFromEngine`/`writeToEngine`/
  `onApply`/`onAccept` and all validation are unchanged. Layer Properties →
  Labels wraps its `LabelsTab` in the shared
  `OpenSWMM::Ui::wrapInScrollArea` helper (as the Symbology tab already did),
  so the stacked group boxes scroll vertically instead of squeezing, with a
  readable minimum width so combos and spins keep their size. The Generate 2D
  Mesh dialog wraps each tab page (Sources/Quality/Hydraulics) in a scroll
  area and lowers its default to `resize(540, 560)` with a 420 px minimum
  height, keeping the footer (output path, progress, buttons) outside the tabs
  and always visible, so the dialog no longer opens taller than the screen to
  fit its longest page.
- **Bed-elevation contours render at every zoom level.** The QSG mesh renderer
  gated the isoline pass on `lod.drawContours`, which the LOD policy sets false
  in the Far bucket, so contours vanished when zoomed out; the `QPainter`
  fallback never gated them. The marching-triangles output is zoom-invariant,
  cached and culled to the coverage rect, so drawing it at Far is cheap. The
  LOD gate is removed — contours follow the user's `showContours` toggle
  alone, matching the `QPainter` path.
- **2D depth now defaults to the smooth per-vertex fill** instead of
  marching-squares contour bands, which read as discrete steps with thin
  seam/gap artifacts between band polygons. Bands and flat cell fill remain
  available from the layer tree.
- **Mesh-generation defaults retuned.** Triangle's default minimum angle drops
  from 33° to 26°: 33° sat at the very top of the range the tooltip itself
  calls reliable, immediately below the non-termination cliff, refinement cost
  climbs steeply past ~28°, and 33° routinely yielded several times the
  vertices of 26° with no practical gain for 2D routing.
  Junctions-as-Steiner-points now defaults **off** — forcing a vertex at every
  node shreds mesh quality around node clusters that are close for
  non-physical reasons (weir/orifice/pump endpoints) — and the PSLG
  checkboxes are regrouped under "1D geometry influence (optional)". The
  boundary-filter normal-dot threshold default moves from 1.0 to 0.6.
- **Mesh overview bake raised from 15k to 60k cells** (~5 px instead of ~10 px
  blocks at full-screen zoom-to-extent), with a new
  `SWMM2DMeshLayer::rebuildOverviewAsync()` that rebuilds the pyramid on a
  worker behind `overviewBuildStarted`/`Finished` signals, wired to a busy
  bar, status message and Message Log lines at mesh adoption (mirroring the
  raster `.ovr` UX), plus a "Rebuild pyramid" button on the layer-properties
  Metadata tab, disabled while a build is in flight. On a 204k-triangle mesh
  the background bake is identical to the load-time bake.
- **DTM thinning now performs its configured number of passes.** Fixing the
  single-pass defect below changes output: the dialog's default of 3 passes
  now performs three real passes, so meshes are thinned harder than before and
  the threshold/iteration defaults may want re-tuning.
- **Layer tree fills the dock width.** The Name column stretches so the tree
  always occupies the full width of the dock and tracks dock resizes, while
  the Opacity column stays Interactive at a fixed 60 px default so it is never
  pinned by the stretch (`stretchLastSection` stays off).
- **Copyright holder on the GPL v3 notice changed** from "Caleb Buahin" to
  "HydroCouple".
- **`examples/demo_road_culvert` retuned for conveyance and run time.** The
  original layout (Ø0.15 m culvert over 500 m at zero slope, coupling
  AREA 0.4 m²) could convey only ~0.003 m³/s: roughly 17 ML drained into the
  coupled junctions, could not pass, and flooded straight back onto the mesh,
  so no downstream discharge ever appeared and the drain/spill churn dominated
  the run time. The culvert is now Ø0.6 m over just the 60 m road crossing, the
  exchange AREA is matched to the barrel cross-section (0.283 m²), the
  downstream end is a free outfall, the embankment widens to X = 500 ± 10 m,
  and the model runs on a 10 m mesh (101 × 11 vertices, 2000 triangles) with
  `THREADS 4`, `FLUX_DH_EPS 0.01` and `MAX_TIMESTEP 10`. Together with the
  engine's smoothed coupling-volume delivery — spread over the
  `COUPLING_WINDOW` instead of a single-routing-step pulse — the upstream pond
  now genuinely drains through the barrel and discharges visibly on the lee
  side.

### Fixed

- **OpenGL truncated any scene-graph node holding more than ~65k vertices.**
  Qt's batch renderer addresses batched vertices with 16-bit indices, so a
  single `QSGGeometryNode` above the cap wraps those indices and draws garbage
  triangles spanning unrelated primitives. On the mesh renderer — and OpenGL
  is the RHI `main.cpp` forces on macOS — a row-ordered mesh drew only its
  first ~21k triangles, reading as "the mesh shows only a sliver of the top
  end", with partial batches producing far-point "crystal" triangles; Metal
  tolerates giant nodes, which is why the offscreen harness never reproduced
  it. All mesh QSG uploads now split into ≤ 65,532-vertex chunks that spill
  into child geometry nodes (`uploadVertsChunked`), with flat-color passes
  propagating color edits to their overflow chunks. The 2D **results**
  renderer had the same unguarded uploads — its edge, isoline, band, cell-fill,
  velocity and highlight passes all wrapped as soon as they crossed the cap,
  which on a real mesh is immediately — and now shares the chunked path; the
  indexed smooth fill was immune (its `UnsignedIntType` index buffer makes the
  batch renderer refuse to merge it), which is why the artifact appeared in the
  edges and contours but not there, and it gains a `pruneOverflowChildren()`
  call because the indexed and expanded paths do alternate at runtime.
  65,532 is the largest value below 2¹⁶−1 divisible by both 3 (bare triangles)
  and 6 (thick-segment quads), so a chunk boundary never splits a primitive.
  Verified with an in-process canvas snapshot of the 9.4M-triangle Virginia
  mesh at zoom-to-extent rendering its complete footprint on GL.
- **Mesh QSG colors were uploaded straight-alpha into a premultiplied
  material.** `QSGVertexColorMaterial` samples vertex colors as premultiplied
  alpha, but the mesh fill, iso-band and vertex-marker passes uploaded
  straight-alpha colors at fill alpha 160. On composite the colors clamped
  toward saturation — ochre → pure yellow, hillshaded tan → salmon pink, and
  the off-white high-terrain ramp stops → background white, which read as the
  mesh being truncated at far zoom. All `ColoredPoint2D` writes now
  premultiply, with the cache keeping straight-alpha RGB so opacity edits stay
  cache-friendly; screenshots at all three zooms are now visually identical
  between the QSG and `QPainter` pipelines. (The 2D results renderer shares the
  straight-alpha pattern and still warrants the same audit.)
- **QML types were registered too late, silently disabling every GPU
  renderer.** `qmlRegisterType` calls now run *before* the application object
  is constructed in `main()`: `SWMMVisApplication`'s constructor builds the
  main window and pumps events for the splash screen, so anything queued
  during construction could create a `MapCanvas` before the OpenSWMM QML
  module existed — `swmmlayer.qml` failed with "module is not installed" and
  every GPU renderer fell back to the CPU painters for the whole session
  (10-second paints on the 9.4M mesh).
- **Far-zoom mesh rendering.** Three separate defects made the QSG mesh look
  blocky or truncated where the CPU painter did not. The QSG fill blended
  hillshade by `hillshadeStrength` (0.3 default) on top of a formula that
  already consumes strength through `zExaggeration`, drawing only ~30% of the
  `QPainter` relief; it is now exact `colour * lit`, identical to
  `SWMM2DMeshGraphicsItem::paint()`. At Far LOD the QSG drew only the coarse
  quad-bake overview, giving blocky fill and a cell-quantized mesh boundary;
  the fill pass now overlays real cells ≥ ~16 px² largest-first via
  `m_trisBySizeDesc`, coverage-rect culled, matching the CPU painter's LOD
  pass. And the Far-bucket threshold itself was misaligned — the QSG switched
  to the overview below 8 px² mean cell area while the `QPainter` fallback
  switches at span < 2 px (= 4 px²), so a whole zoom band rendered blocky
  overview where the CPU path already drew native cells;
  `Qsg2DLodInputs::farMaxCellAreaPx` (default 8, preserving results-renderer
  behavior) lets the mesh renderer set 4.
- **Mesh style controls that edited the wrong thing, or nothing.** Terrain fill
  color is driven by the FILL sublayer's classification scheme — the only ramp
  previously reachable from the mesh style editor edited the contour-**band**
  scheme, and bands are off by default, which is the reported "applying a color
  scale does not get applied to the shaded relief". The `QPainter` fill now
  honors the fill scheme, flat color and ramp inversion via the same
  `schemeDrivesColor` decision as the
  QSG fill, instead of hardcoding the legacy ramp. `hillshadeMinLit` (the
  shadow floor) was a `thread_local` namespace global, so GUI edits were
  invisible to the scene-graph thread and all mesh layers shared one value; it
  is now a per-layer member. The inert "attribute" field is hidden in the
  sublayer style dialog for mesh sublayers, since terrain always classifies by
  bed elevation. `MapCanvas::onLayerRepaintRequested` also invalidates the
  cached QSG frame for `SWMM2DMeshLayer` senders, so style and selection edits
  no longer show a stale frame.
- **Cross-section shape picker wrote the wrong shape for every code from 8
  up.** `kXsectShapes` is the single source of truth for the compound editor,
  the Property Browser and the Attribute Table, and is fed straight to
  `swmm_link_set_xsect`, but it spelled its engine ids as bare integers copied
  from the pre-6.0 `SWMM_XSectShape` enum. Picking EGGSHAPED wrote a
  baskethandle; picking IRREGULAR wrote a vertical ellipse; only 0–7 and STREET
  landed on the chosen shape. The ids are now the `SWMM_XSECT_*` constants
  themselves so the table cannot drift from the engine again, with row order
  still following the legacy SWMM-GUI presentation order. Two further copies
  of the shape-name list — one in the Attribute Table, one in the Property
  Browser, both numbered 0..19 and both mislabeling everything from 8 up — are
  replaced by a shared `xsectShapeName()`, which returns empty rather than
  falling back to CIRCULAR, so a display path renders UNKNOWN instead of
  confidently naming the wrong shape. Requires the matching engine
  renumbering.
- **Mesh generation could appear to hang indefinitely on large domains**, sitting
  at around 37% with the Stop button unresponsive. Not an infinite loop —
  unbounded work, from the grid-step unit slip below compounded by the segment
  spatial hash's insertion cost. Progress text now names the sub-stage instead of
  parking on a percentage, `stageMark()` logs wall time for every heavy step
  (thinning, reprojection, Poisson, each boundary-filter phase, Triangle) with
  chunk/cell/insertion counters, a 20M-chunk ceiling warns and skips the
  near-segment rejection rather than grinding, and the rejection loop checks for
  cancellation every 64k candidates — Stop was previously dead through the
  longest stretch of the pipeline.
- **The DTM grid step was consumed as a mesh-CRS distance.** `gStep` comes from
  the DTM's pixel size and is therefore a DTM-CRS quantity, but every consumer
  below it — the Poisson-disk terrain filter and the boundary-buffer auto
  formula — measures distances in **mesh** CRS units. With a geographic DTM
  (Bellinge: 1 arc-second = 0.000278°) against a projected mesh (EPSG:25832,
  meters) the Poisson filter was applying a 0.000278 spacing threshold to meter
  coordinates and so rejected nothing at all, and the auto boundary buffer came
  out as 0.5 × 0.000278 = 0.14 mm instead of ~12 m — which, since the segment
  hash chunks each edge to buffer length, sent the ~205 km of
  subcatchment-union boundary (7331 edges) to ~1.5 × 10⁹ chunks at ~9 hash
  insertions each: not an infinite loop, just unbounded work plus OOM. A new
  `gStepMesh` converts one grid step at the domain center through the existing
  DTM→mesh transform, using the mean of the two axis steps since a geographic
  pixel is anisotropic once projected (17.6 m E-W vs. 30.9 m N-S here), and
  `effSpacing` derives from it. On that domain the CRS-correct 12.13 m buffer
  gives 21,336 chunks, a segment hash that returns in 66 ms and a full pipeline
  of 1024 ms.
- **Natural-neighbor vertex elevation crashed the whole mesh pipeline.**
  `NaturalNeighbourInterpolator::build()` passed the switch string `"znQN"` to
  Triangle. Per `triangle.h` the `N` switch leaves `out->pointlist`
  *uninitialized* rather than allocating it, so the copy loop dereferenced NULL
  and segfaulted; the switch was there on a misreading of `N` as "no node
  markers" (that is `B`, for boundary markers, which this code never reads).
  The failure signature was inverted — every degenerate seed set (empty,
  < 3 unique, collinear, NaN coordinates, count mismatch) returned cleanly
  because those paths return before the bad line, while every *valid* seed set
  crashed — observed as a no-DTM mesh run dying in `runMeshPipeline` with
  `EXC_BAD_ACCESS` at `0x0`. Consequence: natural-neighbor vertex elevation
  had never actually produced a value in this pipeline; runs either fell back
  to IDW or died. `meshgenerator.cpp` uses `"pzeA…"` and was never affected.
- **DTM thinning: three defects and a scaling limit.** Iterative decimation
  only ever ran a single pass — every active pixel starts with `inScore == 1`
  and the rescore-enqueue test is `active[ni] && !inScore[ni]`, which can
  therefore never fire, so `nextScore` came back empty and the loop exited
  after iteration 0 regardless of `maxIterations`; `inScore` is now retired for
  the outgoing list each pass, and the removal batch is deactivated before the
  neighborhood scan so a removed vertex cannot be enqueued as another removed
  vertex's "active neighbor". The block sampler had no out-of-raster bounds
  test (unlike `sampleAt`) and silently edge-clamped, fabricating elevations
  for grid points beyond the DEM footprint — 8500 of 12,100 values on the test
  raster; it now mirrors `sampleAt` exactly and returns NaN so those points
  become inactive. `generatePoints` read the entire clipped domain bbox in one
  `RasterIO`, allocating a float buffer the size of the raster window, which is
  fatal on a multi-GB DEM; it now processes the grid in horizontal bands,
  reading only the raster strip each band needs, so peak buffer memory is
  bounded by a fixed budget while the `RasterIO` call count stays O(bands)
  rather than O(points) — interpolation is unchanged because bilinear sampling
  only ever touches a 2×2 neighborhood, and `readPixels` gets the same strip
  treatment plus a capped up-front reserve. Finally, grid sizing was
  `int N = cols * rows` with `cols`/`rows` produced by an out-of-range
  `double`→`int` conversion, so the value being range-checked could itself be
  UB; sizing is now done in `double` and `qint64` before narrowing, behind a
  working-set ceiling that counts every simultaneously-live container
  (~46 B/grid point — the previous estimate of 13 counted only a third of
  them).
- **Every DEM sample on a raster's last column with a fractional y was halved
  toward zero.** `RasterIO` fills the bilinear window contiguously in row-major
  order for the region it actually read, and does not honor the
  `{v00, v10, v01, v11}` layout the formula expects — only the 2×2 case
  coincides. For a 1-wide × 2-tall read (last column, interpolating in y) GDAL
  writes the second *row* into the `v10` slot; the old fix-up clobbered it and
  then copied `window[2]`, a slot `RasterIO` never wrote and still zero from
  the initializer, so `v01 = v11 = 0` and the sample collapsed to
  `v00 × (1 − dy)` — 29.5 instead of 54.0 on the ramp fixture.
- **A freshly generated 2D mesh no longer disappears on save/reopen.** Three
  linked defects along the mesh persistence path. On generation completion the
  dialog only deactivated existing mesh layers and always added a new one, so
  regenerating at an existing path left a stale `SWMM2DMeshLayer` on the canvas
  — and because the save path pushes every mesh layer into the engine, the old
  mesh could win and reappear on reopen; any existing mesh layer whose source
  path matches the new output path is now removed (absolute-path compare)
  before the new layer is added, and generating an external mesh over an
  existing output path warns first. On save, the engine serializes its
  *in-memory* 2D mesh — still the mesh loaded at open, since there is no engine
  mesh-replace API — so a freshly generated external mesh was lost and the old
  one reappeared; the external `.2dm` is now snapshotted *before*
  `swmm_model_write` and restored *after*, then the just-written `.inp` is
  re-pointed at it via `InpMeshWriter::writeMeshFileRef()`, stripping any stale
  inline `[2D_*]` the engine emitted — robust whether the engine clobbers the
  `.2dm` or writes stale inline. That retarget is gated on the reader's
  authoritative `isExternal` flag, now carried onto `SWMM2DMeshLayer`, because
  an **inline** mesh's `sourcePath()` is the `.inp` itself: retargeting one
  would write the pre-save snapshot back over the `.inp` the engine had just
  written, strip the inline `[2D_VERTICES]` / `[2D_TRIANGLES]` /
  `[2D_VERTEX_NODE_MAP]` / `[2D_BOUNDARY_CONDITIONS]` sections and append a
  `[2D_MESH_FILE]` reference pointing at the `.inp` itself, so on reopen the
  mesh would resolve to a file with no vertices and the 2D domain would be
  empty — `examples/demo_road_culvert` 3135 lines short, running in under a
  second with all-zero flows and producing a 1 kB header-only `.2d.h5`, against
  0.236/0.523/0.639 CMS, 113,405 steps and 65 MB of 2D state when it is intact.
  Inline projects therefore keep the engine's own output; they still need an
  engine-side mesh-replace API. Separately, `InpMeshReader` now resolves
  TAG-form first tokens in
  `[2D_VERTEX_NODE_MAP]` — the writer prefers tags, so GUI-written vertex maps
  never round-tripped.
- **2D depth color scale is anchored to the run's global peak.** `max_depth_`
  is now seeded from a scan over every frame at load, mirroring the existing
  velocity seed, so the true peak depth maps to the top of the ramp from the
  first frame. Previously it only grew as frames were visited, so the deepest
  water never reached the maximum color until the user scrubbed onto the exact
  peak frame.
- **2D rendering now consumes the engine's wet-masked signed vertex depth
  field.** The layer previously rendered the solver's vertex-*head* field
  (`Mesh2_node_head` / `swmm_2d_vertex_get_heads_bulk`), whose stencil blends
  dry-cell bed elevations into shoreline vertices — water surfaces climbed
  adverse slopes and bed steps with no driving head — and the
  `max(0, head − z)` conversion destroyed the signed sub-cell shoreline
  signal. `Mesh2DH5Reader` gains `readVertexSignedDepthsAt()`
  (`/Mesh2_node_depth`, with a probe-once presence cache); `SimulationRunner`
  calls `swmm_2d_vertex_get_render_depths_bulk` per tick into a new
  `twoDVertexDepthsAvailable` signal, replacing the heads signal, and
  `EngineMesh2DSource` stores the signed floats unclamped;
  `applyCurrentDepths_` keeps negative source vertex depths (the sub-cell
  shoreline intercept) and sanitizes only non-finite values. Legacy
  `Mesh2_node_head` is no longer consumed for rendering, and older files fall
  back to the GUI-side reconstruction — whose per-cell η now comes from the
  planar-bed stage-storage inversion (`cellEtaFromMeanDepth`, mirroring the
  engine closure) instead of `z_c + h`, which overstated η on partially wet
  step-spanning cells, with a flat-closure fallback for bad indices or nodata
  z.
- **Animation slider range and scrub lag.** The global slider anchored
  normalized 0.0 at `START_DATE` while data frames begin at period 0's report
  time (`reportStart + reportStep`), leaving a dead zone at the left of the
  track whenever `REPORT_START != START_DATE`, plus an off-by-one in
  `periodIndexForDateTime`; a new
  `SWMMResultsLayer::reportedStartDateTime()` (period 0's time) now anchors
  `driverStartTime()` and the period-index grid. Scrubbing also ran the full
  synchronous data path per drag pixel, and each seek was amplified roughly 8×
  by `dispatchAnimationTick` invalidating every dynamic sublayer (a redundant
  `fetchResultsForStep` per sublayer plus Structural escalation to a full
  `populateScene` rebuild per tick). `SWMMResultsLayer` now overrides
  `dispatchAnimationTick` for a Values-only restyle with no sublayer
  invalidation (`wireRefresh` keeps Structural for style edits), the
  controller-managed 2D fallback is skipped in the `swmmvis` `currentTime`
  fan-out (it was advanced twice per seek), binary search replaces the O(n)
  nearest-frame scans in `setCurrentSimTime` / `setCurrentSimTimeAsOf`, scrub
  seeks are coalesced through a 40 ms trailing-edge timer, and a new
  `CursorWindowSlider::cursorReleased` seeks exactly on drop.
- **Newly added objects appear immediately.** Node/link/subcatchment/gage adds
  updated the structure-of-arrays but never realigned the batched
  `SWMMLayerItem`'s cached bounding rect or the scene's BSP index, so a new
  object outside the stale bounds was culled from `paint()` until a pan or zoom
  reindexed the scene — the documented `m_batchedItem` contract was never
  honored. `applyNodeAdd` / `applyLinkAdd` / `applyGageAdd` /
  `applySubcatchAdd` now call `m_batchedItem->refreshBoundingRect()`, and those
  paths plus `applyNodeMove` and `applySubcatchVertices` call
  `recomputeExtentFromCaches()` so the cached model extent stays in sync for
  the mesh/zoom gates that read it. On the GPU path the same symptom had a
  second cause: the QSG renderer builds node/link/subcatchment geometry only
  inside its `m_contentDirty` block, driven by `repaintRequested`, and that
  handler absorbs one repaint after a `selectionChanged`
  (`m_selectionPending`) — which could swallow the repaint a newly
  added-and-selected object emits, leaving the object out of GPU geometry until
  an unrelated rebuild and forcing a layer off/on toggle to see e.g. a new
  junction. `SWMMModelLayer::geometryChanged` (emitted on every add, move and
  delete, and exempt from the absorb) is now connected straight to a full
  content rebuild and clears the pending-absorb state.
- **Windows was built with RTTI off and no unwind semantics.** The Windows
  presets set `CMAKE_C_FLAGS` / `CMAKE_CXX_FLAGS` as preset *cache* variables,
  which overwrites CMake's MSVC initializer (`/DWIN32 /D_WINDOWS /GR /EHsc`)
  rather than adding to it. The entire Windows leg was therefore built without
  `/GR` or `/EHsc` while Qt6 and GDAL ship built with both — an ABI mismatch
  across the link, and a plausible root cause for the Windows-only faults
  scattered across the GUI tests with no Linux or macOS equivalent (prior
  Windows build logs should show a flood of MSVC C4530, which is what an absent
  `/EHsc` produces). Both Windows presets restore
  `/DWIN32 /D_WINDOWS /EHsc /GR`, and `/LTCG` is added to the shared, module
  and static linker flags to match `/GL` on the compile side (only
  `CMAKE_EXE_LINKER_FLAGS` carried it). `test_meshgenerator` runs on the
  Windows leg: the suspected native crash inside vendored `triangle.c` is ruled
  out —
  `test_artifacts/meshgen_repro/` ports the input-building half of
  `MeshGenerator::generate()` to Qt-free types against unmodified `triangle.c`
  and runs all 7 cases plus 4000 randomized PSLGs clean under ASan/UBSan at a
  512 KB stack (Windows default is 1 MB), with zero out-of-range output indices
  and zero `triexit()`/`longjmp` hits; the wrapper's `free()` bookkeeping is
  also correct, already declining to free `out.holelist` / `out.regionlist`,
  which Triangle aliases to the input under `-p`.
- **Windows path normalization in `SaveAsPathNormalizer`.** The project-branch
  directory now comes from `QFileInfo::path()` rather than `absolutePath()`,
  which resolved against the process CWD — making a pure string normalizer
  depend on ambient state and, on Windows, mis-resolving a drive-less rooted
  path like `/p/m.inp.oswp` against the *current drive*, returning `D:/p` and
  producing `D:/p/m.inp` instead of `/p/m.inp`. The non-project branch already
  returned its input verbatim, so preserving the caller's directory as given is
  the consistent behavior.
- **Windows/macOS CI and packaging.** Engine and vcpkg DLLs are placed on the
  test PATH and PROJ/GDAL data directories are set for the test targets, so the
  Windows leg can run its suite at all; `QTEST_FUNCTION_TIMEOUT` plus a 60 s
  `ctest --timeout` backstop (a 34× margin over the slowest legitimate test on
  any platform, 1.77 s) name a hang instead of letting the job stall; an
  import-table sweep and probe steps were added as a decisive Windows hang
  diagnostic; 12 hanging Windows GUI tests plus
  `test_ioportabilitynormalizer` are quarantined behind an exclude regex
  (hidden, not fixed, each tracked to re-enable) and the compiler-cache bypass
  is turned off; vcpkg binary caching and its cache-save trap are fixed, with
  the save skipped on an exact hit; the whole job gains a 180-minute ceiling
  with tighter per-step caps *below* it (Build and Package 110, Test 25,
  Install 15, Package 20) so a granular timeout fires first and names the
  offending step rather than the job ceiling killing the run anonymously —
  `windeployqt` and NSIS `makensis`, both reached for the first time now that
  tests are quarantined, being the prime suspects; artifacts are stored
  uncompressed (`.dmg`/`.zip`/`.tar.gz` are already compressed) and uploaded
  per platform (Windows `.exe`, no stray `.dmg`), with `packages/` listed and
  the step failed if empty; macOS bundle signing is fixed and DMG packaging
  retries on an `hdiutil` flake, detaching leftover mounts between attempts;
  and four failing tests (`test_timeseries_editor_dialog`,
  `test_userflags_roundtrip`, `test_userflagsmodel`, `test_rptparser`) are
  repaired.

## [6.0.0-alpha.2] — 2026-07-12

The legacy Delphi `epaswmm5.exe` GUI (last shipped as `v5.2.4`, see
below) is being replaced by **SWMMVis**, a new Qt6/C++ application built
directly on `openswmm.engine`. Work started 2025-04-03 as a bare project
skeleton; substantive features begin with commit `9df607d` (2026-04-28).
An informal "Alpha 1" milestone was reached 2026-05-22 (commit
`55098b6`); everything in this section landed between then and the
`6.0.0-alpha.3` version bump on 2026-07-12.

### Added

- **Geometric storage-unit shapes.** CYLINDRICAL, CONICAL, PARABOLOID and
  PYRAMIDAL storage shapes are editable in the Property Browser and the
  Attribute Table. The `StorageShape` enum extends to the engine's six
  values and `storageShape()` now reads `swmm_node_get_storage_shape`
  instead of inferring TABULAR from `curve >= 0`, which could not
  represent the curve-less geometric shapes; `storageParam1/2/3`
  `Q_PROPERTY`s and attribute-table columns bind to the engine's raw
  L/W/Z through `swmm_node_get/set_storage_geometry`; and
  `storageshapegeom.h` supplies per-shape dimension labels and
  applicability so the generic rows get a shape-specific tooltip and
  graying, mirroring the link `geom1`–`geom4` split. Also fixes a
  bootstrap bug: the engine validates a geometric shape's L/W/Z
  atomically, so a node freshly switched to one (dimensions 0/0/0)
  rejected the Property Browser's one-cell-at-a-time edits and the switch
  never took. Both `setStorageShape` paths (adapter and attribute table)
  now seed a valid unit default when the current dimensions don't
  validate, and keep existing valid dimensions on a re-switch.
- **Toolbar selection ops.** *Invert Selection* now scopes to a single
  SWMM category when the current selection is homogeneous (selecting
  three junctions and inverting yields every *other* junction) and falls
  back to inverting across all eleven categories when the selection is
  mixed; 2D mesh elements and non-spatial data objects pass through
  untouched. *Select Upstream* / *Select Downstream* now propagate
  through subcatchments — an upstream trace pulls in every subcatchment
  draining to a traced node, transitively through subcatchment →
  subcatchment outlets, and a subcatchment seed traces downstream along
  its outlet chain into the pipe network — and replace the selection
  rather than extending it. The selection algebra moved out of
  `SWMMVis` into a headless-testable `SelectionOps` module
  (`src/selection/selectionops.cpp`).
- **Copy in the Attribute Table.** `Ctrl+C` over the Attribute Table
  copies the selected rows as tab-separated text (header line included,
  current sort/column order, hidden columns skipped, query and
  show-selected-only filters honored), pasting straight into Excel or
  Sheets; falls back to every visible row when nothing is selected. The
  same action is on the panel toolbar and the right-click menu. The
  existing `Ctrl+C` binding still copies the map view as an image when
  focus is anywhere else.
- **2D mesh/results rendering: 1M-cell QSG architecture.** A
  rearchitecture of the 2D mesh and results renderers for meshes up to
  ~1M cells: per-sync dirty-domain classification (Geometry/Style/Data/
  Selection/Lod/Transform, so pans are matrix-only and time ticks skip
  static geometry); a hysteresis-damped Far/Mid/Near LOD policy with
  viewport culling; chunk-batched render culling; shared static geometry
  buffers with in-place indexed-fill color/index rewrites per tick;
  `QtConcurrent`-based async band/isoline contouring with a
  generation-guarded double buffer; and an opt-in GPU path
  (`ScalarFillMaterial`, a 256×1 ramp LUT texture, qsb-compiled shaders).
  New `OPENSWMM_RENDER_PERF=1` per-sync/per-pass instrumentation.
- **Tile-pyramid raster rendering.** Large-raster display is now
  O(viewport) instead of O(raster size): background overview-pyramid
  (`.ovr`) generation, a windowed/overview-aware `warpToCanvas` with an
  approximate (gdalwarp-style) reprojection transformer, a fixed-grid
  256px canvas-CRS tile cache with a coarser-tile fallback for missing
  tiles, and parallel tile production (N = min(4, cores) concurrent warps
  on read-only GDAL handles).
- **Non-blocking file I/O across every open path**, with opt-in
  load-phase telemetry (`openswmm.load.*` logging categories) and
  consistent "Opened/Failed to open" status messages: single-`.inp` open
  moves engine-open to a worker thread; `.out` results, raster, and
  vector layers gain the same async-open pattern (vector is two-stage:
  async sublayer enumeration → picker → async per-layer open). West
  Whiteland (103k nodes, Debug): post-parse GUI-thread freeze
  ~1877 ms → ~250 ms.
- **Symbology MVC overhaul.** Single-source-of-truth `SymbolStyle`
  round-tripping (labels, flow arrows), archetype-seeded
  `RendererFactory` as the sole renderer-construction path, graduated
  classification driven from the data layer (Jenks/StdDev/Log/Exp
  binners), contextual symbology (capability-aware, grayed dropdown rows
  with reasons), a canonical `LegendContent` MVC shared by the legend
  overlay/dock/per-class edit commands, and a `PalettedRasterRenderer` +
  hillshade. Removed the abandoned OpenGL renderer.
- **Engine editors:** rain gage, outlet (node/subcatchment),
  infiltration model + per-model parameters, and land-use/groundwater/LID
  compound editors in the Property Browser and Attribute Table; inline
  cross-section `geom1`–`geom4` fields (Property Browser + Attribute
  Table) for conduits/orifices/weirs, with shape-aware
  enable/disable and a right-click "apply to all selected rows" bulk-edit
  action.
- **2D mesh editing.** Per-vertex 1D↔2D coupling Cd/Area editors on the
  mesh toolbar (contextual, multi-select) plus an Auto-couple action that
  matches vertices to SWMM nodes at coincident coordinates; per-triangle
  Manning's n, descriptive vertex/triangle tags, and coupling edits now
  round-trip through the engine into the `.inp`/sidecar (previously
  silently dropped).
- **Climatology dialog** (6 legacy-parity tabs: Temperature, Evaporation,
  Wind, Snow Melt, Areal Depletion, Adjustments) and wiring for
  previously-dead toolbar buttons: Search, Tabular View, Add Delimited
  Data, Summarize Results, Copy/Print map, Invert Selection, Show Mass
  Balance, and real graph-BFS Select Upstream/Downstream with Flow
  Balance/Travel Time over the resulting subnetwork.
- **Polygon (lasso) selection tool** on the map toolbar — draw an
  arbitrary polygon to select every node/link/subcatchment/gage it
  encloses (Shift adds, Ctrl removes).
- **Configurable chart axis number format** (decimals/significant figures
  + a validated custom `printf`-style override), exposed from a per-chart
  "Chart Properties…" entry across the scatter/curve/pattern/time-series/
  hydrograph editors.
- **Terrain-raster longitudinal profile tool**, mirroring the existing
  mesh bed-profile trace but sampling ground elevation from the active
  DEM.
- **Sim-options parity:** process-model checkboxes (Rainfall/Runoff,
  Snowmelt, Groundwater, RDII, Water Quality, Flow Routing) gray out when
  the model has no objects of the class they control, matching the
  legacy Delphi `Doptions.pas` behavior.
- Coupled 1D-2D road-culvert example (`examples/demo_road_culvert`),
  tuned to produce a genuine overtopping event with an alternating-diagonal
  mesh (removes spurious cross-slope drift on a symmetric problem).

### Changed

- **License changed from MIT to GNU GPL v3.**
- **Engine consumption switched to a prebuilt `openswmm.engine` package**
  (`find_package`, replacing the in-tree `FetchContent` build); the GPU
  plugin (OpenMP/BoomerAMG) is now bundled beside the engine on all three
  platforms, with a serial CVODE+AMG fallback when it's absent.
- **Canonical SWMM DateTime converter** (`include/core/swmmdatetime.h`,
  delegating to the engine's own encode/decode primitives): every call
  site (time-series editors/registry, results-layer clocks, the
  `[EVENTS]` editor, the climatology date field, the 2D auto-load anchor)
  moved off at least four independent hand-rolled OLE-Automation-epoch
  implementations, deleting the old `swmmjuliandatetime.h` shim. Fixes a
  minute-truncation bug (`GH #1`, e.g. 00:15 decoding as 00:14) and a
  `QTimeZone::LocalTime` vs. UTC inconsistency (`GH #2`).
- **Typed, per-kind object selection.** Selection, visibility, and rename
  were flat name-keyed sets, so a rain gage and a subcatchment (or any
  two objects) sharing a name bled selection/hidden state and rename
  targeting into each other. Selection is now `{name, kind}`-scoped
  end-to-end (click/rect/polygon select, hit-testing, delete, rename,
  Object Browser check state).
- 2D results selector now drops the "(live)" label and re-arms the
  animation controller against the full HDF5 source when a simulation
  finishes, so play/scrub operate on complete results.

### Fixed

- **Report viewer navigation.** The reported "report viewer truncates the
  `.rpt`" behavior was navigational, not lossy — the viewer holds every
  byte of the raw file, and an offline probe shows 0 dropped characters
  and 0 bad anchors across all sections. Two causes: the block above the
  first `****` rule — engine banner, title/notes and the whole
  WARNING/ERROR list, 15% of a real report — was bookmarked as
  "(untitled)", so the report looked like it began at Element Count; it
  is now "Report Header & Notes", plus a "Warnings & Errors (N)"
  bookmark anchored on the first notice when the block contains any. And
  bookmark clicks used `ensureCursorVisible()`, which scrolls minimally,
  so a downward jump landed the section title on the *bottom* edge of the
  viewport with the body below the fold — indistinguishable from "the
  section has headers but no content"; jumps now scroll the section title
  to the *top* of the viewport by setting the vertical scrollbar to the
  anchor's block number. The viewer is now a `QPlainTextEdit` with a
  line-number gutter: the report renders wholesale with `NoWrap`, so one
  gutter number equals one file line and the last number equals the
  file's line count, making "is anything missing?" answerable at a glance
  against any external editor — and `QPlainTextEdit`'s lazy block layout
  is faster than `QTextEdit` for 11k-line reports.
  `tests/manual/rpt_anchor_probe.py` replicates `RptParser::parse()` plus
  the bookmark construction offline; on `Rich_BC_Baseline_CRST.rpt` it
  verifies 951,304/951,304 characters covered, 28 bookmarks, 0 bad
  anchors.
- `.oswp`-relative layer paths (rain `FILE` gages, mesh sidecars,
  hotstart files) now resolve against the project directory instead of
  the process working directory — previously loaded silently empty
  (e.g. a zero-rainfall Bellinge run with an otherwise normal-looking
  report).
- Live QSG 2D result rendering (velocity glyphs, smooth fills, contours,
  mesh-profile samples) now re-applies the current frame when edge
  geometry/flux/vertex-head packets arrive after the depth packet.
- 2D profile plot: interpolated water surface is now clamped to the
  driving HGL among only the wet vertices of a cell, so it no longer
  climbs an adverse slope above the head available to drive it on
  dry/adverse cells.
- 2D mesh edits (roughness, tags, coupling) are now drained for editing
  before being pushed to the engine, so they persist from the GUI's
  normal OPENED-but-not-initialized state.
- WMS/WMTS `AddBasemapDialog` service-info lifetime converted to RAII
  (`std::unique_ptr`), fixing a CodeQL-flagged use-after-free.
- Real engine load-failure diagnostics surfaced (`swmm_get_last_error_msg`
  instead of a generic numeric-code lookup) — a 2D parse failure
  previously showed as "Out of memory".
- Outlet-connector selection ring (dashed circle at a selected
  subcatchment's outlet) now also draws on the GPU/QSG rendering path,
  not just the CPU painter, so it no longer disappears once 2D results
  are loaded.
- The GUI now bundles the `openswmm-legacy-worker` subprocess (and, on
  macOS, the legacy engine dylib) in its packaged output on all three
  platforms — legacy-engine runs previously failed after the switch to
  the prebuilt-engine package because only the modern engine was
  deployed.
- Windows/macOS/Linux CI and packaging: Ninja generator + `QT_ROOT_DIR` +
  vcpkg baseline for the Windows build (VS 2022→18 runner upgrade broke
  the hard-coded generator); `qtshadertools` install and a hardened
  `FindOpenMP.cmake` for macOS/Kokkos; `libcups2-dev` for Qt6
  PrintSupport on Linux; Doxygen working-directory and AppImage
  icon-filename fixes; CUDA/any-GPU-plugin + SUNDIALS DLL + GDAL/PROJ
  layout fixes for the Windows CPack package; committed several GUI
  source files that were referenced by `CMakeLists.txt` but never
  actually tracked (broke clean CI checkouts).

### Performance

- **Map canvas pan lag.** Profiling showed the canvas pipeline, not tile
  fetching, dominated: an EPSG:3857 canvas fast path replaces the
  per-pixel basemap reprojection with a single affine `drawImage`
  (projected canvases fall back to a thread-pooled per-pixel warp); the
  rendered scene buffer is reused when nothing scene-affecting changed;
  and a mid-drag render tick fills blank margins during a pan instead of
  only after mouse-up. Also fixed a pre-existing tile-cache data race
  (unlocked GUI-thread writes vs. a render-worker read).

## [5.2.4] — 2023-08-03

Last EPA-maintained release of the legacy Delphi GUI (`epaswmm5.exe`),
imported into this repository as the starting baseline. GUI-only notes
below, reconstructed from EPA's official update history
(`epaswmm5_updates.txt`); engine-side changes for the same builds are in
`openswmm.engine/CHANGELOG.md`.

### Fixed

- Flickering of the Study Area Map when panning.
- An Access Violation error editing a Storage Unit polygon's vertices.
- Possibility of the centroid symbol for subcatchments/storage nodes
  landing outside their bounding polygon.
- Max/Full Depth value for orifices/weirs appearing in the wrong column
  of the Summary Results Link Flow table.
- A "Scrollbar property out of range" error after an extremely
  long-duration run.

### Changed

- Re-opening the Welcome Screen from the Help menu and selecting a new
  file now prompts to save the current project first.

## Build 5.2.3 — 2023-02-12

### Fixed

- Failure to load a project's backdrop image when first opened in
  v5.2.2.
- Failure in v5.2.2 to update a Storage Unit's centroid symbol position
  after its vertices were edited.

## Build 5.2.2 — 2022-12-01

### Added

- Storage units can now be drawn as polygons, the same way subcatchments
  are.
- Option to view a backdrop image in grayscale (View | Backdrop menu).

### Changed

- Street Flow Summary table display updated for its additional results.
- The dashed line between an inlet conduit and its receptor node is
  always drawn from the conduit node at the lower invert elevation.

### Removed

- Copy As Data option on the Curves/Time Series/Transects preview plots
  (it didn't work).
- Progress indicator in the program's taskbar icon (caused problems in
  some environments, e.g. Citrix).

## Build 5.2.1 — 2022-08-01

### Added

- "NONE" choice for Normal Flow Criterion on the Dynamic Wave page of the
  Simulation Options dialog.
- Taskbar icon progress indicator while a simulation is running.
- Subcatchment outlines now included when the Study Area Map is exported
  to DXF.

### Changed

- More accurate detection of the number of available cores on the
  Dynamic Wave options dialog.
- Some refactoring for Delphi 10.4 compatibility.

### Fixed

- Welcome Screen behavior when there were no recent projects to display.
- A node-symbol sizing problem on DXF export.
- Issues restoring program state after an Add-In tool returned control.
- An Access Violation message in the Storage Shape editor.

## Build 5.2.0 — 2021-11-01

### Added

- Optional Welcome page.
- Keyboard shortcuts for common menu commands (with a Help menu listing).
- A subset of Summary Results table values viewable as Study Area Map
  themes.
- Relative path name support for files referenced in an input file
  (project portability).
- New dialog forms for Street cross-sections, Inlet structures, an Inlet
  Usage assignment (inlet → street conduit → receiving node), storage
  unit shape data, and Culvert Code selection.
- Type5 pump type in the Pump Curve Editor.
- Pump startup/shutoff depths now copyable to another pump.
- Input file reader strips a leading BOM character.
- Warning message when no data can be read from an opened file.

### Changed

- Map-related speed buttons moved from the main toolbar into a separate
  Map toolbar.
- F1 context-sensitive Help extended to all dialog forms.
- LID Control Editor now accepts void ratios greater than 1 for LID
  storage layers.

### Fixed

- Property Editor not appearing after a multi-monitor session.
- Move Up/Move Down buttons on the Data Browser.
- Problems determining map extents from a SWMM input file.

## Build 5.1.15 — 2020-05-01

### Added

- Mouse-wheel zoom on the Study Area Map.
- Better support for 4K ultra HD monitors (the three main toolbars were
  combined into one to avoid the resulting resizing issues).

### Changed

- Subcatchment Infiltration Dialog and Group Editor dialog updated to
  accept a choice of infiltration method (and its parameters, for
  group assignment).

### Fixed

- Problems with the Graph Options dialog for Statistics Report plots.

## Build 5.1.13 — 2018-05-10

Build 5.1.14 (2020-03-01) had engine-only changes; no GUI Updates were
listed for it.

### Changed

- Property editors and dialog forms updated for the new engine features
  (monthly time patterns for subcatchment properties, LID underdrain
  parameters, LID pollutant removal, surcharge method choice, storage
  unit surcharge depth, weir coefficient curve, control rule time step,
  average-value reporting).

### Fixed

- Cross-Section Editor not recording the chosen number of barrels for
  rectangular conduits.
- A bug in the `GetLinkOutVal` function of `Uoutput.pas`.

## Build 5.1.12 — 2017-03-14

### Added

- `OnChange` event handler on each LID Control Editor data field, to
  record when a value changes.

### Changed

- LID Control Editor now sets Storage Layer Thickness to 0 when a Rain
  Garden is selected.

### Fixed

- Profile Plot Options dialog not updating the main/axis title text
  correctly; downstream offset height of non-conduit links now set to 0
  on the plot.

## Build 5.1.11 — 2016-08-22

### Added

- Events sub-category of simulation options + Event Editor dialog
  (restricts detailed flow routing to specific time periods).
- Run Status dialog now indicates if any warning messages were issued.
- Profile Plot: ground-surface-line visibility toggle (default visible)
  and a thick-line outline option for conduits/ground surface.

### Fixed

- LID Control Editor now shows the Storage layer tab (bottom Seepage
  Rate) when a Rain Garden is selected, fixing a no-infiltration bug.
- A previously uninitialized elapsed-simulation-time variable passed
  between the GUI and engine.

## Build 5.1.10 — 2015-08-05

### Added

- Potential evapotranspiration (PET) added as a system-wide variable
  viewable via graph or table.

### Changed

- Accommodated the new Modified Green-Ampt infiltration option and
  Roadway weir type.
- Improved automatic scaling of plots with constant y-values and of
  profile plots (ground surface line removed from profile plots for
  clarity).
- Link depth-offset-to-elevation-offset conversion now uses the node
  invert elevation rather than `*` for a zero offset.

### Fixed

- Number of Threads dropdown on the Dynamic Wave Options dialog.
- Additional Cross Section Editor bugs remaining from 5.1.008.
- Macro List (Add-In Tools Properties form) insertion into the Working
  Directory edit box.

## Build 5.1.9 — 2015-04-30

### Changed

- Nicer default axis scaling for time series and scatter plots.

### Fixed

- A 5.1.008 regression hiding a conduit's Transect/Shape Curve name in
  the Cross Section Editor.
- User-supplied custom vertical-axis scaling for profile plots not being
  recognized.

## Build 5.1.8 — 2015-04-02

### Added

- Groundwater Summary table in the summary results form.
- Groundwater upper-zone soil moisture and node lateral inflow included
  in the abridged Hot Start file export.
- "Route To" field on the Outfall Node property editor (send outflow to
  a subcatchment).
- Minimum Routing Time Step and Number of Threads options on the Dynamic
  Wave Simulation Options page.
- LID Control Editor updated for Rooftop Disconnection and the Permeable
  Pavement soil layer; Drain Outlet field added to the LID Usage Editor.
- Cross Section Editor: selectable standard size codes/dimensions for
  elliptical and arch pipes.
- Custom Map Legend changes now saved with the project `.ini`.

### Changed

- Restored missing July–December column labels on the Climatology
  Editor's evaporation/wind speed tables.
- Renamed "Surface Water Height (Hsw)" → "Surface Water Depth" and
  "Channel Bottom Height (Hcb)" → "Threshold Water Table Elev." in the
  Groundwater Flow Editor.
- Input file column labels realigned with Users Manual Appendix D.
- Modal dialog message windows now center over their generating form;
  dropdown list box styling updated.

## Build 5.1.7 — 2014-09-15

### Added

- Object Toolbar restored.
- Climatology Editor page for monthly temperature/evaporation/rainfall
  adjustments.
- Weir surcharge-option field on the Weir Property editor.

### Changed

- Default LID storage-layer seepage rate changed.
- Infiltration Editor restored (Green-Ampt storage-unit seepage
  parameters); Groundwater Flow Equation Editor extended for deep
  groundwater flow.

### Fixed

- Project closing without a save prompt when a new style theme was
  selected in Preferences.

## Build 5.1.6 — 2014-05-19

### Fixed

- Options/Climatology dialog components not recording the changed-data
  flag after edits (a Delphi XE2-switch regression).

## Build 5.1.5 — 2014-04-23

### Changed

- Improved Open File Dialog preview-panel appearance.
- Storage-node Ponded Area property made read-only (storage nodes cannot
  pond).

### Fixed

- Help file pop-up topic windows obscured by the main Help window.

## Build 5.1.4 — 2014-04-14

### Fixed

- A refactoring bug ignoring Program Preferences numerical-precision
  changes.
- A 5.1.003 refactoring bug preventing groundwater-aquifer projects from
  running.

## Build 5.1.3 — 2014-04-08

### Fixed

- SWMM not working correctly under non-US Windows regional settings (a
  refactoring bug).
- Group Delete feature not working (a refactoring bug).
- Stay-on-top forms obscuring modal dialogs, a too-narrow Browser panel
  disappearing, and the Help system being unreachable with a modal form
  focused (all Delphi 7 → XE2 switch fallout).

### Changed

- Aquifer Editor form updated for the new upper evaporation pattern
  property.

## Build 5.1.2 — 2014-03-31

### Fixed

- A memory leak copying cells from the grid editor used in various
  dialogs.

### Changed

- Auxiliary-form/map-form creation moved to more appropriate startup
  events; main-form position/size save-and-restore routines revised.

## Build 5.1.1 — 2014-03-24

Large release: ported the entire GUI from Delphi 7 to Delphi XE2.

### Added

- Selectable UI color themes (Program Preferences dialog).
- Time Series Plot selection dialog can plot more than one object/
  variable pair; Graph Options dialog can invert a vertical axis.

### Changed

- "Data" Browser panel renamed to "Project" Browser.
- Object Toolbar eliminated — visual objects are now added the same way
  as non-visual ones, via the Project Browser.
- LID Control and LID Usage editors redesigned for the new LID control
  options.
- Summary results tables moved out of the Status Report into a separate,
  sortable Summary Report.
- `[XSECTIONS]` columns in a saved project file gained a "Culvert Code"
  heading label.

### Fixed

- Hargreaves-equation evaporation option not being saved with the
  project.
- Pollutants no longer listed as theme/graph/table/statistics variables
  when Water Quality analysis is off but pollutants are defined.

## Build 5.0.22 — 2011-04-21

### Added

- New Study Area Map subcatchment theme: percent of area occupied by LID
  controls.

### Changed

- LID Control Editor and LID Group Editor now validate fraction fields
  and total LID area/impervious-area-treated limits.

### Fixed

- Comments on Time Patterns being lost on save/reopen.
- File | Export | Hotstart option not saving groundwater state correctly.

## Build 5.0.21 — 2010-09-30

### Fixed

- Data Browser splitter-bar component anchoring on first launch.
- Incorrect display of link slopes on the Study Area Map under the
  Elevation Offsets option.

## Build 5.0.19 — 2010-07-30

### Added

- Data Browser support for the new LID objects, with new dialog forms
  for LID design data and subcatchment placement.
- Drag-and-drop project file opening from Windows Explorer/Desktop.
- "Evaporate only in dry periods" checkbox on the Climatology Editor.
- External time series (EXT) buildup function choice on the Land Use
  Editor.

### Changed

- Decimal separator now always "." regardless of Windows Regional
  Settings changes mid-run.
- New installer places example data sets under
  My Documents\EPA SWMM Projects.

### Fixed

- Data Browser splitter behavior under Windows 7 (isolated into its own
  panel component).

## Build 5.0.18 — 2009-11-18

### Fixed

- Status Report temp files not being deletable from the user's TEMP
  folder once no longer in use.

### Changed

- Add-On Tools project input file now includes all project data (map
  coordinates, element tags).

## Build 5.0.17 — 2009-10-07

### Changed

- Pollutant property editor updated for the new default dry-weather-flow
  concentration property.
- Default dry-weather runoff time step reduced 15 → 5 minutes; default
  total duration changed 0 → 6 hours.

### Fixed

- Ruler tool now marks the starting point, easing closed-polygon area
  measurement.

## Build 5.0.16 — 2009-06-22

### Added

- "Evaporate from daily temperatures" (Hargreaves) checkbox on the
  Climatology Editor's Evaporation page; Evaporation Rate added to the
  viewable System variables.

### Changed

- "Shape Curve" renamed to "Storage Curve" in the Storage Unit Property
  Editor (to avoid confusion with the cross-section Shape Curve).

## Build 5.0.15 — 2009-04-10

### Changed

- Data entry forms updated for storage-unit infiltration, per-hydrograph
  Initial Abstraction parameters, and the Transect Meander Modifier.

### Fixed

- Conduits with elevation offsets displaying incorrectly on pre-run
  profile plots.

## Build 5.0.14 — 2009-01-21

### Added

- Support for minimum conduit slope, per-conduit culvert designation,
  monthly infiltration recovery pattern, Baseline Time Pattern for
  external inflows, updated Modified Baskethandle cross-section,
  depth-/head-based Outlet rating curves, options to ignore selected
  process models, and external-file time series data — reflected across
  the Time Series Editor and related dialogs.
- New Reporting category of Simulation Options (limit which objects'
  results are saved/reported).
- Group Editing extended to Snow Packs and Groundwater Flow parameters.

### Changed

- Hotstart file export now converts metric results to internal US units.
- Commas no longer recognized as input-file item separators (allows
  commas in object ID names).
- Default natural areal depletion curve coordinates for snow packs
  aligned with NWS publications.
- "Rainfall" theme variable renamed to "Precipitation".

### Fixed

- Startup input file not loading when launched from the command line or
  an Explorer shortcut.
- Simulation progress meter's elapsed-days count on long-term runs.
- Profile Plots not updating correctly after certain display-option
  changes; vertical axis scaling now settable from Profile Plot Options;
  filled junction water level now capped at the ground surface.
- Copying a single Tabular Report column to clipboard/file.
- Time Series/Tabular Report Selection dialog buttons getting stuck
  disabled.
- Subcatchment/groundwater-node outlet-name loss on right-click type
  conversion.
- Statistics Report analyzer omitting the last event for some data sets.

## Build 5.0.13 — 2008-03-11

### Fixed

- Erroneous INI-file values that could prevent a graph from displaying
  properly.

## Build 5.0.12 — 2008-02-04

### Added

- Status Bar drop-down buttons for Link Offsets convention and flow
  units; a Bookmarks panel on the Status Report window; a Measurement
  Tool on the Map Toolbar; a "View Conduits Only" Profile Plot option.
- Storage Units added to the Group Editor's editable object types.

### Changed

- Non-conduit profile-plot object length reduced from 100 ft to 10 ft.
- Number-format decimal-place preferences now persist between sessions.
- Simulation results now always retained between sessions when
  requested, even if inputs changed after the last run.

### Fixed

- Profile Plot dialog not always finding the fewest-links path between
  two nodes.
- `[REPORT]` section entries for the command-line version being dropped
  by the GUI.
- Conduit lengths/areas being recomputed unconditionally after Map
  Dimensions changes.
- Backdrop map not panning correctly on Edit | Find Object.
- Subcatchment outlet/groundwater-node name loss on type conversion.
- Statistics Report analyzer omitting the last event.

## Build 5.0.11 — 2007-07-16

### Fixed

- A 5.0.010 regression that dropped quotation marks around Map Labels
  and backdrop file names containing spaces, breaking project reopen.

## Build 5.0.10 — 2007-06-19

### Added

- New Tools menu (Program Preferences, Map Display Options, Configure
  Tools/Add-Ins).
- "None" routing-method choice (for the new No Routing option).
- Custom cross-section and Circular Force Main support in the
  Cross-Section/Curve editors; Time To Close/Open field for orifices;
  Initial Abstraction parameters in the Unit Hydrograph Editor.
- Export current results to a Hotstart file (File | Export).
- Map Query support for filtering nodes by external-inflow type.

### Changed

- Pump Curve field can be left blank/`*` for the new Ideal pump type
  (with startup/shutoff depths).
- Auto-Length checkbox moved to the Status Panel; conduit slopes no
  longer shown as absolute values (negative slopes now visible on
  thematic map displays).
- Zoom Out now relative to the current map center.

### Fixed

- Path-finding between two nodes on the Profile Plot dialog now prefers
  the fewest links.

## Build 5.0.9 — 2006-09-19

### Fixed

- Profile plot display when all elevations are below zero.

## Build 5.0.8 — 2006-07-05

### Added

- Inflows Editor updated for the new baseline/scaling parameters on
  direct external inflows.
- Select All extended to the Status Report display.

### Changed

- Program-preferences `.INI` file relocated to the user's home directory
  (from the SWMM install directory).
- New text-file viewer speeds up Status Report display.
- Type 3 pump curves now plot head on the vertical axis, flow on the
  horizontal, in the Curve Editor's View option.

### Fixed

- A Graph Options Horizontal Axis formatting error.

## Build 5.0.7 — 2006-03-10

### Added

- Link Flow Depth and Link Velocity as calibration variables.

### Fixed

- Property Editor Maximum Depth field for irregular-shape conduits.
- Non-conduit link display on profile plots (weirs/orifices with crest
  heights above the node invert).
- Group Editing handling of irregular cross sections.

## Build 5.0.6a — 2005-10-19

### Fixed

- Numerical-precision problems computing centroids for subcatchments
  with very small vertex spacing.
- Calibration data outside a time series graph's range not displaying;
  date-based (vs. elapsed-time) calibration data shifting by one
  reporting period on elapsed-time graphs.

## Build 5.0.6 — 2005-09-05

### Added

- "Prompt to Save Results" and "Report Elapsed Time by Default"
  preferences.
- Additional Calibration File parameters (groundwater elevation, node
  flooding, etc.); Percent Impervious subcatchment theme.
- Exceedance Frequency plot panel on Statistics reports.
- Profile Plot link-list add/delete/reorder buttons; Profile Plots can
  now be generated before any simulation results exist.

### Changed

- File | Reopen now lists up to 10 recent files.
- Edit | Find split into map-object-find and Status-Report-text-find.

### Fixed

- Interface File Combine utility (broken since an interface-file format
  change).
- Subcatchment-polygon centroids now true centroids (not vertex
  averages).
- Storage-unit Maximum Depth lost on conversion to a junction.
- Zoom-in display problems on Transect/Curve/Time Series preview plots.

## Build 5.0.5b — 2005-06-15

### Fixed

- The "WEIR" keyword not being recognized as a valid Flow Divider type by
  the input-file parser.
- Profile Plot hydraulic grade lines dropping below a conduit's invert.

## Build 5.0.5a — 2005-05-25

### Fixed

- Profile Plot drawing when negative elevation values occur.

## Build 5.0.5 — 2005-05-20

### Added

- Startup input file via command line (`/f filename`).
- Support for output results files greater than 2 GB.
- Copy/print support for curve, time series, and transect graphical
  views.

### Changed

- Routing Time Step now entered as fractional seconds (legacy
  hrs:min:sec format still imports correctly).

### Fixed

- Weir flapgate-parameter reading from an input file.
- Property Editor appearing off-screen after a resolution change.
- The Convert To node-type-change option.

## Build 5.0.4 — 2004-11-24

### Added

- Negative temperature-value entry on input forms.

### Fixed

- Input file reader validation of time-of-day option values.
- Tabular Report date copying to clipboard/file.
- Graph Options Style field not showing "Solid" for Size > 1.

## Build 5.0.3 — 2004-11-10

### Changed

- Progress meter now refreshes daily (not every minute) on long-term
  runs of smaller projects, considerably speeding execution.
- Time series graph drawing and statistical analysis sped up
  considerably for large data sets.

### Fixed

- Group Editing updating the wrong conduit parameter.

## Build 5.0.1 — 2004-10-29

First official release of SWMM 5. No GUI-specific update notes were
issued for this or the immediately following 5.0.002 build.
