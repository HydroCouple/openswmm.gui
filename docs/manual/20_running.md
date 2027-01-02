@page manual_running 20 — Running a Simulation

## What you'll do

Start the SWMM engine on the active project, watch its progress in the
**Simulation Status** dock and the **Message Logs** dock, pause or stop it
mid-flight, and read the files it leaves behind — the `.rpt` report, the `.out`
1D binary results and, for a 2D model, the `.2d.h5` HDF5 results. You will also
learn what SWMMVis does *before* the engine starts (auto-save, 2D pre-flight,
output-overwrite guard) and what it does the moment the run ends (auto-load the
results, make them the active results layer, offer them to the report viewer).

\figtodo{20_run_overview.png, A simulation in flight — Simulation Status dock; Message Logs and the live map animation}

## Where to find it

| Command | Menu | Ribbon | Shortcut |
|---------|------|--------|----------|
| **Execute** | **Analysis → Execute** | **Home → Run** | `Ctrl+R` |
| **Pause Execution** | **Analysis → Pause Execution** | **Home → Run** | — |
| **Cancel Execution** | **Analysis → Cancel Execution** | **Home → Run** | `Ctrl+.` |
| **Check Model** | **Analysis → Check Model** | — | — |
| **Inspect Hot-Start File…** | **Analysis → Inspect Hot-Start File…** | — | — |
| **Summarize Results** | **Analysis → Summarize Results** | **Analysis → Report** | — |
| **Report** | **Analysis → Report** | **Analysis → Report** | — |
| **Show Mass Balance** | **Analysis → Show Mass Balance** | **Analysis → Network Analysis** | — |

Two docks carry the run:

- **Simulation Status** — **View → Panels → Simulation Status** (`Ctrl+6`).
  It is shown and raised automatically when a run starts.
- **Message Logs** — **View → Panels → Message Logs** (`Ctrl+7`).

The status bar carries a progress bar while any run is in flight, and a
permanent **Engine version** combo that selects which engine the next run uses.

## Step-by-step

### Preconditions for Execute

**Execute** refuses to start and writes a warning to **Message Logs** unless all
of the following hold:

| Precondition | What happens if it fails |
|--------------|--------------------------|
| A project window is active and its model layer has an open engine handle | Log warning: *Open a SWMM project first to run a simulation.* |
| The model has a file on disk (`.inp`, `.gpkg` or `.h5`; it has been saved at least once) | Log warning: *Save the project before running — Run uses the saved model file.* |
| No other in-flight run is already writing the same `.out` | Blocking **Output file in use** message box; the run does not start |

If the project has unsaved edits, SWMMVis **saves it automatically** before
starting — the engine reads the `.inp` from disk, so what is in memory has to be
written out first. The log records *Auto-saved before running.* If the save
fails the run is abandoned with a **Run failed** message box.

\figtodo{20_run_preconditions_log.png, Message Logs showing the auto-save line and the resolved output paths}

### Check Model

**Analysis → Check Model** (also in the command palette, `Ctrl+Shift+P`) tells you
whether a run would start, without running it and without saving the project.
It writes a copy of the model, unsaved edits included, opens and initializes the
copy exactly as **Execute** does, lists every error and warning the engine reports,
and then deletes the copy.

The copy is written to a hidden `.swmmvis/check/` folder beside the model, so
rainfall files, rasters and other files the model names by a relative path are
found as they are in a run; for a project that has never been saved it goes to
the application's data folder. The folder is removed when the check ends, even if
you close the window first. Checking does not open the files a run writes
(`[FILES] SAVE` interface and hot-start files, the `.out`), and it does not check
external plugins, which a run loads from the `.inp` on disk.

The **Check Model** window shows:

- a summary: *The model starts with no errors or warnings*, *The model starts,
  with 3 warnings*, *The model would not start: 1 error, 1 warning* (initialization
  refused the model) or *The model would not open: …* (the input itself was
  refused);
- one row per message with its **Severity**, SWMM **Code**, **Object** and
  **Message**. Errors are listed first.

The **Object** column names the node, link, subcatchment, rain gage or data object
a message refers to when the message says so in the usual SWMM form, for example
*Conduit C2* or *Time Series TS1*, and that object exists in the model. Double-click
such a row, or select it and press `Enter`, to select the object on the map and
zoom to it. A message that names no object of the model is listed without one.
`Ctrl+C` copies the selected rows. **Check Again** repeats the check after you
have fixed something; a one-line summary of each check also goes to
**Message Logs**.

A model with a large 2D mesh takes about as long, and as much memory, to check
as to start a run, because initialization builds the mesh solver. The window
stays usable while it works.

### 2D pre-flight

When **2D Surface Routing** is enabled for the project but no mesh resolves —
neither inline `[2D_*]` sections in the `.inp` nor a valid `[2D_MESH_FILE]`
reference — SWMMVis puts up a **2D mesh not found** prompt. Answering **Yes**
runs the model 1D-only (and logs that it did); answering **No** cancels the run
so you can generate or select a mesh first (see \ref manual_2d_mesh).

When a mesh *does* resolve but `[2D_OPTIONS]` has no `OUTPUT_FILE`, the engine
would run the 2D solver without writing anything to disk. SWMMVis therefore sets
`OUTPUT_FILE` to `<model-stem>.2d.h5` (relative to the `.inp` directory), saves
the project, and logs the substitution. Set `OUTPUT_FILE` yourself in
**Simulation Options** if you want it somewhere else.

### Files the run writes

| File | Default location | Set by |
|------|------------------|--------|
| `.rpt` — the text status report | `<model-stem>.rpt` beside the `.inp` | **Simulation Options → Files/Output/Plugins → Output → Report file** |
| `.out` — the binary 1D results | `<model-stem>.out` beside the `.inp` | **Simulation Options → Files/Output/Plugins → Output → Results output file** |
| `.2d.h5` — the 2D HDF5 (UGRID) results | `<model-stem>.2d.h5` beside the `.inp` | `[2D_OPTIONS] OUTPUT_FILE` |
| Hot-start files | as typed, relative to the `.inp` directory | **Simulation Options → Files → Scheduled hot-start saves** |

The `.rpt` / `.out` overrides are a **per-machine preference**, not part of the
`.inp`: they are stored per project path in the application settings and are
re-applied on every run. A relative override is resolved against the `.inp`
directory; an absolute one is used verbatim. When either differs from the
sibling default the log records *Using output overrides — rpt: … / out: …* so
you can see where the run is writing.

### Where a kept run's results go

A GeoPackage (`.gpkg`) or HDF5 (`.h5`) project with scenario history keeps every
run, so runs can be compared later. **Scenario Manager → Keep run results in** sets where the time
series of the next runs go. The choice is saved with the project.

| Choice | What it means |
|--------|---------------|
| **The project file** (default) | Everything is in the one project file. A run can be plotted from the project while it is still running. |
| **HDF5 files beside the project** | Each run gets `<project>.results/<run>.h5` for its time series and, with a 2D mesh, `<run>.2d.h5` for its 2D results. The project file stays small, and no run replaces another's 2D results. |

With HDF5 files, a run's 2D results open again from the run's menu in the
**Scenarios** pane: **Show 2D results on the map**. Keep the `.results` folder
with the project: **Clean up** deletes the files of the runs it removes, and
**Export project** copies them beside the exported file unless you clear
**Copy their HDF5 result files**. A results file cannot be
read until its run ends.

An `.h5` project carries its scenario history inside the file. While SWMMVis has it
open, two working files, `<project>.h5-history` and `<project>.h5-lock`, are beside
it; they go when the project closes. Another program cannot open the project's
history meanwhile. Every commit writes the whole file again, so for a large history
a `.gpkg` project is faster. **Export project** converts between the two: name the
copy `.gpkg` or `.h5`.

### More results to keep {#manual_running_more_results}

**Scenario Manager → More results to keep…** lists further groups of results, such
as the parts of each node's inflow, the Froude number of each conduit or the
state of each LID unit. Tick the ones the project's next runs should keep; nothing
is ticked at first. Each group shows the objects it covers and about how much it
adds to a run's results. A group the model has no objects for cannot be ticked.

The choice is saved with the project, and the model is not changed. It works for
an `.inp` project too, whose runs keep the groups in the `.out`. Runs with a SWMM
5.x engine, and runs that restart from an engine checkpoint, keep none of them.
Plot the groups as described in \ref manual_time_series_rdii_landuse.

### Overwrite guard

If the resolved `.out` or `.2d.h5` already exists on disk with content, or is
currently loaded as a results layer in *any* open project window, SWMMVis asks
**Overwrite output?** and names exactly which streams will be replaced. Answer
**No** and the run is canceled. Answer **Yes** and SWMMVis:

- closes any open handle on the `.out` (the layer object survives; only its file
  handle is dropped, so plots bound to it keep their identity);
- removes any 2D results layer pointing at the doomed `.h5` and deletes the file
  so the engine can recreate it.

\figtodo{20_overwrite_prompt.png, The Overwrite output prompt listing the 1D and 2D results files}

### The Simulation Status dock

One top-level row per (model, engine version) pair. Re-running the same model
with the same engine reuses its row rather than accumulating duplicates; opening
a model creates an **Idle** row so you can read its simulation window before any
run. Engine warnings appear as child rows under the job.

| Column | Shows |
|--------|-------|
| **Name** | The `.inp` file name |
| **Status** | Idle / Running / Success / Failed / Canceled |
| **Progress** | Percent of simulated time completed |
| **Start Date** | Engine-side simulation start, from `[OPTIONS]` |
| **Current Date** | The engine's current simulation clock, pushed every tick |
| **End Date** | Engine-side simulation end |
| **Runoff Err** | Cumulative runoff continuity error, in percent |
| **Routing Err** | Cumulative routing continuity error, in percent — the value the status report prints under Flow Routing Continuity |
| **2D Err** | Cumulative 2D surface continuity error; `—` when the run has no 2D model |
| **Duration** | Wall-clock seconds once the run finishes |
| **Avg Timestep** | Running average of the engine's step size, in seconds |
| **Version** | The engine version this row was run with |

All three continuity errors are **live** — they are polled in the step loop, not
only reported at the end, so a run that is diverging shows it while it is still
running.

\figtodo{20_simulation_status_dock.png, The Simulation Status dock with a running job and its warning children}

### Message Logs

The **Message Logs** dock is a three-column table — **Time**, **Type**,
**Message** — with severities *Information*, *Warning* and *Error*. Every engine
warning is mirrored here as well as into the Simulation Status tree, prefixed
with its numeric code and the model name. Right-click for **Copy** (the selected
rows) or **Copy All** (the whole log, with a header line); rows are copied as
tab-separated text that pastes straight into a spreadsheet. `Ctrl+C` copies the
selected rows whenever the log view has focus.

At start-up SWMMVis also logs any thread-count environment variables it inherited
from the launching shell — `OMP_NUM_THREADS`, `OMP_THREAD_LIMIT`,
`OPENSWMM_2D_THREADS`, `SWMM_DW_THREADS` — because each of them silently caps or
overrides `[OPTIONS] THREADS`. They are never unset for you.

\fig{20_message_logs.png, The Message Logs dock with engine warnings prefixed by their numeric code}

### Pause and Cancel

**Pause Execution** is a checkable toggle. It parks the engine's step loop in a
short sleep; toggling it again resumes. **Cancel Execution** pauses first, then
asks **Stop simulation** for confirmation — answering **No** resumes the run.

Canceling is *not* the same as aborting: the runner still calls the engine's
end, report and close steps, so the partial `.out` and `.rpt` are flushed to
disk and loaded as results. The log records *Simulation canceled. Partial
results: …*.

When more than one run is in flight, Pause and Cancel act on the job **selected
in the Simulation Status dock**. With nothing selected they act on the single
in-flight run; with several running and no selection, a message box asks you to
select one first. Both actions are disabled unless at least one run is active.


### Live results while the run is going

**Live rendering** on the playback strip follows the incoming results
selected in the **Analysis** tab's **1D results** and **2D results** selectors.
Both use one time cursor: the 1D output drives when it has frames, and the 2D
output shows its latest frame at or before that time. A 2D-only run can drive
the cursor directly, including while the 1D output is still empty.

Drag the timeline slider to review the run while it continues: the map holds
the time you drag to, and incoming results keep extending the timeline and
plots without pulling the display back to the newest time. Drag back to the
right end of the timeline, or press **Play**, to follow the newest time again.

Press **Pause** or turn **Live rendering** off to stop receiving live results,
which frees the computer's resources for the run. Only the frames already
received can be reviewed; **Play** then advances through them at the selected
speed. Enable **Live rendering** again to return to the newest available time.
**Stop** clears Play, Pause and live following, then rewinds both selected
outputs and the slider to the beginning.

The `.out` layer grows in place as the run writes it, extending the animation
range, profile plots and comparison plots. The 2D source retains a bounded
history in memory while the run continues. When the run ends, the 2D source is
replaced by the saved `.h5` history for playback of the whole run.

### What happens when the run finishes

- The job row flips to **Success**, **Failed** or **Canceled** and its
  continuity errors, duration and average timestep are filled in.
- On success or cancellation with output on disk, the `.out` is opened (or the
  live layer finalized in place), its color ramp auto-stretched, and it becomes
  the project's **active 1D results layer** — the one the analysis toolbar
  combos, the animation controller and every plotting tool act on.
- A 2D run's layer swaps to the on-disk `.h5` and becomes the **active 2D
  results layer**.
- The `.rpt` path is remembered on the results layer so the report viewer can
  list this run alongside others.

A run that reports success but wrote **no** `.out` is not treated as a success:
SWMMVis logs an error pointing you at the `.rpt`, because that almost always
means the engine failed while parsing input or setting up and the report file
carries the real `ERROR` line.

### Report — the status report viewer

**Analysis → Report** and **Analysis → Show Mass Balance** open the same
two-panel report viewer over the `.rpt` file. (They are wired to the same
handler; **Show Mass Balance** is a labeled second entry point to the same
report — where the continuity sections live — not a separate dialog, and it does
not pre-select those sections for you.)

| Part | What it does |
|------|--------------|
| **Run combo** (top) | One entry per loaded run — the scenario or layer name plus the `.rpt` that run wrote. Only shown when more than one report is available. Preselects the active results layer's report. |
| **Continuity banner** | Appears above the viewer only when a *Continuity Error (%)* value in the report exceeds the alert threshold |
| **Section list** (left) | Every `*****`-delimited section of the `.rpt` in file order, with a filter box above it. Clicking a section scrolls the viewer to it |
| **Report text** (right) | The full report in a monospace, syntax-highlighted view |
| **Search bar** | Find text in the report, with a **regular expression** toggle, next/previous buttons and a match counter |

Typical sections include the analysis options echo, element counts, the
raingage/subcatchment/node/link summaries, *Runoff Quantity Continuity*, *Flow
Routing Continuity*, *Quality Routing Continuity*, the highest-continuity-error
and time-step-critical element lists, node depth/inflow/flooding summaries, outfall
loadings, link flow and conduit-surcharge summaries, and the 2D and coupling
ledgers when those processes ran. The viewer shows whatever the engine wrote —
which sections exist depends on the `[REPORT]` flags and the processes the model
turned on.

If no `.rpt` exists yet the viewer reports the path it looked at and tells you to
run a simulation.

\fig{20_report_viewer.png, The completed site-drainage report with its section list and search bar}

### Summarize Results

**Analysis → Summarize Results** opens the statistics dashboard over the active
1D results layer. It reads the engine's cumulative statistics rather than
re-scanning the `.out`, and shows three sortable tables — **Node**, **Link**,
**Subcatchment**. It needs
results: with no active results layer it puts up a **No Results** message box
telling you to run a simulation or load a `.out`. The dashboard is documented in
full in \ref manual_analysis_tools.

### Hot-start files

Hot-start handling is configured in **Simulation Options**, not at run time:

- **Files → Secondary file references → Hot-start file (USE)** names a state file
  the run reads at t = 0 (`[FILES] HOTSTART USE`).
- **Files → Scheduled hot-start saves** is an uncapped table of *(path, datetime)*
  rows. Leave the **Datetime** cell as *(end of run)* to write the file when the
  simulation ends; otherwise the engine writes when the simulation clock crosses
  the chosen date and time. Paths are stored relative to the `.inp` directory.

See \ref manual_simulation_options for the full page-by-page reference.

**Inspecting a hot-start file.** **Analysis → Inspect Hot-Start File…** (or
**Inspect…** beside the **Hot-start file (USE)** row on the Files page) opens a
window with what a hot-start file holds:

- the format and version, when it was saved, the run's start, the simulation
  time the state belongs to, the run's end, its CRS, and which state it carries
  (pollutant and reaction species concentrations, groundwater, snow, LID cells,
  a full engine checkpoint);
- **Nodes** (depth, head, volume, water age and one column per species),
  **Links** (flow, depth, volume, water age, species) and **Subcatchments**
  (runoff and groundwater state) tables, in the open model's units. **In model**
  says whether the open model has an object of that name; a restart skips
  records it does not have, and the window says how many of the model's objects
  the file has no values for. Double-click a name, or press `Enter` on it, to go
  to the object on the map.

An OpenSWMM (native) file can be edited: type a new **Depth** for a node, or a
new **Flow** or **Depth** for a link, then **Save**. Edited values are shown in
bold, and **Revert** drops them. When a run later uses the file, the engine sets
the node's head (invert plus depth) and its volume, and the conduit's volume,
from the model's geometry, so the restart state stays consistent; the tables show
those cells as *set at restart*. **Save** asks first, then replaces the file in one
step, so a failure leaves it as it was. Keep a copy if you may need the old values.

Two kinds of file are shown read-only:

- a **SWMM 5 file** (Legacy, and Auto for most models), which stores its values
  in the model's object order without names. It can only be read against the
  model that wrote it: open that model first. Head and volume are not stored in
  it and show as *not stored*.
- a native file holding a **full engine checkpoint** (written for heat transport
  and for groundwater on its own clock): a restart restores the checkpoint, not
  the per-object values, so editing them would change nothing.

### Engine version, plugins and threads

- The **engine version** used by the next run is chosen in the status-bar combo:
  the built-in OpenSWMM 6 engine, or the legacy SWMM 5 engine. The legacy engine
  runs out of process in the `openswmm-legacy-worker` executable, so its progress
  and warnings arrive over the worker's standard output — everything else in this
  chapter (status columns, pause/cancel, live 1D results) behaves the same.
  Because the status model keys rows on *(model, engine version)*, running the
  same model on both engines gives you two rows to compare.
- **Writer plugins** replace the built-in `.inp` / `.out` / `.rpt` writers and are
  selected in **Simulation Options → Files/Output/Plugins**; see
  \ref manual_plugins.
- `[OPTIONS] THREADS` sets the OpenMP worker-thread count for the run. It is
  edited in **Simulation Options** (and its default for new projects in
  **Preferences**). Remember the environment variables listed above override it —
  which is exactly why they are logged at start-up.

## Tips and gotchas

- **Run always uses the `.inp` on disk.** Unsaved edits are written out first;
  if you want to keep the previous state, save a copy before you press `Ctrl+R`.
- **Cancel keeps results.** Stopping a long run is a legitimate way to inspect a
  partial answer — the engine's end/report/close sequence still runs.
- **A "successful" run with a 0-byte `.out` is a failure.** Open the report; the
  cause is almost always an input-parsing error.
- The overwrite guard inspects **every** open project, not just the active one —
  a second project that loaded the same `.out` as a comparison run will be
  flagged.
- **Live rendering** controls the shared display cursor; turning it off holds
  the selected time while incoming results remain available for review.
- A 2D run with no `[2D_OPTIONS] OUTPUT_FILE` gets one defaulted for it. If you
  never want the `.h5`, clear the key again after the run — the live view works
  without it, but nothing can be reopened afterwards.
- Continuity errors are visible **while the run is going**. A routing error that
  is already several percent an hour in rarely recovers; stop and look at the
  time-step settings rather than waiting for the report.

## Related

- \ref manual_simulation_options — every option the run reads, including `THREADS`, the `[FILES]` block and the output overrides
- \ref manual_results — results layers, styling by result variable and map animation
- \ref manual_time_series_plots — plotting the results this chapter produced
- \ref manual_profile_plots — profile plots along 1D paths and across the 2D mesh
- \ref manual_tabular_results — tabular results and report export
- \ref manual_analysis_tools — the statistics dashboard, flow balance and travel time
- \ref manual_2d_mesh — generating the mesh the 2D pre-flight looks for
- \ref manual_plugins — writer and engine plugins
- \ref manual_performance — thread counts, redraw policy and large models
- \ref manual_troubleshooting — what to do when a run fails
