@page manual_plugins A3 — Plugins

## What you'll do

Find out which file formats and compute backends the running build can offer,
and how a model asks for a specific engine plugin or process component.

## Where to find it

- **Tools → Plugins…** — on **Installed**, file-format filters, process
  components, and SWMMVis extension compatibility, enable settings and search
  directories; on **Browse**, the HydroCouple catalogue.
- **Model → Simulation Options → Files / Output / Plugins → Plugins** — the
  editable `[PLUGINS]` table for the open model.
- **Model → Reaction System…** — the only place SWMMVis registers a
  `[PROCESS_COMPONENTS]` row for you.

## Step-by-step

### What a plugin is here

SWMMVis supports native Qt **GUI extensions** through a public SDK. These can
add ribbon commands, docks, document views and preferences. See
@ref manual_extensions for installation and @ref gui_extension_sdk for authors.

The following mechanisms have different roles:

| Mechanism | Declared in | What it does |
|---|---|---|
| **I/O plugins** | `[PLUGINS]` | read or write model, results, report or state files |
| **Process components** | `[PROCESS_COMPONENTS]` | add physics — reactions, ARD transport, heat, water age |
| **Compute backends** | `[OPTIONS] FV_BACKEND` and `[2D_OPTIONS] BACKEND` | choose the solver implementation (CPU, OpenMP, CUDA, HIP, SYCL) |
| **GUI extensions** | Tools → Plugins and user settings | add interface commands, panels, views and preferences |

### The Tools → Plugins… dialog

Window title **Plugins**, with three tabs: **Installed**, **Browse** and
**Updates**.

**Installed** lists what this copy of SWMMVis and its engine can load now. The
three roots are **File formats**, **Engine process components**, and
**SWMMVis extensions**. File formats are grouped by format role beneath their
root. Process-component rows describe the engine catalog. Extension rows
include their compatibility and load diagnostics.

| Column | Contents |
|---|---|
| **Name** | filter, component or extension display name |
| **Version** | extension version |
| **From** | where the item came from: **Built into SWMMVis**, **Built into the engine**, **Engine plugin**, **Bundled with SWMMVis**, **Your plugin folder**, or a folder you added. Hover a file format for its engine plugin identifier |
| **Vendor** | extension vendor |
| **License** | extension license |
| **Status** | whether a filter reads, writes or both; component availability; extension load or restart state |
| **Details** | file-format globs; component description; the SDK, Qt and architecture an extension was built against, or its compatibility error |

The role groups are: *Input (read)*, *Results (read)*, *Results (write)*,
*Report (write)*, *Hot-Start (read)*, *Hot-Start (write)*, *Project (read)*,
*Project (write)*, *Vector (read)*, *Raster (read)*, *Tabular (read)*,
*Map Export (write)* and *Component Config (read)*.

**Rescan** refreshes engine filters and GUI extension metadata. **Add directory…**
adds an existing GUI plugin directory. **Open plugin folder** opens the user
extension directory. GUI extension checkboxes change the next-launch enable
state; restart to load new extensions or disable already loaded extensions.
Engine filter and process-component rows remain informational.

**Browse** lists the HydroCouple catalogue of components, plugins and assistant
skills, from a copy kept on your computer. The first time you open the tab,
SWMMVis asks whether to download the catalogue and says what is sent: a request
for the catalogue, a public file, and one for its signature, with no account
and no identifier, and nothing about you, your computer or your models. Nothing
is requested until you choose
**Check now** or **Check daily**. **Not now** leaves the tab empty until you
press **Check now** on the tab, which downloads the catalogue once.

- **Find** narrows the list by name, identifier or keyword. **Checked how far**
  narrows it to one tier: **Built in**, **Bundled**, **Official**,
  **Verified** or **Community**, as far as the catalogue has them. A tier this
  version does not know is shown as **Community**. **Attaches to** narrows it to what loads the listing: the
  engine, Composer, SWMMVis, the AI assistant or Python.
- The pane beside the list shows the selected listing: what it is, how far it
  was checked, its license, author and source, and the files in its author's
  release with their sizes and SHA-256 checksums. Links open in your web
  browser when you click them.
- A listing that this copy already has shows **Installed** in **Status**. Any
  other listing with a file to install says whether it has one for this
  computer: **Fits this computer**, or that it has no file for this operating
  system or processor. The detail pane repeats it under **This computer**.
- A compiled file works only with an engine that has the same programming
  interface and was built with the same C++ toolchain. A listing can name
  both, and SWMMVis compares them with its own engine's compatibility key. A
  file built for another engine is not offered, and the listing says **Built
  for another version of the engine or of SWMMVis**. With an engine that does
  not publish a compatibility key, the listing says **Has a file for this
  computer; checked further at installation**.
- A SWMMVis extension works only with the Qt minor version, the compiler and
  the major version of the extension SDK that SWMMVis was built with. A listing
  can name them, and SWMMVis compares them in the same way.
- The line above the list says which catalogue is kept and when it was last
  checked. A catalogue older than the one already kept is refused, so an old
  copy cannot be put back in its place.
- SWMMVis carries the HydroCouple Registry's public key and keeps a catalogue
  only when its signature holds for that key, and the line then says **Its
  signature holds**. A catalogue that was changed after it was signed, or
  that has no signature, is refused with the reason, and the kept one stays.
  A copy built without the key says that the signature is not checked.

### Installing from the catalogue

Select a listing and press **Install…**. The button is off, with the reason
beside it, when the listing cannot be installed: the catalogue's signature
was not checked, **Work offline** is set, the listing has no file for this
computer, or that version is already installed.

1. A window shows the plugin, its version, author, source and tier, the
   files that would be downloaded with their sizes, and what the download
   sends. Nothing is requested until you press **Download and check**.
2. SWMMVis downloads each file from the author's release page on GitHub and
   refuses to be sent to any other host. It stops a download that grows past
   the size the catalogue lists.
3. It compares the file's SHA-256 with the one in the signed catalogue. A
   file that differs is deleted, both checksums are shown, and it is not
   fetched again from anywhere else.
4. It unpacks the archive into a holding folder. An archive with a path that
   leaves that folder, a link, or a file that is too large is refused. No
   script in the package is run.
5. It checks that the package is the listed one: the same identifier,
   version and kinds of part. A SWMMVis extension's library must have been
   built for this copy of SWMMVis.
6. It shows what the package holds and asks. A plugin's native code runs
   with the same rights as SWMMVis. A **Community** listing was not checked
   by the registry, so its box must be ticked before **Install** is enabled.
7. On **Install** the plugin is moved into place in one step and a receipt
   is written beside it. **Do not install**, **Cancel** or any refused check
   leaves nothing behind.

A part that is installed with `pip` is not installed by SWMMVis; the window
names it and the command stays with you.

Installed plugins are kept per user, in `hydrocouple/components` in your
account's data folder, one folder per plugin and version. The receipt lists
the SHA-256 of every file. When SWMMVis starts, it loads an installed
extension's library only while the file still has the checksum in its
receipt. A library that was changed, or added to the folder later, is listed
on the **Installed** tab as **Not loaded** with the reason.

**Remove** deletes an installed plugin's files after asking. If the plugin is
loaded, it stays in use until SWMMVis is restarted.

### Where an installed plugin is used

What you install is used by the program its kind is for, from that program's
next start:

| Kind | Used by |
|---|---|
| SWMMVis extension | SWMMVis, at its next start |
| Model component, adapter, workflow | The engine SWMMVis hosts (its component search path) and Composer's palette when you choose **Analysis → Open in Composer…** |
| Compute backend | The engine SWMMVis hosts, which searches the plugin's folder for the backend a model asks for, after any folder named in `OPENSWMM_GPU_PLUGIN_PATH` and before its own |
| Engine file-format plugin | The engine SWMMVis hosts, which searches the plugin's folder after its own folders and after any folder named in `OPENSWMM_PLUGIN_PATH` |
| Assistant skill | The OpenSWMM MCP server and other assistants that read the plugin folder |

The engine and Composer load every library in a folder they are given. So
SWMMVis hands over a plugin's folder only while it holds exactly the files of
its receipt, each unchanged. If one file was changed or added, the whole
version is withheld and the message log says which file.

An installed engine file-format plugin is then listed with the engine's own:
in the file dialogs, in the writer, output and report lists of **Simulation
Options → Files / Output / Plugins**, and by its id in the model's `[PLUGINS]`
table. The model stores the id and no path, so it opens on another computer
where the plugin is installed. A plugin the engine ships keeps its id when an
installed plugin has the same one. This needs an engine that has a plugin
search path. An older engine does not read `OPENSWMM_PLUGIN_PATH`, and an
installed file-format plugin is then named in `[PLUGINS]` by its library path.

### Updates and revoked versions

Nothing is updated by itself. When the catalogue lists another version of a
plugin you installed, **Browse** shows **Update listed** in its **Status**
column, and the **Updates** tab lists it with the installed and the listed
version. The tab's title counts what it holds, for example **Updates (2)**.

1. On the **Updates** tab, select the row and choose **Review update…** (or
   select the listing on **Browse** and choose **Update…**).
2. The same window as for a first install opens, with a **Replaces** line that
   names the installed version. The update passes the same checks and asks the
   same questions.
3. After you agree, the new version takes the place of the old one. If a
   running program still holds the old files, they are deleted the next time
   SWMMVis starts.

How far a plugin was checked belongs to one version. A newer version of a
**Verified** plugin can be listed as **Community** until it has been checked;
the row says so.

The registry can revoke a version, for example one that turned out to be
harmful. The catalogue names revoked versions with the day and the reason.
SWMMVis acts on that list only in a catalogue whose signature it has checked:

- When a check brings such a catalogue, and every time SWMMVis starts, an
  installed version that the catalogue revokes is switched off. Its folder is
  moved to `.revoked` inside the plugin folder, where no program looks.
- At start, each version that was switched off is named in the message log
  and counted in the status bar. No window opens.
- The **Updates** tab lists it with the day and the reason. The full text of
  the selected row is shown under the list. **Delete its files** deletes what
  was kept.
- A revoked version is not offered for installation again.

A revocation reaches a computer only when the catalogue is fetched, which
happens while the Plugins window is open. The line above the **Browse** list
counts what is new since you last closed the window, what can be updated and
what was revoked.

With **Check daily**, the catalogue is requested when you open the window, at
most once a day; it is never requested when SWMMVis starts. **Preferences →
Network** changes the choice, takes the address of an organization's own copy,
and has **Work offline**, which stops every catalogue request. The privacy
statement (`PRIVACY.md`) says what the catalogue host receives.

\fig{a03_plugins_dialog.png, The Tools Plugins dialog with the role groups expanded}

#### What you will see listed

GUI built-in filters: `*.oswp` (project read and write), `*.out` (SWMM binary
output, read), the vector set (`*.shp`, `*.geojson *.json`, `*.gpkg`, `*.kml`,
`*.gml`), the raster set (`*.tif *.tiff`, `*.img`, `*.asc`, `*.nc`,
`*.hdf *.h5`), tabular (`*.csv`, `*.tsv`), map export (`*.png`, `*.svg`,
`*.dxf`, `*.emf`, `*.map`) and component configs (`*.rxn`, `*.ard`, `*.lard`,
`*.heat`, `*.age`, `*.i2d`).

Engine-contributed filters: `*.inp` (input read), `*.out` (output write),
`*.rpt` (report write), `*.hs` (state read and write), `*.hsf` (state read
only), and `*.gpkg` when the GeoPackage plugin is compiled in.

### Plugins that ship with the engine

All are **built in** — statically linked, registered at start-up, and loaded
without any file on disk:

| Id | Name | Formats |
|---|---|---|
| `org.hydrocouple.openswmm.builtin.input` | Default SWMM Input Plugin | `.inp` read and write |
| `org.hydrocouple.openswmm.builtin.output` | Default SWMM Output Plugin | `.out` |
| `org.hydrocouple.openswmm.builtin.report` | Default SWMM Report Plugin | `.rpt` |
| `org.hydrocouple.openswmm.builtin.state_io` | Default Hot-Start / State IO Plugin | `.hs` |
| `org.hydrocouple.openswmm.plugins.geopackage` | GeoPackage | `.gpkg` — input read, output write, report write; present only when the engine was built with GeoPackage support |

There is **no shipped example loadable I/O plugin**. The only genuine shared
objects in either repository are the GPU compute backends (below).

### `Default2DOutputPlugin`

The 2D HDF5 writer is a built-in output plugin, but it is special: it is
instantiated directly by the engine when a model has 2D enabled, it registers
no id, and it does **not** appear in the Plugins dialog or in the format
registry.

Its only control is **`[2D_OPTIONS] OUTPUT_FILE`**. An empty value means no 2D
output is written; a relative path is resolved against the `.inp`'s directory.
`REPORT_2D` toggles reporting independently. See \ref manual_file_formats for
the datasets it writes.

### The `[PLUGINS]` table

**Simulation Options → Files / Output / Plugins → Plugins** edits the open
model's `[PLUGINS]` section. Its intro reads:

> *Plugins listed in the model's `[PLUGINS]` section. Each row names a writer /
> output / report plugin (by id, id:version, or shared-library path) and any
> free-form arguments to pass to its `initialize()` call. The first
> input-capable row is also used by File → Save As when picking a non-`.inp`
> extension.*

Two columns:

| Column | Contents |
|---|---|
| **Plugin (path / id / id:version)** | placeholder *plugin id, id:version, or library path*; the **…** browse button opens **Choose Plugin Library** with a per-platform filter (`*.dll`; `*.dylib *.so *.bundle`; `*.so`) |
| **Arguments** | free-form tokens passed verbatim to the plugin |

**Add** and **Remove** manage rows. **Remove** is grayed for a **built-in**
plugin id, with the tooltip:

> *"…" is a built-in plugin statically linked into the engine — removing the row
> would have no effect (the plugin stays loaded in-process).*

An empty first column is a validation error: *[PLUGINS] row N: plugin id / path
is required.*

Above the table are combo boxes selecting which plugin id drives the input
writer, the results output and the report; applying makes sure each non-empty
id has a matching table row.

On **OK** or **Apply**, the table is diffed against the engine: new or changed
rows are set, and engine rows no longer in the table are removed. The result is
written into **the model's `[PLUGINS]` section**, so the setting is **per
project**, not per user, and nothing is stored in preferences.

The whole group is disabled — *Not available in SWMM 5 (legacy engine).* —
when the project is bound to a legacy engine.

Row syntax in the file is one plugin per line: the first token is the library
path, id, or `id:version`, and everything after it is passed through as
initialization arguments.

```
[PLUGINS]
;;LibraryPath                Arguments
./plugins/hdf5_output.so     file="results.h5"  compress=9
```

No path rebasing or quoting is applied on write.

\fig{a03_plugins_table.png, The Plugins sub-tab of the Files Output Plugins page in Simulation Options}

### Where plugins are discovered

The engine's plugin factory runs a fixed search at start-up:

1. Built-in plugins are registered first, with no disk access.
2. Every `.so` / `.dylib` / `.dll` in the **directory of the engine shared
   library**.
3. Everything in **`<engine library dir>/plugins`**.
4. Everything in **`<engine library dir>/components`**.

Each candidate is opened and must export the plugin-info entry point;
libraries that do not are skipped silently.

An explicit `[PLUGINS]` row is then resolved: a token containing a path
separator or a shared-library extension is loaded directly; anything else is
looked up in the registry by `id:version` first and then by `id`, and the
first-loaded wins.

There is **no `OPENSWMM_PLUGIN_PATH` environment variable** and no user-managed
plugin path for I/O plugins. To add one, put the library next to the engine
library or in its `plugins` subdirectory.

Compute backends use a different search (see below).

### `[PROCESS_COMPONENTS]`

A process component adds physics rather than file formats. Row syntax is the
component id followed by `key="value"` pairs; a token without `=` is a hard
error. Only `config=` is special-cased — it names the component's sidecar
configuration file, resolved relative to the `.inp`.

```
[PROCESS_COMPONENTS]
org.hydrocouple.openswmm.reactions       config="model.rxn"
org.hydrocouple.openswmm.transport.ard   config="model.ard"
org.hydrocouple.openswmm.waterage        config="model.age"
org.hydrocouple.openswmm.heat            config="model.heat"
```

Registering a component **enables** it. Duplicate ids are refused, and a
component config file may not contain a nested `[PROCESS_COMPONENTS]` section.

| Id | State |
|---|---|
| `org.hydrocouple.openswmm.reactions` | implemented |
| `org.hydrocouple.openswmm.transport.ard` | implemented |
| `org.hydrocouple.openswmm.heat` | implemented |
| `org.hydrocouple.openswmm.waterage` | implemented |
| `org.hydrocouple.openswmm.transport.lard` | **placeholder only** — the Lagrangian solver is selected with `[OPTIONS] QUALITY_SOLVER LAGRANGIAN` and takes no config file |
| `org.hydrocouple.openswmm.integrated2d` | not implemented |

The shared-library-path form of a component row is documented but reserved; only
registered ids resolve today.

**In the GUI**, there is no general component editor. The only automatic
registration happens in the **Reaction System** editor: pressing **Save to
File** with no reactions component bound asks

> **Create reactions component** — *No reactions component is bound to this
> model. Register one and create its config file (model.rxn beside the project
> input)?*

and registers `org.hydrocouple.openswmm.reactions` with the relative path
`model.rxn`. Every other component row is written by hand.

(The Quality & Transport page's note claiming the ARD component file is *bound
on the Files / Output / Plugins page* is stale — no such control exists.)

### Compute backends

The finite-volume 1D solver and the 2D marcher can each run on a Kokkos-backed
compute plugin instead of the built-in CPU code.

| Where | Key | Values | Default |
|---|---|---|---|
| `[OPTIONS]` | `FV_BACKEND` | `CPU`, `AUTO`, `OMP`, `CUDA`, `HIP`, `SYCL` | *(engine default)* |
| `[2D_OPTIONS]` | `BACKEND` | `AUTO`, `CPU`, `OMP`, `CUDA`, `HIP`, `SYCL` | `AUTO` |

An unknown `FV_BACKEND` token is ignored silently; an unknown `[2D_OPTIONS]
BACKEND` is rejected with *Unknown BACKEND: \<v\> (expected
AUTO|CPU|OMP|CUDA|HIP|SYCL)*.

For the 2D marcher, `AUTO` tries the available plugins in the order **cuda →
hip → sycl → omp** above a mesh-size floor, then falls back to the built-in CPU
marcher; runs started from the application keep `AUTO` on the CPU. For the 1D
finite-volume solver `AUTO` runs the CPU solver at any size. Naming a backend
explicitly loads that plugin outright. A missing plugin, a plugin built for a
different engine or an absent device falls back to CPU with a notice on stderr —
never a hard failure.

The 1D plugin runs the solver's substep loop. It steps globally with every cell
active and holds structure and boundary flows over each routing step, so
`FV_LTS`, `FV_COMPACTION` and `FV_STRUCTURE_COUPLING SUBSTEP` do not apply with
it. It covers first order, forward Euler and the slot closure without quality
routing; a model using `FV_ORDER 2`, RK2, the TPA closure, unsteady friction or
`FV_PRESSURIZED_IMPLICIT` runs on the CPU solver with a warning naming the
option.

Both choices are edited in **Model → Simulation Options → System / Performance
→ Compute backends**, which marks the backends this machine cannot use.

Environment variables take precedence over the deck: **`OPENSWMM_FV_BACKEND`**
overrides `FV_BACKEND`, and **`OPENSWMM_2D_BACKEND`** overrides `[2D_OPTIONS]
BACKEND`.

In the GUI, the 2D backend is the **Backend:** combo in the **Performance**
group of **Simulation Options → 2D Surface Routing → Performance**,
with
the entries
**Auto**, **CPU (built-in marcher)**, **OpenMP (Kokkos)**, **CUDA**, **HIP**
and **SYCL**.

#### Backend discovery

Compute plugins have their **own** search path, unlike I/O plugins:

1. every directory in **`OPENSWMM_GPU_PLUGIN_PATH`** (`:`-separated, `;` on
   Windows);
2. the engine library's own directory;
3. `<engine library dir>/gpu`.

The filenames probed are `libopenswmm_gpu_<backend>` with the platform's
shared-library extension. A candidate must export the probe and factory symbols
and match the ABI version.

#### What is actually built

Backends are a **build-time** choice: the CMake option selects exactly one
target per configure, defaulting to OpenMP. A stock build therefore produces the
**Kokkos-OpenMP** plugin only. CUDA, HIP and SYCL are fully wired in code and
CMake but require the corresponding vendor toolchain and a Kokkos built with
that backend enabled — the configure hard-errors otherwise. The portable base
build ships with the GPU plugin off entirely and stays Kokkos-free; OpenMP is
distributed as a separate package.

So if the **Backend:** combo lists CUDA but selecting it silently falls back to
CPU, the plugin simply is not present in your build.

\figtodo{a03_backend_combo.png, The Backend combo in the Performance group of 2D Surface Routing - Performance}

## Tips and gotchas

- The Plugins dialog reports what the engine *found*, so it is the quickest way
  to answer "does this build have GeoPackage support?" — look for `*.gpkg` under
  *Input (read)*.
- Removing a built-in plugin's `[PLUGINS]` row does nothing; built-ins are
  statically linked and always loaded. The dialog grays the button and says so.
- A `[PLUGINS]` row is per model. Copying a model to another machine copies the
  requirement with it — if that machine lacks the library, the run fails at
  open.
- `[PROCESS_COMPONENTS]` config paths are relative to the `.inp`. Move the
  `.inp` and take the sidecars with it, or the components will not load.
- A process component whose master `[OPTIONS]` switch is off (`WATER_AGE`,
  `HEAT_TRANSPORT`) loads and then warns that it has nothing to do.
- `Default2DOutputPlugin` never needs a `[PLUGINS]` row. If you do not get a
  `.2d.h5`, check `[2D_OPTIONS] OUTPUT_FILE` and `REPORT_2D`, not the plugin
  list.
- No `.inp` in either repository actually uses `[PLUGINS]`. The section is
  exercised through the API; the example above is from the parser's own
  documentation.

## Related

- \ref manual_file_formats — every format these plugins provide
- \ref manual_simulation_options — the Files / Output / Plugins page and the 2D page
- \ref manual_water_quality — the process components that add transport physics
- \ref manual_performance — threads, backends and what actually speeds a run up
- \ref manual_troubleshooting — missing plugin and missing 2D build symptoms
- \ref tutorial_transport — a model that binds four process components
