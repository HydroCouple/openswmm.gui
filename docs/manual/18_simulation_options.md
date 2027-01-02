@page manual_simulation_options 18 — Simulation Options

## What you'll do

Set everything the engine needs to run the active model: the process models it
uses, the simulation window and time steps, the routing solver and its
tolerances, the transport engine, threading, the project CRS, which 2D mesh is
active, the 2D marcher, and the secondary files, report contents and plugins.
Almost every control on this dialog maps to one `[OPTIONS]` key (or one
`[2D_OPTIONS]`, `[REPORT]`, `[FILES]`, `[EVENTS]` or `[PLUGINS]` entry) in the
`.inp` file.

\fig{18_options_dialog.png, The Simulation Options dialog with the category sidebar and the Models / Processes page}

## Where to find it

**Model → Simulation Options…**, or *Simulation Options* in the **Run** group of
the ribbon **Home** tab, beside **Run**. No default shortcut. The dialog needs an open project.

The layout is a category list down the left and one page per category on the
right. Five of those pages carry **inner tabs** that group their controls by
what they apply to, so no page is a single long scrolling column:

| Page | Tabs |
| --- | --- |
| **Models / Processes** | Domains & Processes / Modules / Flags |
| **Dates & Times** | Simulation Window / Time Steps / Events |
| **Routing & Hydraulics** | Routing / Dynamic Wave / Finite Volume / Unsteady Friction |
| **Quality & Transport** | General / Eulerian ARD / Lagrangian (LARD) / Reserved Species |
| **2D Surface Routing** | Hydrodynamics / Adaptive Mesh / Wetting & Drying / Coupling / Processes / Wind / Transport |

Tabs and sidebar rows are **activated contextually**: a tab that does not apply
to the current selection grays out rather than disappearing, and its tooltip
says why ("Applies to Dynamic Wave routing only"). Nothing is hidden, so you can
always see what a setting would look like before you switch to it. Switching a
selector while you are looking at the tab it just disabled moves you to the
nearest usable tab instead of leaving you on a dead one.

Two selectors sit in a **page header above the tab bar** rather than inside a
tab, because each one gates tabs below it: **Flow routing** on *Routing &
Hydraulics* and **Solver** on *Quality & Transport*.

The categories, in order:

1. **Title / Notes**
2. **Models / Processes**
3. **Dates & Times**
4. **Routing & Hydraulics**
5. **Quality & Transport**
6. **System / Performance**
7. **Spatial & CRS**
8. **Mesh**
9. **2D Surface Routing** — present only in a build compiled with the 2D module
10. **Files / Output / Plugins**

The dialog re-reads every key from the active project's engine each time it
opens, so the controls always reflect the current model rather than a snapshot.
Options the running engine does not support are disabled with a tooltip saying
why — a legacy SWMM 5.x engine, or a 6.x build that predates a given solver.

Flow units (`FLOW_UNITS`) and the link offset mode (`LINK_OFFSETS`) are not on this
dialog: they are the **Flow units** and **Offsets** widgets in the status bar,
and a change of either asks whether to convert the model's values or keep them
(\ref manual_units_change). Numbers on these pages that are in project units
follow a change with **Convert values**; those marked as SI or as the engine's
internal units are fixed and stay as they are.


## Step-by-step

### Title / Notes

A rich-text editor for the model's `[TITLE]` section, with a small toolbar:
**Bold** (Ctrl+B), **Italic** (Ctrl+I), **Underline** (Ctrl+U), **Bulleted
list** and **Numbered list**. When the dialog was opened from a project window
the formatted text is kept in the project's `.oswp` sidecar; the plain text
always round-trips through the engine into `[TITLE]`.

\fig{18_title_notes.png, The Title / Notes page with its formatting toolbar}

### Models / Processes

\fig{18_models_processes.png, The Models / Processes page — the Domains & Processes tab with the process models and the transport matrix}

Three tabs: **Domains & Processes**, **Modules** and **Flags**.

#### Domains & Processes

**Process models**

| Control | Options | Writes |
| --- | --- | --- |
| **Infiltration model** | Horton / Modified Horton / Green-Ampt / Modified Green-Ampt / Curve Number | `INFILTRATION` |
| **Runoff ODE solver** | Legacy adaptive step / Exact ponded-depth step | `RUNOFF_ODE_SOLVER` |
| **Flow routing** | Read-only mirror of the selector on *Routing & Hydraulics* | — |

**Runoff ODE solver** picks how each subarea's ponded-depth equation is
integrated. *Legacy* is the SWMM 5 adaptive Runge-Kutta step and reproduces it
to the bit. *Exact* integrates the step in closed form from tabulated
solutions, about twice as fast on models dominated by impervious area; its
results differ from Legacy within the legacy solver's own tolerance, so a
comparison against SWMM 5 should stay on Legacy. The control is disabled when
the engine does not know the key.

**Flow routing** used to be edited here. It now lives in the *Routing &
Hydraulics* page header, because it gates three of that page's four tabs and
could neither sit inside one of them nor stay two sidebar rows away. What
remains here is a one-line read-only mirror — "**Dynamic Wave** — change on
Routing & Hydraulics" — whose link jumps to that row. One key, one editor.

**Active processes** — six check boxes whose sense is inverted relative to the
`.inp`: **checked means the process runs**, and unchecking writes the legacy
`IGNORE_*` key as `YES`.

| Check box | Writes when unchecked |
| --- | --- |
| **Rainfall / runoff** | `IGNORE_RAINFALL YES` |
| **Snowmelt** | `IGNORE_SNOWMELT YES` |
| **Groundwater** | `IGNORE_GROUNDWATER YES` |
| **RDII** | `IGNORE_RDII YES` |
| **Water quality** | `IGNORE_QUALITY YES` |
| **Flow routing** | `IGNORE_ROUTING YES` |

#### Modules

| Check box | What it does |
| --- | --- |
| **1D Hydraulics (always on)** | Always checked and disabled — the SWMM core cannot be turned off |
| **2D Surface Routing** | A project-level flag stored with the project. When on, the *Mesh* and *2D Surface Routing* pages become interactive; when off the 2D sidebar row is grayed out |

The engine itself activates its 2D solver from the *presence* of mesh sections
in the deck, not from this flag; a model that already carries `[2D_OPTIONS]`,
`[2D_VERTICES]`, `[2D_TRIANGLES]` or `[2D_MESH_FILE]` opens with the box
already checked. In a build without the 2D module the flag still toggles the
Mesh page — mesh generation works regardless — but the coupled run does not.

#### Flags

| Check box | Writes |
| --- | --- |
| **Allow ponding at nodes (ALLOW_PONDING)** | `ALLOW_PONDING` |

### Dates & Times

\fig{18_dates_times.png, The Dates & Times page — the Simulation Window tab}

Three tabs: **Simulation Window**, **Time Steps** and **Events**.

#### Simulation Window

| Control | Writes |
| --- | --- |
| **Start** | `START_DATE` + `START_TIME` |
| **End** | `END_DATE` + `END_TIME` |
| **Duration** | Read-only `End − Start`, shown as `Dd HH:MM:SS` |
| **Report start** | `REPORT_START_DATE` + `REPORT_START_TIME` — clamped so it can never precede **Start** |

Date-times are entered with a calendar popup in `yyyy-MM-dd HH:mm:ss`; the
engine always sees the legacy `MM/DD/YYYY` + `HH:MM:SS` form.

**Sweep / antecedent**

| Control | Writes |
| --- | --- |
| **Start sweeping on** | `SWEEP_START` — `MM/DD`, no year |
| **End sweeping on** | `SWEEP_END` |
| **Antecedent dry days** | `DRY_DAYS` |

#### Time Steps

All but the routing step are entered as a timespan:

| Control | Writes |
| --- | --- |
| **Reporting step** | `REPORT_STEP` |
| **Dry-weather step** | `DRY_STEP` |
| **Wet-weather step** | `WET_STEP` |
| **Control rule step** | `RULE_STEP` — 0 evaluates rules every routing step |
| **Routing step** | `ROUTING_STEP`, in decimal seconds (a plain text box, 0.001–3600) |

Reporting, wet-weather and dry-weather timespans show milliseconds, so `00:00:00.100` represents the Test 6A reporting interval of 0.1 seconds. The 2D reporting and infiltration intervals retain the same precision, including when they mirror the project schedule. Unedited engine values with finer precision are preserved when applying unrelated options. Control-rule steps retain whole-second editing.

**Skip steady state** used to sit here. It moved to *Routing & Hydraulics* ›
*Routing*, because it is a property of how the router spends its steps rather
than of the schedule — and because the engine honors `SKIP_STEADY_STATE` under
**every** routing method, not only dynamic wave.

#### Events

**Events ([EVENTS])** — an optional list of routing-active windows. With
**Skip steady-periods** on, the engine routes full hydraulics only inside these
windows and steps quickly through the dry periods between them.

| Action | How |
| --- | --- |
| **Add row** | Pre-filled with the simulation Start and End so you only edit the deltas |
| **Remove selected** | Select one or more rows by their row headers and press it |
| Edit a time | Click the cell and type, use the spin buttons, or drop the calendar popup — `MM/DD/YYYY HH:MM` |

Validation: **Start ≥ End** on any row **blocks** Apply and OK until it is
fixed. Overlapping rows and rows outside the simulation window raise a
non-blocking warning you can override.

### Routing & Hydraulics

\fig{18_routing_hydraulics.png, The Routing & Hydraulics page — the FLOW_ROUTING header above four contextual tabs}

The headline page of the dialog. **Flow routing** sits in a page header above
the tab bar, always visible, and gates three of the four tabs below it:

| Control | Options | Writes |
| --- | --- | --- |
| **Flow routing** | Steady / Kinematic Wave / Dynamic Wave / Finite Volume | `FLOW_ROUTING` |

The FV entry is disabled on an engine that does not carry the FV solver.

| Tab | Applies to | Enabled when |
| --- | --- | --- |
| **Routing** | every solver | always |
| **Dynamic Wave** | `DYNWAVE` | Flow routing is Dynamic Wave |
| **Finite Volume** | `FV` | Flow routing is Finite Volume, on an engine that carries it |
| **Unsteady Friction** | `DYNWAVE` and `FV` | either of those, on an engine that carries the keys |

A grayed tab keeps its contents — the engine accepts every key on this page as
inert under any other router, so a disabled tab never invalidates the project
and your configuration survives switching routers mid-session.

#### Routing

The tab that applies under every solver.

**Conduit / channel**

| Control | Options | Writes |
| --- | --- | --- |
| **Force-main equation** | Hazen-Williams (H-W) or Darcy-Weisbach (D-W) | `FORCE_MAIN_EQUATION` |
| **Cross-section geometry** | Legacy tables (LEGACY): EPA SWMM's lookup tables, results match EPA SWMM 5.2.4. Exact circles, experimental (EXACT): CIRCULAR and FORCE_MAIN sections of conduits, orifices and weirs are compiled as a true circle when the model loads, and their area, width, hydraulic radius and full values come from it; other shapes keep their tables, and results differ from EPA SWMM. The report names the geometry used. Saved with the model only when Exact. Disabled on an engine without the option | `XSECT_GEOMETRY` |
| **Normal-flow criterion** | Slope / Froude / Both / Neither | `NORMAL_FLOW_LIMITED` |
| **Inertial damping** | None / Partial / Full — dynamic-wave routing only | `INERTIAL_DAMPING` |
| **Minimum Nodal Surface Area** | Minimum area used to compute changes in node depth. Enter ft² for US units or m² for SI units. Zero uses 12.566 ft² (1.167 m²). For 1D surface ponding, enable **Allow ponding at nodes** and set a positive **Ponded Area** on the junction | `MIN_SURFAREA` |
| **Min conduit slope** | Lower clamp on conduit slope, percent | `MIN_SLOPE` |

**Skip steady state** — moved here from *Dates & Times*.

| Control | Writes |
| --- | --- |
| **Skip steady-periods (SKIP_STEADY_STATE)** | `SKIP_STEADY_STATE` |
| **Lateral flow tol** | `LAT_FLOW_TOL` — shown as a percentage, stored as a fraction |
| **System flow tol** | `SYS_FLOW_TOL` — same conversion |

Both tolerances gray out while **Skip steady-periods** is off; the values are
kept, so turning it back on restores them.

It is on the shared **Routing** tab, not on **Dynamic Wave**, because the engine
tests for a steady period from the main routing step with no routing-model
guard — `SKIP_STEADY_STATE` is honored under kinematic wave and steady flow
too. The `[EVENTS]` windows it works with are edited on *Dates & Times* ›
*Events*.

#### Dynamic Wave

**Surcharge handling**

| Control | Options / meaning | Writes |
| --- | --- | --- |
| **Method** | EXTRAN (legacy) / SLOT (Preissmann) / DYNAMIC_SLOT / TPA (two-component pressure, experimental) | `SURCHARGE_METHOD` |
| **DPS celerity** | Target wave celerity, m/s — DYNAMIC_SLOT only | `DPS_CELERITY` |
| **DPS alpha** | Alpha exponent, ≥ 2 — DYNAMIC_SLOT only | `DPS_ALPHA` |
| **DPS decay** | Decay time, s — DYNAMIC_SLOT only | `DPS_DECAY_TIME` |
| **TPA celerity** | Acoustic celerity *a* in project length units per second — TPA only | `TPA_CELERITY` |

The three DPS rows enable only under DYNAMIC_SLOT; the TPA row only under TPA.

**Solver**

| Control | Options / meaning | Writes |
| --- | --- | --- |
| **Node continuity** | Explicit (legacy) or Semi-implicit — better on low-slope networks | `NODE_CONTINUITY` |
| **Anderson acceleration (ANDERSON_ACCEL)** | Accelerates the iterative solve | `ANDERSON_ACCEL` |
| **Max trials** | Iteration cap per routing step | `MAX_TRIALS` |
| **Head tolerance** | Convergence tolerance on node head | `HEAD_TOLERANCE` |
| **Lengthening step** | Conduit lengthening time step, s | `LENGTHENING_STEP` |
| **Variable step factor** | Courant safety fraction; 0 disables | `VARIABLE_STEP` |
| **Minimum step** | Smallest routing step the adaptive solver may take, s | `MINIMUM_STEP` |

**Minimum step** matters most in 1D–2D coupled runs: the coupling drives the 1D
step toward this floor, and raising it (1.0–1.5 s) recovers most of the runtime.
The *System / Performance* page has a one-click preset that does exactly that.

#### Finite Volume

**Finite volume solver**

| Control | Options / meaning | Writes |
| --- | --- | --- |
| **Cell length** | Target cell length in project length units; zero reads **Use minimum cell count** and uses `FV_MIN_CELLS` per conduit | `FV_CELL_LENGTH` |
| **Min cells per conduit** | Floor on cells per conduit | `FV_MIN_CELLS` |
| **CFL number** | Courant number the explicit substep targets | `FV_CFL` |
| **Riemann solver** | HLLC or HLL | `FV_RIEMANN` |
| **Spatial order** | 1st order, or 2nd order (MUSCL-Hancock) | `FV_ORDER` |
| **Slope limiter** | Minmod / van Leer / Superbee — enabled only at 2nd order | `FV_LIMITER` |
| **Time integration** | Euler, RK2, or native Backward Euler (experimental, when supported by the loaded engine). Changing **Spatial order** selects Euler for 1st order and RK2 for 2nd, unless you have picked one | `FV_TIME_INTEGRATION` |
| **Slot celerity** | Preissmann-slot pressure-wave celerity | `FV_SLOT_CELERITY` |
| **Pressure closure** | SLOT (Preissmann) or TPA — TPA carries a signed pressure head so sub-atmospheric full-pipe flow is representable | `FV_PRESSURE_CLOSURE` |
| **Implicit pressurized head solve (experimental)** | Solves surcharged-cell heads implicitly; CPU backend only and local time stepping stands down while it engages | `FV_PRESSURIZED_IMPLICIT` |
| **Structure coupling** | Re-evaluate weir / orifice / pump flows **Every substep** or **Every routing step** | `FV_STRUCTURE_COUPLING` |

Deliberately not on this page: `FV_SCALAR_SCHEME` (its only consumer is the
Eulerian ARD transport engine, so it lives on *Quality & Transport*) and
`FV_DISPERSION`, which is inert on every path — the engine warns at open when a
deck sets it. Decks that set the retired `FV_NODE_COUPLING`, `FV_NODE_DT`,
`FV_NODE_PICARD` or `VIRTUAL_JUNCTION_MOMENTUM FULL` still open; the engine
warns once and uses the built-in behavior.

\fig{18_fv_groups.png, The finite-volume solver and performance groups enabled under FV routing}

**Finite volume stepping** — also FV-only. These choose how the scheme steps,
so they can change results; where the solver runs is chosen on
*System / Performance* (**Compute backends**):

| Control | Options / meaning | Writes |
| --- | --- | --- |
| **Compact dry-cell storage (FV_COMPACTION)** | Skip fully dry reaches in the substep loop | `FV_COMPACTION` |
| **Local time stepping (FV_LTS)** | Advance slow cells with larger substeps grouped in tiers | `FV_LTS` |
| **LTS max tiers** | Cap on the tier spread; enabled only while LTS is on | `FV_LTS_MAX_TIERS` |
| **Keep newly surcharged pipe cells on the finest tier (FV_LTS_CROWN_TIER)** | Checked (YES, the default): a closed-pipe cell whose water has just risen past its crown steps on the finest tier for its next eight re-tiers, so its pressure head does not overshoot; unchecked (NO) keeps the coarser tier of its free-surface speed. Enabled only while LTS is on and the installed engine reports the key | `FV_LTS_CROWN_TIER` |
| **CFL census interval** | Substeps between full Courant re-surveys; 1 = every substep | `FV_CFL_CENSUS_INTERVAL` |

With a device backend selected for the 1D solver, **Compact dry-cell storage**,
**Local time stepping** and **Structure coupling** are shown disabled: that
backend steps globally with every cell active and holds structure flows over
each routing step. Their saved values are kept and take effect again on the CPU.

**Native Backward Euler preview**

Choose **Routing & Hydraulics → Finite Volume → Time integration → Backward Euler (native, experimental)**. The choice is available only when the loaded engine advertises it through its read-only `FV_IMPLICIT_SCHEMA` contract. It selects the native coupled implicit water solver and preserves the physical conduit cells and slot celerity.

Choosing it prepares first-order SLOT, CPU, local time stepping off, pressure-only implicit solve off, steady skips off and unsteady friction off in the dialog. These are pending edits: Apply/OK commits them together through the existing configuration history, while Cancel leaves them unapplied. The advanced controls are on the **Implicit FV** tab and accept scientific notation. Their tolerance units are the engine's internal feet, cubic feet and seconds, as labeled, even in SI projects.

The native linear method can use chain condensation with GMRES fallback, or full GMRES, with block or scalar ILU(0). Both are developed in the engine. PCG and multigrid are not selectable because they are not implemented for this nonsymmetric coupled system. A chain-condensation fallback is another native implicit linear solve; it never switches the time integrator to explicit FV.

This preview currently admits closed conduits, ordinary algebraic junctions, supported physical storage, fixed outfalls and the qualified in-memory water-source profile. It rejects unsupported combinations at initialization. Full FV parity remains unfinished: open channels, structures/controls, flooding, heat, solute, multispecies, 1D–2D coupling and disk restart are not supported by this preview. Dry-junction startup and very shallow dry-front qualification also remain open. The existing explicit solver retains those features.

On a rerun, the GUI preserves the previous native `.out` in a numbered `.previous-native-*` sibling before opening a fresh native output. An incompatible-model rejection during initialization leaves existing results in place.

The run log records the actual native runtime, physical cell count, accepted/rejected steps, Newton/GMRES work and final residuals through `FV_IMPLICIT_DIAGNOSTICS`. A rejected window does not publish partial hydraulic state or receipts, and the GUI reports an engine error. The separate **Implicit pressurized head solve** checkbox is an existing explicit-FV option and does not select this solver.

#### Unsteady Friction

Its own tab, because both the dynamic-wave and the finite-volume solvers consume
it — it belongs to neither alone.

| Control | Options / meaning | Writes |
| --- | --- | --- |
| **Method** | None, or Vitkovsky (instantaneous-acceleration model) | `UNSTEADY_FRICTION` |
| **Coefficient k3** | Brunone-type coefficient; enabled only when a method is selected | `UF_K3` |

### Quality & Transport

\fig{18_quality_transport.png, The Quality & Transport page — the QUALITY_SOLVER header above four contextual tabs}

The sidebar remains available on a new model so that water age and heat
transport can be enabled. Individual solver tabs follow their prerequisites.
The transport matrix previews pending choices as **Planned**. Saved child
switches can remain On while their parent is Off; these display **Inactive**
and retain their values for later use.

**Solver** sits in a page header above the tab bar, for the same reason **Flow
routing** does on *Routing & Hydraulics*: it gates two of the four tabs.

| Control | Options | Writes |
| --- | --- | --- |
| **Solver** | Legacy (complete mix) / Eulerian ARD (advection–reaction–dispersion) / Lagrangian (LARD) | `QUALITY_SOLVER` |

| Tab | Enabled when |
| --- | --- |
| **General** | always — what applies under every solver, as *Routing* does on *Routing & Hydraulics* |
| **Eulerian ARD** | Solver is Eulerian ARD |
| **Lagrangian (LARD)** | Solver is Lagrangian |
| **Reserved Species** | always |

Every key is written whatever the solver selection, so you can configure LARD
before switching to it and the settings survive.

#### General

**Boundary quality**

| Control | Options | Writes |
| --- | --- | --- |
| **Outfall backflow** | Hold last concentration (legacy) or Fresh (zero concentration and age) | `OUTFALL_BACKFLOW_QUALITY` |

Under **Hold last** an outfall re-injects its held state, and under water age
that water keeps aging with the clock, so a permanently supplying outfall grows
old without bound. **Fresh** makes a supplying outfall behave like an
EPANET-style reservoir.

#### Eulerian ARD

| Control | Options | Writes |
| --- | --- | --- |
| **Scalar scheme** | MUSCL / Upwind / QUICKEST-ULTIMATE | `FV_SCALAR_SCHEME` |
| **Dispersion** | Off / Fischer (from the hydraulics) / Fixed coefficient | `[TRANSPORT_OPTIONS] DISPERSION` |
| **Coefficient** | The coefficient for Fixed, in ft²/s or m²/s by the flow units | `[TRANSPORT_OPTIONS] DISPERSION` |
| **Transport cell spacing** | Length of the transport cells, in ft or m; 0 lets the engine choose | `[TRANSPORT_OPTIONS] TARGET_DX` |
| **Detailed output** | CSV file for per-cell transport results; empty turns it off. A relative path is taken from the folder the program runs in; **Browse…** gives a full path | `[TRANSPORT_OPTIONS] DETAILED_OUTPUT` |

Below the form are three tables, each with **Add** and **Remove** buttons:

| Table | Columns | Writes |
| --- | --- | --- |
| **Conduit dispersion** | Conduit, Coefficient: replaces the global dispersion on that conduit | `[CONDUIT_DISPERSION]` |
| **Boundaries** | Node, Species, Value from (Constant or Time series), Concentration, Time series: the concentration of water entering at that node | `[TRANSPORT_BOUNDARIES]` |
| **Sources** | Conduit, Species, Value from, Rate (mass/s; a negative rate extracts), Time series: a source spread along that conduit | `[TRANSPORT_SOURCES]` |

Boundaries and sources apply to the species of the Reaction System. Pollutants
are not offered: they enter through inflows, dry-weather flow and washoff. With
no Reaction System species, the tab says so and the two tables cannot add rows.

**Apply** first checks every row and names the first one that is wrong: an
element that is not in the model (or not a conduit), a species that is not a
Reaction System species, a missing time series, a negative concentration or
coefficient, or two rows for the same element and species. Nothing is written
until every row passes. One **Undo** takes back the whole Apply.

These settings are saved in the model's transport file, which the line at the
top of the tab names. The first Apply that sets one registers
`<model name>.ard` beside the model (`model.ard` for a model not yet saved) in
`[PROCESS_COMPONENTS]`; saving the model writes the file. To use another file,
edit the row on the *Files / Output / Plugins* page. A transport file's
`SCALAR_SCHEME` overrides the combo above.

#### Lagrangian (LARD)

| Control | Meaning | Writes |
| --- | --- | --- |
| **Quality step** | Transport substep in seconds; 0 follows the routing step | `QUALITY_STEP` |
| **Max segments per link** | Segment slab capacity per link | `MAX_SEGMENTS_PER_LINK` |
| **Dispersion** | Off, or RWPT (random-walk particle tracking) | `DISPERSION` |
| **RWPT seed** | Deterministic seed — the same seed reproduces a run bit-for-bit at any thread count; enabled only under RWPT | `RWPT_SEED` |

#### Reserved Species

| Control | Meaning | Writes |
| --- | --- | --- |
| **Track water age** | Adds the reserved `__WATER_AGE__` species, reported in hours | `WATER_AGE` |
| **Simulate heat transport** | Adds the reserved `__TEMPERATURE__` species, reported in °C | `HEAT_TRANSPORT` |
| **Edit Source Ages...** | Opens the Water Age Sources editor — writes straight to the engine with its own OK/Cancel | `[WATER_AGE_SOURCES]` |
| **Edit Initial Quality...** | Opens the per-element Initial Quality editor — likewise | `[INITIAL_QUALITY]` |

`QUALITY_SOLVER` and `WATER_AGE` are written together on save: a deck carrying
`WATER_AGE ON` without its transport-engine line reopens with age tracking
silently off. See \ref manual_water_quality for the editors these two buttons
open.

### System / Performance

\fig{18_performance.png, The System / Performance page with the thread spin and the effective-thread summary}

| Control | Meaning | Writes |
| --- | --- | --- |
| **Worker threads** | OpenMP team size for the 1D and 2D solvers. **0 = auto**, and the spin's special value reads *auto* | `THREADS` |

Under the spin is a live **Effective threads** line reporting what the engine
would actually use for the general, dynamic-wave and 2D teams at the requested
count — read from the engine, so it never re-implements its heuristics. Asking
for more threads than the machine has logical processors is allowed but flagged
with a warning glyph, as is exceeding the performance-core count on a machine
that has efficiency cores. The tooltip summarizes the machine's logical CPUs,
performance cores, any `OMP_NUM_THREADS` / affinity limit, and whether a 2D
Kokkos backend has already fixed its thread count for this process.

**Apply fast preset** sets **Worker threads** to the machine's performance-core
count and **Minimum step** (on *Routing & Hydraulics*) to 1.0 s — the
conservative speed recipe for 1D–2D coupled runs, roughly 2.6× faster with mass
balance as good as or better than the default. It only fills in the controls;
you still press Apply or OK to commit.

The `IGNORE_*` flags are on *Models / Processes*, not here — they are about
*which* models run, not how fast.

**Compute backends** — where each solver runs. Both choices are saved with the
model (in the input file and in a GeoPackage project).

| Control | Options | Writes |
| --- | --- | --- |
| **1D finite volume network** | CPU / OpenMP (Kokkos) / CUDA / HIP / SYCL | `FV_BACKEND` |
| **2D surface** | Auto (CPU in GUI) / CPU (built-in marcher) / OpenMP (Kokkos) / CUDA / HIP / SYCL | `[2D_OPTIONS] BACKEND` |

The two are independent: a model can run its pipe network on a GPU and its mesh
on the CPU, or the reverse. An item marked **(not installed)** names a backend
this machine cannot use; its tooltip gives the engine's reason (no plugin, a
plugin built for a different engine, or no device). It stays selectable, because
a model made on another machine may ask for it, and such a model still runs: the
engine uses the CPU solver and says so in the run log.

*1D finite volume network* is enabled only under FV routing. **CPU** is the
built-in solver. The others run the solver's substep loop on a Kokkos plugin,
which differs from the CPU solver in two ways that the note under the control
repeats: it steps globally with every cell active (no local time stepping, no
dry-cell compaction), and it holds pump, weir, orifice and outlet flows and
outfall stages over each routing step. A model whose structures need the
substep cadence should stay on the CPU. The plugin covers first order, forward
Euler and both pressure closures (slot and TPA) without quality routing; for any
other model the note
names every option outside its scope at once and the CPU solver runs. Conduit
evaporation, conduit seepage and the `[REPORT]` `LINK_STEPS` table are named too,
because each sends the routing steps to the CPU loop. The note is the engine's
answer for the applied options, so after an edit to one of them it adds *Apply to
re-check*. The run log says when a requested backend was not used. There is no
*Auto* item: the engine's `AUTO` runs the CPU solver at any mesh size, so a model
saved with `AUTO` shows **CPU** and keeps `AUTO` until the control is edited.
The run report's *FV Solver Statistics* block names the backend that ran. The
`OPENSWMM_FV_BACKEND` environment variable overrides the setting.

*2D surface* is enabled only while the 2D module is on (*Models / Processes ›
Modules*), like the *2D Surface Routing* page. **Auto** uses the built-in CPU
marcher for runs started from the application (other engine clients may pick an
installed accelerator above a mesh-size floor). A named backend loads that plugin outright; if it is missing
or has no usable device the run falls back to CPU with a notice. The
`OPENSWMM_2D_BACKEND` environment variable overrides the setting.

**GPU device (this computer)** — which GPU the CUDA, HIP and SYCL backends of
both solvers start on, for a machine with more than one. The group appears only
when a GPU backend sees a device. **Default (first device)** leaves the choice to
the backend; every other item names the backend, the device number, the card,
its memory and its PCI address. A card the installed plugin cannot run on (for
example, one older than the architectures the plugin was built for) is grayed
out, and its tooltip gives the reason. The choice is kept on this computer, not
in the model. A GPU backend stays on the device it started on until the
application restarts, so after a change the note says which device this session
runs on; the run log names the device, and a run that asks for another one gets
a warning. The `OPENSWMM_GPU_DEVICE` environment variable overrides the choice,
and `openswmm --list-devices` lists the devices from the command line.

### Spatial & CRS

\fig{18_spatial_crs.png, The Spatial & CRS page showing the layer CRS and the model extent}

| Control | What it shows | Writes |
| --- | --- | --- |
| **Layer CRS** | Read-only authority code of the layer's stored CRS, e.g. `EPSG:6595`, or *(local)* / *(none)* | — |
| **Change…** | Opens the CRS picker; applies the choice to the layer and to `[OPTIONS] CRS` | `CRS` |
| **Detect from coordinates** | Inspects the model extent and suggests `EPSG:4326` when every coordinate falls inside geographic bounds; non-destructive | — |
| **Model extent** | Read-only `X: [min, max]   Y: [min, max]` in the stored CRS | — |

Changing the CRS here updates the *stored* CRS — it does **not** transform
coordinates. To permanently reproject a model, use the CRS button in the status
bar (see \ref manual_crs).

### Mesh

\fig{18_mesh_page.png, The Mesh page with the terrain-bowl input’s embedded inline mesh selected; external .2dm files appear in the same list when present}

This page picks which 2D mesh configuration the engine reads. It lists every
`*.2dm` file sitting next to the project `.inp`, plus a synthetic
**(Inline mesh — embedded in project .inp)** row when the deck itself carries
`[2D_VERTICES]` and `[2D_TRIANGLES]`. Above the list is the search directory;
below it is the active reference read from `[2D_MESH_FILE]`.

| Button | What it does |
| --- | --- |
| **Set Active** | Patches `[2D_MESH_FILE]` to point at the selected configuration (or removes the reference when the inline row is chosen) |
| **Remove** | Deletes the selected `.2dm` from disk |
| **Import…** | Browses for a `.2dm` anywhere on disk, copies it into the project folder and loads it as the active mesh; needs a project window |
| **Refresh** | Re-scans the directory and re-reads the reference |

New meshes are created with **Generate Mesh** — see \ref manual_2d_mesh.

### 2D Surface Routing

This page exists only in a build compiled with the 2D module, and the sidebar
row is selectable only while **2D Surface Routing** is checked on *Models /
Processes* › *Modules*. Every key here is stored in `[2D_OPTIONS]`. Where the
project has no value for a key, the page shows the corresponding default from
*Preferences* › *Simulation Defaults* › the **2D** tabs
(\ref manual_preferences) — the same value **File → New** would synthesize.

Seven tabs: **Hydrodynamics**, **Adaptive Mesh**, **Wetting & Drying**, **Coupling**,
**Processes**, **Wind** and **Transport**. Output controls are under **Files / Output / Plugins → Output →
2D Results**; the 2D compute backend is under **System / Performance →
Compute backends**.

\fig{18_2d_options.png, The 2D Surface Routing page — the Hydrodynamics tab with the explicit marcher}

#### Hydrodynamics

**Time stepping**

| Control | Meaning | Writes |
| --- | --- | --- |
| **Max timestep** | Upper bound on the marcher's CFL substeps and on the 1D↔2D co-advance batch | `MAX_TIMESTEP` |

**Explicit marcher** — the explicit marcher is the only 2D integrator in this
engine, so there is no solver selector; its momentum equation (local inertial,
full shallow-water or diffusive wave) chooses the face law.

| Control | Meaning | Writes |
| --- | --- | --- |
| **Momentum θ** | θ-weighting of the face discharge in the momentum update; 1.0 is the classic Bates scheme, below 1 damps thin-film checkerboarding | `THETA` |
| **Smoothing reference interval** | **Per-step smoothing** (zero) keeps the existing weight on every face step. A positive number of seconds makes θ the retention over that fixed interval, so shortening the routing step does not apply more smoothing per second. θ = 1 disables blending. This control is available when the selected engine supports it. | `THETA_REFERENCE_STEP` |
| **CFL number** | Courant safety factor α on each cell's stable step | `CFL_NUMBER` |
| **LTS tiers** | Local-timestepping tiers; cells march at power-of-two multiples of the finest step. 1 = a global timestep | `LTS_TIERS` |
| **Held-source landing** | Every step / At rebuilds and refreshes: when the rain, evaporation and infiltration held for inactive cells land as depth | `LAZY_SOURCE_LANDING` |
| **Movement threshold** | Cells shallower than this exchange no flow with their neighbors; rain, infiltration and evaporation still act on them, so thin films cost nothing until water must move. A cell starts moving water a little above the threshold and stops a little below it | `H_MOVE` |
| **Reconstruction order** | Full shallow-water only: 1 = first-order Godunov; 2 = MUSCL (Barth–Jespersen) reconstruction, which runs at one global timestep | `RECONSTRUCTION_ORDER` |
| **Order-2 time scheme** | Full shallow-water at order 2 only. **Single-stage (MUSCL-Hancock)** is the engine's default: it solves each face once per step instead of twice and runs on every backend; groundwater, live exchange and checkpoints treat it as single-stage, as at order 1. **Two-stage (SSP-RK2)** takes two stages per step and the RK2 coupling paths. The control is disabled for the other equations and at order 1, and hidden when the selected engine predates it. The engine writes the key for every order-2 model | `ORDER2_TIME_SCHEME` |
| **Flux precision** | Full shallow-water at order 1 on the OpenMP and GPU backends. **Double** is the default. **Single** is meant for graphics cards that are slow in double precision, such as GeForce; it changes results slightly, and water volumes stay in double precision. The CPU solver ignores it, and the report says whether it applied. Hidden when the selected engine does not have the option | `FLUX_PRECISION` |
| **Max Froude number** | Froude cap on face discharge — the supercritical guard | `FROUDE_MAX` |
| **Convective momentum flux (ADVECTION)** | Local inertial only: optionally include convective momentum flux at interior faces (Stelling–Duinmeijer staggered upwind). Full shallow-water includes it automatically; diffusive wave omits it. The checkbox is replaced by an explanatory message for those equations. | `ADVECTION` |

For a laboratory timestep study, a reference interval of 1 s with Momentum θ
0.8 retains 80% of the momentum difference over one second. The engine scales
that retention to each actual face step, including shorter steps at a coupling
window boundary. Keep the interval fixed while reducing the routing step;
changing both would change the numerical model during the comparison. Check
exchange rates, water levels and water balance as well as a quiet final window.
The reference interval is a numerical control and does not change the manhole's
discharge coefficients. The hydraulic reference explains the scaling in §9.5.1.

#### Optional Coriolis and horizontal turbulent mixing

The 2D Hydrodynamics tab offers independent **Coriolis effect** and **Horizontal turbulent mixing** controls. Both default to off. These options require **Full shallow-water**, **one timestep tier**, and the CPU solver. Coupled groundwater, heat, snow, species transport and node exchanges are not yet qualified with these options; the engine refuses such combinations.

Choose Coriolis **From latitude** and enter signed degrees north, or choose the advanced direct parameter input in inverse seconds. Latitude and parameter drafts are retained when changing mode; only the selected mode acts. No latitude is inferred from map coordinates or the heat configuration.

Smagorinsky is a depth-averaged horizontal subgrid mixing closure. It represents unresolved horizontal shear mixing while Manning's roughness remains the bed-friction model. Its dimensionless coefficient defaults to 0.10 when enabled; investigate 0.05–0.20 and mesh/timestep sensitivity. The filter width is the square root of each cell's area. It does not provide vertical turbulence or a three-dimensional LES. Wall and open-boundary turbulent traction is zero in this implementation.

**Background eddy viscosity (m²/s)** adds a constant horizontal eddy viscosity to the closure's value (`EDDY_VISCOSITY_BACKGROUND`, default 0). With a Smagorinsky coefficient of 0 it gives constant-viscosity mixing. On a fine mesh the Smagorinsky term alone can be far smaller than the mixing in a jet or shear layer, because its length scale is the cell rather than the shear-layer width. The background value is a model parameter, not a measured constant: report it and test sensitivity. A physically equivalent value grows with model scale (as length^1.5 under Froude similarity), so a value suited to a laboratory flume does not transfer to field scale. The row appears whenever a turbulence closure is selected; a stored value is kept but inactive when mixing is off. Engines without this option hide the row.

**Mixing length (depth)** uses the same mixing as Smagorinsky but with a shear-based mixing length set by the flow rather than the cell. The eddy viscosity is l² times the vorticity, where l is c times the water depth, capped at 0.41 times the distance to the nearest mesh boundary. **Mixing-length coefficient c** defaults to 0.5, the depth-averaged horizontal mixing length reported by Stansby (2003, 2006).

- Because the cell size does not enter, refining the mesh does not shrink the mixing the way it does with Smagorinsky.
- Because it acts on vorticity, smoothly converging or accelerating flow into an opening is not damped.
- It is intended for shallow flows, where horizontal eddies are limited by depth.
- The background viscosity still adds to it, and its viscosity and strain maps are written like Smagorinsky's.
- Engines without this closure do not offer it.

Select **Turbulent viscosity and strain** in the output variable list to write viscosity (m²/s) and strain rate (1/s) maps. These fields appear in the general 2D results variable selector when present. Old result files remain readable. Optional-process velocities are published from accepted cell momentum; edge discharges retain their flux/continuity meaning.

Enabling these processes selects conservative shared-face stresses, nonlinear stage checks and global stepping. Mixing may require shorter steps. The engine reports the effective Coriolis parameter, coefficient and filter convention; results files retain the corresponding metadata. The coefficient is not a universal calibration, and improved agreement at one gauge alone does not establish correctness.

Tangential friction on wall edges is an edge attribute rather than a routing
option; see \ref manual_wall_friction "Friction on selected wall edges".

#### Adaptive Mesh

Adaptive mesh refinement (AMR) runs a coarser mesh where the water allows and
returns to the authored cells where it does not. The authored mesh is the finest
level: **Dynamic** joins families of cells of the mesh's refinement tree
(`[2D_REFINEMENT]`) where the water is absent or calm and the terrain allows, and
splits them back as a front arrives. Results are written on the authored cells
either way; the results layer offers **Surface — Refinement level (derived)** to
show the level each cell ran at (\ref manual_2d_mesh). The tab is hidden when the
selected engine predates AMR.

| Control | Meaning | Writes |
|---|---|---|
| **Mode** | **Off** (default) runs the mesh as authored. **Dynamic** adapts the mesh during the run. Dynamic runs on the built-in CPU marcher; an accelerator backend without adaptive support is skipped with a note | `AMR` |
| **Refinement tree** | Read-only: the tree the run will see, as base cells, splits and depth. **Dynamic** is offered only when the mesh has a usable tree: generate the mesh with the terrain refinement method **Hierarchical (refinable)**. A model that already says Dynamic keeps it, and **OK** warns | — |
| **Terrain tolerance** | The bed-height mismatch a coarsened family may hide outright. Always meters, whatever the flow units (default 0.05 m) | `AMR_TERRAIN_TOL` |
| **Terrain ratio** | The share of a wet family's mean depth the terrain mismatch may also hide (default 0.25) | `AMR_TERRAIN_RATIO` |
| **Surface tolerance** | The spread of the children's water surfaces a family may hide, and the surface step that splits a coarse cell back. Always meters (default 0.002 m) | `AMR_SURFACE_TOL` |
| **Adapt every** | 2D steps between adapt checks (default 1) | `AMR_INTERVAL` |
| **Coarsest level** | The coarsest level a cell may reach: 0 is the base of the tree, the tree's depth keeps the authored mesh (default 0). The range follows the tree | `AMR_MIN_LEVEL` |

The engine stops a Dynamic run it cannot carry. The tab lists such settings and
where each is set, and **OK** warns before it applies them; nothing is changed for
you:

- order 2 with the two-stage RK2 time scheme (**Hydrodynamics**; the single-stage
  scheme runs);
- Coriolis or turbulent mixing (**Hydrodynamics** › **Optional momentum physics**);
- heat transport on the mesh (*Quality & Transport* › heat transport, and the
  **Temperature** box on **Transport**);
- 2D groundwater (**Processes**);
- mesh snow or frozen ground on the mesh;
- a mesh with quadrilateral cells, or a tree that no longer matches the cells
  (shown under **Refinement tree**).

A run that keeps engine checkpoints runs Dynamic as Off, with a report line.

#### Wetting & Drying

Everything that decides how a partially wet or drying cell is treated.

**Depth thresholds**

| Control | Meaning | Writes |
| --- | --- | --- |
| **Dry depth threshold** | Depth below which a cell is treated as dry, m | `DRY_DEPTH` |
| **Limiter epsilon** | Limiter regularization | `LIMITER_EPSILON` |
| **Flux head epsilon** | Head-difference regularization for the diffusive-wave flux, m | `FLUX_DH_EPS` |

**Cell closure**

| Control | Options | Writes |
| --- | --- | --- |
| **Cell closure** | Flat (η = z̄ + V/A, legacy) or VFR (planar-bed volume/free-surface) | `CELL_CLOSURE` |
| **Face reconstruction** | Mean (upwind cell depth, legacy) or VFR face (edge depth + wetting gate) | `FACE_RECONSTRUCTION` |
| **VFR min wet fraction** | Wetted-area-fraction floor that regularizes the VFR closure as a cell dries; used only under VFR | `VFR_MIN_WET_FRAC` |

Flat overstates the surface on sloped and stepped cells, which lets water climb
uphill and strand on slopes; VFR uses the exact planar-bed relation so a lake at
rest stays at rest. The VFR face reconstruction blocks flow across an edge whose
bed is above the water and pairs naturally with the VFR cell closure. Both work
on every backend.

#### Coupling

**1D ↔ 2D coupling**

| Control | Meaning | Writes |
| --- | --- | --- |
| **Coupling Cd** | Discharge coefficient at coupling points | `COUPLING_CD` |
| **Exchange interval** | How often exchange volumes are settled; the special value reads **Every routing step** (0) and the batching interval is clamped to [routing step, 60 s] | `COUPLING_SYNC` |
| **Lid blowout duration** | How long the lid of a sealed coupled MANHOLE, GRATE or CURB node (positive surcharge depth) stays blown out before it is capped again, 24:00:00 by default; 0 never caps it. A node's own **2D Blowout Duration** overrides it. See \ref manual_sealed_lids | `COUPLING_BLOWOUT_DURATION` |
| **Derive exchange areas automatically (COUPLING_AREA AUTO)** | Overrides every coupling point's exchange area with 1.25 × the largest connected conduit area, clamped 0.05–2 m²; explicit `AREA` values in the input are replaced while this is on | `COUPLING_AREA` |

Coupling every routing step gives the tightest feedback and is what
fill-and-spill ponds behind weirs and culverts need; a batching interval is much
faster on large meshes but its one-span feedback delay can ring on rapidly
filling ponds.

\fig{18_2d_coupling_tab.png, The Coupling tab of 2D Surface Routing with the exchange coefficient and interval}

#### Processes {#manual_2d_processes}

The 2D process switches — what the surface does with water besides move it.

| Control | Options | Writes |
| --- | --- | --- |
| **Rainfall mode** | Natural neighbor (all gages) / Nearest neighbor (closest gage) / System (uniform gage mean) / None (no direct rainfall) | `RAINFALL_MODE` |
| **By region…** | Opens a table that gives the cells of a region tag their own rain gage and factor; all other cells follow the rainfall mode. The button shows the number of rows. A tag on no cell stops the run at start | `[2D_RAINFALL]` |
| **Infiltration** | Automatic (on when per-cell rows exist) / On / Off | `INFILTRATION` |
| **Infiltration step** | *Same as wet-weather step*, or an explicit cadence | `INFIL_STEP` |
| **Default method** | None / Horton / Modified Horton / Green-Ampt / Modified Green-Ampt / Curve Number / Constant rate | `INFIL_DEFAULT_METHOD` |
| **Destination** | Lost / Subcatchment aquifer / 2D aquifer | `INFIL_DESTINATION` |
| **Infiltration memory** | What infiltrated / The held offer: what advances a cell's kernel history between rate refreshes | `INFIL_MEMORY` |
| **Evaporation** | Forced only / Project climate rate / Off | `EVAPORATION` |

Natural neighbor spatially interpolates every located gage onto each cell
(inverse-distance outside the gage hull). See \ref manual_2d_mesh for assigning
gages to cells, and **Edit per-cell infiltration…** on this tab for per-cell
methods and parameters.

**Groundwater (subsurface, experimental)** — the process *enables* for the two-zone
subsurface column under every mesh cell. The aquifer *parameters* are edited
in the **Groundwater** panel, opened with **Groundwater Panel** in the **Mesh
2D** tab's **Groundwater** process group (pick **Groundwater** in the **Process**
picker) or **Model → Mesh ▸ Groundwater Panel**. **Model Settings** in the same
group and this page write the same `[2D_AQUIFER_OPTIONS]` values.

| Control | Options | Writes |
| --- | --- | --- |
| **Subsurface** | Automatic (on when aquifer rows exist) / On / Off | `GROUNDWATER` |
| **Evapotranspiration** | Automatic / None / Capillary rise / Boundary ET / Both | `GW_ET` |

**Automatic ET** resolves to Both in MESH mode and None in PER_SUBCATCH
mode. Boundary ET uses project climate demand; wilting suction applies to
that boundary process. The climate-editor link opens its demand sources;
\ref manual_mesh_evaporation "Evaporation and groundwater ET on the mesh" says
which climate settings reach the mesh.

With **Subsurface** on, **Destination** above locks to the 2D aquifer:
infiltrated water enters the column under the cell, which is the mutual
exclusion the engine validates.

#### Wind {#manual_2d_wind}

Wind blowing over water drags the surface along and piles water up at the downwind
shore. **Wind pushes the 2D water surface** adds that drag to the 2D momentum. It is
off by default, and the tab is hidden when the selected engine does not have it.

| Control | Meaning | Writes |
| --- | --- | --- |
| **Wind pushes the 2D water surface** | Turns the wind on. The 2D surface then runs on the CPU solver | `WIND_STRESS` |
| **Wind comes from** | **Time series**: one wind over the whole mesh, from the two series below. **A program, during the run**: names no series; the surface stays calm until a program sets the wind for each cell through the API | — |
| **Speed at 10 m** | The wind speed series, and the units it is written in: m/s, knots, mph, ft/s or km/h | `WIND_SPEED_SERIES`, `WIND_SPEED_UNITS` |
| **Direction it blows from** | The direction series, in degrees clockwise from map north: 270 blows from the west and pushes water east. Between two values the wind turns the shorter way, so 350 to 10 passes through north | `WIND_DIRECTION_SERIES` |
| **Edit series…** | Opens the time series editor on the chosen series, or on a new one when none is chosen. **Cancel** in Simulation Options also undoes what you applied there | `[TIMESERIES]` |
| **Drag law** | **Wu (1982)**: the coefficient rises with the wind speed. **Constant coefficient**: one value at every speed | `WIND_DRAG` |
| **Largest coefficient** | Where Wu's law stops rising (default 0.0025) | `WIND_CD_MAX` |
| **Drag coefficient** | The constant coefficient (default 0.0013) | `WIND_CD` |
| **Full wind from depth** | The wind fades out in water shallower than this, to none at the dry depth. Always meters, whatever the flow units (default 0.1 m) | `WIND_MIN_DEPTH` |
| **Density of water**, **Air** | In kg/m³, whatever the flow units (defaults 1025 and 1.225). Use 1000 for fresh water | `WIND_WATER_DENSITY`, `WIND_AIR_DENSITY` |

**Strongest wind** checks the units and the direction before a run. It takes the
highest value in the speed series and shows it in m/s, with an arrow for the way the
water is pushed, the drag coefficient and the stress. A speed series in the wrong
units, or a direction the wrong way round, shows here at once.

**OK** asks for both series when the wind comes from time series. It warns, and
changes nothing for you, when the momentum equation is diffusive wave or the model
has no series of a chosen name: the engine stops such a run at the start. A run
started from the application cannot receive a wind from a program, so it stays calm
with that choice. The dynamic adaptive mesh takes the wind from series only. A model
saved with the wind off does not keep the other settings on this tab.

#### Transport {#manual_2d_transport}

What the mesh carries, and how it spreads.

| Control | Options | Writes |
| --- | --- | --- |
| **Transport on the mesh** | Four check boxes: Pollutants, MSX species, Water age, Temperature | `TRANSPORT_POLLUTANTS`, `TRANSPORT_MSX`, `TRANSPORT_AGE`, `TRANSPORT_TEMPERATURE` |
| **Dispersion coefficient (m²/s)** | One value for the whole mesh, the same in every direction; 0 (the default) is off. Always m²/s, whatever the flow units | `DISPERSION` |

The four **Transport on the mesh** boxes are the 2D column of the **Transport by
domain** matrix on *Models / Processes* — one model, two views, kept in step
while the dialog is open.

The dispersion coefficient applies to everything the mesh carries. It is separate
from conduit dispersion, which is set on the *Quality* page. Published estimates
scale with depth *h* times shear velocity *u\**, where
*u\** = √*g* · *n* · *U* / *h*^(1/6) in SI units (*n* Manning's roughness, *U*
velocity):

- across the flow, about 0.15 *h u\** in straight channels and 0.6 *h u\** in
  natural channels;
- along the flow, about 6 *h u\** (Elder, 1959).

Pollutants move between cells with first-order upwinding, which already spreads
them along the flow by roughly *U* × cell size ÷ 2. On most flood meshes that is
larger than the along-flow estimate, so start from the across-flow value and test
how sensitive the result is to it and to the cell size. The engine limits the
exchange where a time step is too long for the coefficient, and the run report
warns when it did. The Quality reference, chapter 10, gives the equations.

**Retired keys.** `MIN_TIMESTEP`, `REL_TOLERANCE`, `ABS_TOLERANCE`,
`MAX_CVODE_STEPS`, `MAX_KRYLOV_DIM`, `LINEAR_SOLVER`, `PRECONDITIONER`,
`JACOBIAN`, `ATOL_AREA_REF`, `COUPLING_INTERVAL`, `COUPLING_WINDOW`,
`ACTIVE_SET`, `ACTIVE_SET_HALO` and `MOMENTUM` configured the deleted
CVODE/ARKODE 2D stack. A deck that still carries them opens with a warning and
the keys are ignored; nothing on this page writes them. Older manuals and
tutorials that mention a CVODE solver, linear solver or preconditioner for the
2D module are describing a solver that no longer exists.

### Files / Output / Plugins

This page has three nested sub-tabs so the unrelated concerns do not compete for
vertical space.

\fig{18_files_subtab.png, The Files sub-tab with the secondary file references and the scheduled hot-start saves}

**Files sub-tab.** *Secondary file references (.inp [FILES] section)* — each row
is a path picker showing the path relative to the project directory, with a
browse button and, where applicable, a mode combo:

| Row | Mode combo | Writes |
| --- | --- | --- |
| **Rainfall** | (off) / USE / SAVE | `[FILES] RAINFALL` |
| **Runoff** | (off) / USE / SAVE | `[FILES] RUNOFF` |
| **RDII** | (off) / USE / SAVE | `[FILES] RDII` |
| **Inflows (USE only)** | — | `[FILES] USE INFLOWS` |
| **Outflows (SAVE only)** | — | `[FILES] SAVE OUTFLOWS` |
| **Hot-start file (USE)** | — | `[FILES] USE HOTSTART` |

Leave a row blank to omit it from `[FILES]`.
**Inspect…** beside **Hot-start file (USE)** opens the hot-start inspector on
that file: its header, what it carries and its per-object values, which you can
edit in an OpenSWMM file (see the hot-start section of \ref manual_running).

*Scheduled hot-start saves (.inp [FILES] SAVE HOTSTART)* — an uncapped table,
one row per save, with **Path**, **Datetime** and **Format** columns and **Add…**,
**Browse…**, **Remove**, **Move up** and **Move down**. Leave the Datetime cell
as *(end of run)* to write at the end of the simulation; otherwise the engine
writes the file from the state at the end of the first time step that reaches
that time, and not at all if the run ends first (the report then warns). All
three cells are always-open editors, so no click-to-edit is needed.

**Format** chooses the file written. *Native* is the OpenSWMM file, which also
keeps water age, reaction species, the aquifer with its species (and the 2D
surface state saved with it), LID units in storage nodes and snow; EPA SWMM 5
cannot read it. *Legacy* is always the SWMM 5 file; when OpenSWMM reads one it
restores the node, link and subcatchment state. *Auto*, the meaning of a row without a format
in the `.inp`, is the SWMM 5 file, or Native when storage nodes carry LID units.
A new row starts as Native when the model has state only the native file keeps
(water age, reaction species, an aquifer or storage-node LIDs) or a 2D mesh,
and as Auto otherwise. The **Hot-start file (USE)** row reads either format.

A scheduled save that cannot be written, for example because its folder does
not exist, stops the run with an error naming the file. A save never overwrites
an existing file that is not a hot-start file, such as a GeoPackage or an HDF5
file; keep restart states in those files with the group below.

*Restart from a saved state (.inp [RESTART])* — start the run from a state an
earlier run recorded in a GeoPackage or HDF5 file, and record this run's states
into such a file:

| Control | What it does |
| --- | --- |
| **Start from file** | GeoPackage or HDF5 file holding the saved state. Blank starts from the model's own initial conditions |
| **Run** | Run that saved the state, listed from the file. Blank uses the file's only run |
| **Saved state** | Record to start from, listed with the model date of the time step it holds, or **Latest complete**. Incomplete records are listed but cannot be chosen |
| **Mode** | *Use as initial conditions* starts this model at its own start date from the saved node, link and subcatchment state, with new mass balances. *Continue the original run* resumes it at the saved time with its clocks and balances |
| **Record into file** | GeoPackage or HDF5 file this run records its states into. Blank records none |
| **Record format** | GeoPackage or HDF5. It is never inferred from the file name; an existing file of another kind is left unchanged |
| **Record** | **At the end of the run**, **Every** an interval, and **At dates**, each taken at the end of the first time step that reaches it |
| **Keep the engine checkpoint so a later run can continue** | Needed for *Continue the original run* |

The status line under **Mode** says how many runs and complete saved states the
file holds, or why it cannot be read. The file is read in the background, so a
large file does not hold up the dialog, and reading it never changes it. When
the file is not available, the run and saved state you chose are kept.

When a run records with the engine checkpoint, each saved state also carries the
binary results written so far, so a run that continues from it writes the same
`.out` file as the uninterrupted run. Such a run starts a new `.out`: the
results of the previous run are kept beside it as `.out.previous-native-N`. A
continued run must write binary results exactly when its saved state carries
them. A run cannot start from both the hot-start file and a saved state. Every
run is given its own ID, and a run that started from a saved state records
which one in the file it records into and in a GeoPackage results file.

\fig{18_output_subtab.png, The Output sub-tab with writer combos and the report contents group}

**Output sub-tab.** Its secondary tabs are **General** and **2D Results**.
The 2D tab is available in builds with the 2D module and becomes
editable when that module is enabled on **Models / Processes → Modules**.

On **General**, *Writer / Container* selects which plugin drives each of the
three writer roles:

| Control | What it does |
| --- | --- |
| **Input writer** | Plugin that writes the model file; empty id = the built-in `.inp` writer |
| **Output writer** | Plugin that writes results; empty id = the built-in `.out` writer |
| **Report writer** | Plugin that writes the report; empty id = the built-in `.rpt` writer |
| **Single container (write input, output, and report to one file)** | Enabled only when the chosen input-writer plugin advertises all three roles for one extension (a GeoPackage, for instance); checking it locks the other two combos to that plugin |

Writer choices are stored separately for each role, including an explicit built-in
choice. Output paths and single-container mode travel with the model and project.
Single-container mode uses one destination for model configuration, results and
report data. Separate native `.out` and `.rpt` companions are also produced for
viewing results in the GUI.

HDF5 model saves now include the complete editable native configuration. Older
column-only HDF5 exports cannot be reopened because they omitted model fields.

*Report contents ([REPORT])* — what the engine prints to the `.rpt` text file.
This is independent of the **Reporting step** on *Dates & Times*, which controls
how often rows are written to the binary output.

| Check box | Writes |
| --- | --- |
| **Disable all reporting (DISABLED)** | `RPT_DISABLED` — grays out the six flags and the three selectors below, because none of them matter then |
| **Echo input summary (INPUT)** | `RPT_INPUT` |
| **Continuity errors (CONTINUITY)** | `RPT_CONTINUITY` — on by default |
| **Flow statistics (FLOWSTATS)** | `RPT_FLOWSTATS` — on by default |
| **Control rule actions (CONTROLS)** | `RPT_CONTROLS` |
| **Time-averaged results (AVERAGES)** | `RPT_AVERAGES` |
| **Conduit time step summary (LINK_STEPS)** | `RPT_LINK_STEPS` — adds the per-conduit *Conduit Time Step Summary* table (minimum / average / maximum local time step, percent of time in each step range, percent converged); off by default |
| **Report signed piezometric heads (sub-atmospheric)** | `REPORT_SIGNED_HEADS` — an `[OPTIONS]` key that shapes the `.out`, not the `.rpt`, so it stays live even when reporting is disabled |

Three element selectors — **Subcatchments**, **Nodes** and **Links** — each a
**None** / **All** / **Selected:** radio group plus a name list that is enabled
only under **Selected:**. The list accepts comma- or space-separated names and
round-trips comma-separated; an empty list collapses to `NONE`. They write
`RPT_SUBCATCHMENTS`, `RPT_NODES` and `RPT_LINKS`.

*Report file* and *Results output file* override the per-project `.rpt` and
`.out` paths. Leaving either blank derives the path from the input file (same
folder, matching extension). The **Browse…** filters follow the extension the
selected writer plugin advertises.

On **2D Results**, the output controls write `[2D_OPTIONS]` keys:

| Control | Meaning | Writes |
| --- | --- | --- |
| **Write 2D results to output (REPORT_2D)** | Enable 2D results output | `REPORT_2D` |
| **2D results file** | HDF5 destination; relative paths resolve against the input folder. Blank uses `<model>.2d.h5` | `OUTPUT_FILE` |
| **Precision** | Single (float32) or Double (float64) | `OUTPUT_PRECISION` |
| **Compression** | HDF5 compression level 0–9; 0 disables compression | `OUTPUT_COMPRESSION` |
| **2D report step** | Follow the reporting step or set a separate frame interval | `REPORT_2D_STEP` |
| **Variables** | Choose dataset groups or apply a preset; depth is required | `REPORT_2D_VARIABLES` |
| **Species** | All transported species or a selected subset | `REPORT_2D_SPECIES` |

The estimated output size updates with the selected fields, precision and run
schedule.

\fig{18_plugins_subtab.png, The Plugins sub-tab editing the model's PLUGINS section}

**Plugins sub-tab.** A two-column table over the model's `[PLUGINS]` section:

| Column | Contents |
| --- | --- |
| Plugin | The id of an installed plugin, an `id:version` pin, or a shared-library path |
| Arguments | Free-form whitespace-tokenized arguments passed to the plugin's initialization |

**Add** appends a blank row; **Remove** drops the current one. A row naming a
plugin that is statically linked into this build is annotated as such. The first
input-capable row provides a fallback for **File → Save As** when no explicit
input writer has been chosen. See \ref manual_plugins.

### Apply, OK and Cancel

- **Apply** validates, writes only the keys that changed, then re-reads them so
  the dialog shows whatever the engine actually accepted. The dialog stays open.
- **OK** does the same and closes.
- **Cancel** discards pending edits; the engine is untouched.

Validation runs before either write:

- **Blocking** — an `[EVENTS]` row with Start ≥ End, a plugin row with an empty
  plugin id, or a hot-start save row with an empty path. Apply and OK refuse
  until the highlighted row is fixed.
- **Non-blocking** — overlapping or out-of-window events, a `[REPORT]` selector
  set to **Selected** with an empty list (it will be written as `NONE`), or a
  `.rpt` / `.out` override whose parent directory does not exist. These appear
  as a Yes/No prompt so you can override deliberately.

An Apply or OK that wrote at least one key marks the project dirty.

### Component execution

Choose **Analysis → Component execution…** to select an execution arrangement
for the current project. **Native engine** remains the default. The component
choices run the complete model, split water, or split passive pollutant exchange
through a separately installed HydroCoupleComposer application. Select that
application. Neither SWMMVis nor the engine requires HydroCoupleSDK.

SWMMVis's installers ship the OpenSWMM engine's component libraries. They are
used when **Component library folder** is left empty, and the empty field shows
where they are. Enter a folder only to use component libraries from somewhere
else. The shipped folder holds its own copy of the engine library, so that
Composer loads nothing else of SWMMVis. The components are experimental: the 2D
surface runs on the CPU, a coupled run cannot be saved and resumed, and they
need HydroCoupleComposer 2, which has no released installer yet.

Execution settings and component identities are saved with the project. Host
application and library locations are local preferences. The normal **Run**
command saves pending edits, launches the chosen arrangement and reports its
progress in Simulation Status. Each component run creates a fresh
`<model>.component-runs/<run-id>` folder beside the input. A successful run opens
its normal network and mesh result layers; result paths are saved by the existing
project serializer. The original input's output paths are not repurposed.

The component validates the actual model profile before advancing. Split water
uses the qualified water-only profiles. Split pollutant uses the bounded serial
CPU, first-order, passive-storage profile with one pollutant in MG/L, UG/L or
#/L. Its material journal capacity must be an integer from 1 to 65536; unsupported
models, conflicting authored output declarations or exact-arithmetic refusals
produce diagnostics. Choosing an arrangement does not disable unsupported
physics or change its ownership.

Composer jobs currently do not support pause. Stop terminates the external run;
interrupted files remain available in that run folder but are not loaded as
finished results. Previous result layers remain available. A successful process
exit alone is insufficient: SWMMVis checks the matching completion event, final
component time, run manifest and declared result files before opening them.
Coordinated component restart and arbitrary foreign-graph editing remain
separate capabilities.

### Open in Composer

**Analysis → Open in Composer…** writes a composition from the saved model and
opens HydroCoupleComposer's window on it, so that you can add components and
connections there.

1. Set the Composer application once, in **Analysis → Component execution…**.
   Leave the component library folder empty to use the libraries shipped with
   SWMMVis.
2. Choose **Analysis → Open in Composer…**. Enter a name, pick the arrangement,
   and leave **Start from the current model** ticked to make the model the
   composition's core component. Unticked, the composition starts empty.
3. If the project has unsaved changes, SWMMVis asks to save it first: Composer
   is given the saved model, never the model in memory.
4. SWMMVis writes `compositions/<name>/composition.json` beside the model and
   starts Composer on it. A composition of the same name is never overwritten;
   choose another name.

The composition is built by the same code that builds a component run, and it
names the model by its full path on this computer. Composer's palette holds
the component library folder and every model component, adapter and workflow
installed from the catalogue (**Tools → Plugins…**) whose files still match
their receipt.

This version does not read a composition back: what you save in Composer is not
yet listed in the project or run from SWMMVis.

## Tips and gotchas

- **Only changed keys are written.** Apply without touching anything writes
  nothing and does not dirty the project.
- **The dialog re-reads after every Apply.** If the engine clamped or normalized
  a value, the control shows the clamped value — that is the engine's answer,
  not a display bug.
- **Active processes are inverted.** A *checked* box means the process runs; the
  `.inp` still carries the legacy `IGNORE_*` key.
- **Percent versus fraction.** The lateral and system flow tolerances are typed
  and read as percentages; the engine stores fractions and the dialog converts.
- **FV keys survive a router change.** They are only written under
  `FLOW_ROUTING FV`, but the dialog keeps them, so switching to dynamic wave and
  back does not lose your setup.
- **The 2D page is defaults-aware.** Keys the project never set show your **2D
  Defaults** from Preferences, not the engine's built-ins.
- **Water age needs its transport engine.** Ticking **Track water age** without
  selecting a transport solver that carries it produces a run with no age.
- **The Spatial page's buttons are inert in this build.** Use the status-bar CRS
  control instead.
- **The 2D CVODE knobs are gone.** If you are following an older document that
  tells you to tune a linear solver or preconditioner for the 2D module, ignore
  it — those keys are retired and only produce a warning.
- **`Ctrl+,` is Preferences, not this dialog.** Application-wide settings live in
  \ref manual_preferences; everything here belongs to the model.

## Related

- \ref manual_projects — projects, the `.oswp` sidecar and portability
- \ref manual_preferences — application settings and the 2D defaults this page falls back to
- \ref manual_crs — coordinate reference systems and reprojection
- \ref manual_hydrology — the process models this page selects
- \ref manual_hydraulics — the routing model and the objects it solves
- \ref manual_water_quality — pollutants, reaction systems, water age and heat
- \ref manual_2d_mesh — generating the mesh this page activates
- \ref manual_running — running a simulation and reading its status and report
- \ref manual_results — the output file the report options shape
- \ref manual_plugins — engine and GUI plugins
- \ref manual_performance — threads, backends and large-model tuning
- \ref manual_file_formats — the files referenced on the Files sub-tab
