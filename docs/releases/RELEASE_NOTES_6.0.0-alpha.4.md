# SWMMVis 6.0.0-alpha.4

**Pre-release.** APIs, file formats and defaults may still change before 6.0.0.

**Requires** `openswmm.engine` 6.0.0-alpha.4.

Covers everything merged since the `6.0.0-alpha.3` version bump. See [`CHANGELOG.md`](https://github.com/HydroCouple/openswmm.gui/blob/v6.0.0-alpha.4/CHANGELOG.md) for the itemized record.

---

## Highlights

### Scenarios and project history

A project saved as a GeoPackage (`.gpkg`) or HDF5 (`.h5`) file keeps its history. The **Scenario Manager** starts, switches, compares and combines scenarios, names milestones, and exports and applies patch files. Results can be colored or plotted as the change from a baseline run. `.inp` models open, save and run as before and keep no history. **Export project** converts between `.gpkg` and `.h5`. History commands are slower in an `.h5` project, and only one program can have it open.

Run results can stay in the project file or go to HDF5 files in a `.results` folder beside it, which keeps the project small. Choose this under **Scenario Manager → Keep run results in**, and keep the folder with the project. With HDF5 files, a past run's 2D results open on the map from the run's menu.

### Coupled models (experimental)

The installers now include the engine's HydroCouple components, which can couple an OpenSWMM model with other models. They need HydroCouple Composer 2, which hasn't been released yet, so for now they are for developers. A component run and **Open in Composer** use them when no component library folder is set. The 2D surface of a coupled run uses the CPU only, and a coupled run can't be saved and resumed.

### Plugins from the HydroCouple catalogue

**Tools → Plugins…** can browse, install, update and remove plugins. This is new in this release, so please report anything unexpected. SWMMVis asks before its first catalogue request, checks the catalogue's signature and each file's SHA-256, and asks again before it installs. **Work offline** stops every request.

**Browse** says whether a plugin fits your copy before you download it. If you install a newer version of a plugin that comes with SWMMVis, the newer one is used from the next start.

A listing marked **Community** has not been checked by HydroCouple. This includes skills, which are instructions an AI assistant follows. Install them only from authors you trust.

The **Automation** (Python) plugin comes with SWMMVis. Three data plugins are in the catalogue: elevation data, USGS observations, and NOAA Atlas 14 precipitation with design storms. To get them, open **Tools → Plugins**, choose **Browse**, install the ones you want and restart SWMMVis. This needs an internet connection. If you used a development build that included them, your settings are kept, including your USGS key, but install the plugins again.

### AI provider connections for plugins

**Preferences → AI providers** keeps connections to AI models you have access to, using your own keys, for plugins to use. SWMMVis comes with no connection and no assistant of its own. The **SWMMVis Assistant** is a separate plugin in the catalogue; this release needs version 0.1.1 or later. Keys are kept in your system's password store, never in settings or projects, and plugins don't receive them. SWMMVis asks before a plugin first uses a connection. A plugin can send parts of your model to that provider, and the provider may charge you. The [privacy statement](https://github.com/HydroCouple/openswmm.gui/blob/v6.0.0-alpha.4/PRIVACY.md) has the details.

For plugin developers, SDK 1.15 adds access to these connections and lets a plugin offer tools to an assistant.

### 2D meshing beside the map

**Generate Mesh** opens a panel, so the map stays usable while you set up a mesh. One table holds the layers that shape it: areas, size zones, break lines, rivers and fixed points. **Preview sizes** estimates the cell count before you generate. Rivers get rows of quadrilateral cells that follow the channel, and a **Hierarchical (refinable)** mesh can be used with the engine's adaptive mesh.

### More ways to drive a 2D model

- **Wind** from a speed and a direction series.
- **Rain by region** of the mesh.
- **Roofs that drain straight onto the mesh**, with a tool that makes one subcatchment per building polygon.
- **Adaptive Mesh** settings.

### 3D view and particle tracking

The 3D view shows online terrain, the mesh, how full the pipes are, and extruded subcatchments. **Particle Tracking** follows particles through saved 2D results and writes a report.

### GPU acceleration in the packages

The Windows and Linux packages include the CUDA backend for NVIDIA cards. The Apple silicon package includes the Metal backend, which needs macOS 15. The CUDA backend is built on machines without a GPU, so please report how it runs on yours.

### Street inlets and the Inlet Junction node

The **Inlets editor is rebuilt** and joined by an **Inlet Junction** node type, matching the engine's HEC-22 capture work in the same cycle.

### Groundwater, heat and water quality reach the editors

An **Aquifer editor** and a **Groundwater Exchange editor** (for `[GWF]` expressions), a **Heat Configuration** editor, and a water-quality and transport surface in Simulation Options. The 2D groundwater options also offer the engine's new soil layer spacing and implicit solver.

**Groundwater on the 2D mesh is experimental until it has been validated.** Check its results against measurements or another model before relying on them. The aquifers and groundwater of SWMM 5 are not affected.

### Live results while a run is going

**Live 1D results** stream from both the 6.x engine and the legacy workers while a run is in progress, and **live 1D/2D profile plotting no longer hangs the UI on long runs**. Simulation Status gains **2D Solver** and **LTS Tiers** columns read from the engine's run statistics, and the runner's worker is wrapped so a failing run is captured and reported rather than lost.

### Plotting and section views

Separate **Profile** and **2D Profile** entries on the Analysis tab, a 2D inundation overlay on the 1D profile plot, 2D cell rainfall series, attribute tracks beneath the profile plot, a profile ground-line source option, more axis number-format styles, and a **Section View dock** with engine-accurate cross-section drawings — including five newly surfaced shapes (`BASKETHANDLE`, `SEMICIRCULAR` and others) and illustrated LID layer diagrams. Profiles no longer exaggerate slope to fill the pane.

**RDII and land use results can be plotted.** Under a node, plot its RDII in total or by unit hydrograph. Under a subcatchment, plot buildup and washoff in total or by land use. **Stack Parts** stacks the parts of one total on one chart. Runs started in SWMMVis save these series when the model has them, so their results files are larger. Both are also in the results table and the statistics dashboard.

**Runs can keep more results.** **Scenario Manager → More results to keep…** offers nine more groups, such as the parts of a node's inflow, LID unit states and street inlet flows, and shows about how much each adds to a run. Nothing is ticked at first. Runs with a SWMM 5.x engine don't keep them.

### Running against SWMM 5.x

Runs on a **SWMM 5.x engine use a SWMM 5 profile of the model** rather than the canonical `.inp`, so a model using 6.x-only sections still runs on a legacy engine.

## Fixed

Round-trip and path handling received sustained attention this cycle:

- **External file references are now relative for every kind of file**, and a dangling 2D mesh reference survives Save As.
- The **climate file was opened against the working directory** rather than the project.
- `WRITE_ABSOLUTE_PATHS` set through the API had no effect on the save; portability warnings only appeared on Save As, never on a plain Save.
- The **Offset Mode toggle and ELEVATION-mode round-trip** are fixed, as is the Time Series editor showing absolute paths for file-backed series.
- **2D results land on top of the 2D mesh in a foot-based CRS** — two separate faults.
- **Undoing a plugin's edit no longer crashes SWMMVis** when the same object is selected again.
- **Zoom to Layer works on 1D output, 2D output and mesh layers.** Mesh and output layers also follow when you correct the model's coordinate system.
- Window handling: moving one plot dialog no longer moves another, windows can no longer be restored off-screen, and time-series plots opened from the map no longer hijack the profile plot.
- The **Welcome screen painted in the wrong theme** and model tabs floated over it.
- The Object Browser refreshes when data objects are added, removed or renamed, and application settings identity is set before the main window is built.

## Also in this release

A **Window menu** listing open dialogs with "Reset Window Positions", opt-in pure-Qt dialog stacking (`OPENSWMM_DIALOG_STACKING=qt`), local image basemaps via Add Basemap ▸ Local File (GeoTIFF/PNG/JPEG/BMP), and a bundled Bellinge 2D example with copy-on-open from the Welcome page.

## Installing

- **Windows** may show "Windows protected your PC", because the installer is not signed. Choose **More info**, then **Run anyway**.
- **macOS** 14 or later, with separate packages for Apple silicon and Intel.
- **Linux** on any 64-bit x86 processor, built on Ubuntu 24.04.

## Upgrading

- An earlier SWMMVis does not show results that this version stores in a `.gpkg` project, and cannot switch scenarios in it. This version reads projects from earlier ones.
- Results can change from earlier builds. Read *Check your results* in the [engine's release notes](https://github.com/HydroCouple/openswmm.engine/blob/v6.0.0-alpha.4/docs/releases/RELEASE_NOTES_6.0.0-alpha.4.md) before you compare runs.
- A model that names no coordinate system and has no `[MAP]` section now opens in local coordinates. If it is in latitude and longitude, name its system.
- Pair this build with `openswmm.engine` **6.0.0-alpha.4**. The GUI resolves the engine by sibling path and does not verify its version, so check what you have installed.
- The engine is now licensed under **Apache-2.0** (it was MIT); the About dialog's component list has been corrected to say so.
