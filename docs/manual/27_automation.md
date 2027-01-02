@page manual_automation 27 — Automation (Python)

## What you'll do

Run Python scripts against the models open in SWMMVis, write your own Analysis
Toolbox tools in Python, keep Python environments for your own packages, and
drive two or more engines in step with a coupling run. All of this comes from
the **SWMMVis Automation** extension (`openswmm.gui.python`), which ships with
its own Python.

## Where to find it

| Route | Opens |
|---|---|
| **Automation** ribbon tab → **Python** → **Check Python** | Starts Python and checks it against the application's engine |
| **Automation** → **Scripts and tools** → **Open Script** | A Python file in an editor tab |
| **Automation** → **Scripts and tools** → **New Tool** | A new tool file from a template |
| **Automation** → **Scripts and tools** → **New Coupling Run** | A new coupling driver from one of the shipped templates |
| **Automation** → **Panels** → **Workspace**, **Python Console**, **Analysis Toolbox** | Shows and raises that dock |
| **Tools → Preferences… → Extensions → Python** | Environments, their packages, the environment Python starts in, and the editor's save options |
| **Tools → Plugins…** | **SWMMVis Automation** under **SWMMVis extensions** on the **Installed** tab, with the tool packages it found |

The run commands (**Run Script**, **Run Interactive**, **Run Isolated** and
**Stop**) are on the editor's toolbar and in the **Workspace** dock.

The Automation docks start hidden. **Panels** → **Workspace** opens the
Workspace on the right side of the window, and **Python Console** opens the
console at the bottom with **Output**. SWMMVis keeps each dock where you
leave it, open or closed, the next time it starts.

## Step-by-step

### Installation

SWMMVis Automation is part of the SWMMVis installers for macOS (Apple silicon
and Intel), Windows x64 and Linux x86_64. It brings its own Python 3.13 with
NumPy, PySide6, the `openswmm` engine bindings and the `swmmvis` module, so
nothing else needs installing. It does not use a Python already on your
computer, and that Python does not see it. A SWMMVis built without the
extension has no **Automation** tab and does not list it in **Tools → Plugins…**.

| Platform | Extension | Its Python |
|---|---|---|
| macOS | `SWMMVis.app/Contents/MacOS/plugins/gui/libswmmvis_python.so` | `SWMMVis.app/Contents/Resources/swmmvis_python` |
| Windows | `plugins\gui\swmmvis_python.dll` beside `SWMMVis.exe` | `plugins\gui\swmmvis_python` |
| Linux | `plugins/gui/libswmmvis_python.so` beside the executable | `plugins/gui/swmmvis_python` |

The license texts of that Python and of every package in it are in
`licenses/openswmm.gui.python`: inside `SWMMVis.app/Contents/Resources` on macOS,
and under the installation's `share` folder on Windows and Linux.
`THIRD_PARTY_NOTICES.txt` there names each component and its license.

The extension is enabled and disabled like any other, in **Tools → Plugins…** or
**Preferences → Extensions → Installed** (see \ref manual_extensions);
**--no-extensions** also leaves it out.

### Starting Python

Starting SWMMVis loads no Python. Python starts the first time you use
**Check Python**, the **Python Console**, a run command or a Python tool. It
then checks that its `openswmm` bindings were built for the engine inside this
SWMMVis, and that the process holds one engine and at most one OpenMP runtime.
If the check passes, **Output** prints the engine's identity. If it fails,
Python stays off until SWMMVis restarts, and **Output** names the two engine
identities that differ.

Python starts once per session, in an environment (see
\ref manual_automation_environments "Environments"). The status bar shows
**Python 3.13 · environment `<name>`** before **Engine**: before Python starts,
the environment it will start in; afterwards, the one it runs in.

### Workspaces and trust

A workspace is a folder of scripts. The **Workspace** dock lists each open
project's workspace (`<project folder>/scripts` unless the project names
another), your own workspace (`<application data>/python/workspace`) and folders
you add with **Add Folder…**. For the chosen workspace it shows whether it is
trusted, its environment with a status chip, its files and its run
configurations.

**Open**, or a double-click, opens a file by its kind: a text or Python file in
the editor, a model (`.inp`) or project (`.oswp`) as **File → Open…** does,
anything else with the system's usual application. The context menu adds
**New File…**, **New Folder…**, **Rename…**, **Delete…** (to the Trash, after
asking), **Copy Path** and **Reveal in Finder** (Show in Explorer on Windows).

A workspace's scripts run, its tools appear and its requirements install only
after you trust it with the banner at the top of the dock. Trust is kept in
your own settings, never in the project, so a project you receive from someone
else arrives untrusted. Your own workspace is always trusted. A script outside
every workspace runs, because you chose that file.

A workspace can hold `swmmvis-workspace.json`, with a `name`, an `environment`
and `runs`: run configurations, each with a `name`, a `script`, a `mode`
(`job`, `interactive` or `isolated`) and `arguments` that become
`sys.argv[1:]`. **Sync** installs the workspace's `requirements.txt` into its
environment.

During a run, the script imports the modules beside it and those at the top of
its workspace. A script inside a package (folders with `__init__.py`) runs as
that package's module, so relative imports work. The workspace's own modules
are read again for each run, so an edit to a helper counts in the next run.

### Running scripts

Scripts run in one of three modes, one run at a time:

| Command | Runs | Stop |
|---|---|---|
| **Run Interactive** | On the window's own thread, in SWMMVis | Only where the code gives control back to SWMMVis |
| **Run Script** | As a job in SWMMVis, listed in **Simulation Status** | Raises `KeyboardInterrupt` at the next Python instruction |
| **Run Isolated** | In a separate Python process, on a snapshot of the active model | Ends the process (forcibly after 2 s) |

An interactive run holds the window until it finishes, and **Stop** cannot
interrupt code that does not return to SWMMVis. Use **Run Script** for
anything long.

Before an interactive run or a job, every project with an open model is
saved automatically. Each run prints to its own tab of the **Python Console**.
A traceback also goes to **Output**, located at the script line it came from;
double-click it to open the file at that line.

Every run keeps a record in `<workspace>/.swmmvis/runs/<UTC time>-<script>/`:
`run.json` (the script and its SHA-256, the mode, times, status, the Python,
package, engine and application versions), `stdout.log`, an `outputs/` folder
for the script's own files and, for isolated runs, the model snapshot. If
SWMMVis ends during a run, the next start marks that run `crashed` and says so
in **Output**.

### The `swmmvis` module

Scripts reach SWMMVis through `swmmvis`; anything about a model or its results
is an `openswmm.engine` object:

```python
from swmmvis import app

inst = app.active_instance()

with inst.solver(read=True) as s:                  # read the live model
    crest = s.links["W1"].weir.crest_height

with inst.native_edit("Raise weir crests") as s:   # one undo step
    for name in inst.selection.links:
        s.links[name].weir.crest_height = 1.2

run = inst.run(interactive=False)                  # shows in Simulation Status
run.wait()
res = run.results()                                # openswmm.engine.Results
app.plots.time_series(inst, "node", "J1", "depth")
```

| Name | What it does |
|---|---|
| `app.instances()`, `app.active_instance()` | The open models, and the active one |
| `inst.selection`, `inst.select(nodes=…, links=…, subcatchments=…, gages=…)` | Read or replace the selection |
| `inst.attributes(category, name)` | One object's attributes, as the property panels show them |
| `inst.solver(read=True)` | Lends the live engine for a `with` block; anything that would change the model raises `swmmvis.ReadOnlyError` |
| `inst.native_edit(label)` | Lends the engine for one edit: a clean exit is one undo step named `label`, an exception undoes it |
| `inst.apply(label, fn)` | Runs `fn(solver)` inside `native_edit(label)` on the window's thread; the way a job changes the model |
| `inst.snapshot()` | Writes a reviewable copy of the model's input; `snapshot.solver()` opens a private engine on it |
| `inst.run(interactive=False, overwrite=False, label=None)` | Runs the model as **Run** does; returns a run with `phase`, `error`, `wait()`, `artifacts` and `results()` |
| `app.plots.variables(inst, category)`, `app.plots.time_series(inst, category, name, variable)` | Result variables, and adding a series to the time-series plot |
| `app.tools.list()`, `app.tools.run(tool_id, **values)` | Python tools, and running one from a script |
| `swmmvis.current_run()` | The run in progress: `folder`, `outputs`, `mode`, `snapshot` and `progress(fraction, text)` |

A job cannot borrow the live engine: `inst.solver()` and `inst.native_edit()`
raise `swmmvis.GuiThreadError` there, so a job changes the model with
`inst.apply()`. Inside a `with` block, do not wait for runs. An isolated run has
no `swmmvis.app`: it opens `current_run().snapshot` with an ordinary
`openswmm.engine.Solver`.

The `openswmm` bindings inside SWMMVis use SWMMVis's own engine, so they do not
include the legacy packages `openswmm.output`, `openswmm.solver` and
`openswmm.legacy`. Importing one raises an `ImportError` that names
`openswmm.engine.Results` and `openswmm.engine.Solver`, which replace them.

### The editor and the Python Console

A Python file opens in an editor tab with line numbers, bracket matching,
auto-indent, comment toggle (`Ctrl+/`), find and replace (`Ctrl+F`) and go to
line (`Ctrl+L`). **Save** (`Ctrl+S`) formats the file with `ruff format`, writes
it, and checks it with `ruff check`: problems are underlined and listed in the
console's **Problems** tab. **Format on save** and **Lint on save** on the
**Python** preferences page turn these off. A workspace's `ruff.toml` or
`pyproject.toml` applies.

On the editor's toolbar, **Run** (`F5`), **Run Interactive** and
**Run Isolated** save the file first. **Run Cell** (`Ctrl+Return`) runs the
`# %%` cell around the cursor, and **Run Selection** (`Ctrl+Shift+Return`) the
selected lines; both run in the console's namespace, so they share names with
each other and with the console.

Completion (on `.` or `Ctrl+Space`), hover documentation, signature help,
**Go to Definition** (`F12`), **Rename** (`F2`) and **Organize Imports**
(`Alt+Shift+O`) offer the packages of the workspace's environment. A workspace
that is not trusted gets none of them.

An editor tab belongs to the model of the project whose workspace holds the
file (else to the active model), and the project reopens it with its cursor.
Closing a model closes its script tabs; text you have not saved is kept, and
it returns when you open the file again. Closing SWMMVis with unsaved scripts
asks first, naming the files: **Save All**, **Discard** or **Cancel**.

The **Python Console** dock sits with **Output**. Its tabs are **REPL**, one tab
per run, **Problems**, one per environment and one for the language server.
In **REPL**, type a statement and press Return; Up and Down walk the input
history.

### Environments {#manual_automation_environments}

An environment is a Python `venv` made from SWMMVis's own Python. It sees the
bundled packages and adds your own. Python never runs in the bundled Python
itself (the **base**), which stays read-only; when nothing else is chosen, the
first use makes an environment named `default` and starts there.

**Tools → Preferences… → Extensions → Python** lists the base and your
environments with their status:

| Status | Meaning |
|---|---|
| **Ready** | Usable |
| **Needs sync** | A line of the workspace's requirements is not installed |
| **Incompatible** | A bundled package is replaced, `openswmm` names another engine, or another Qt binding is importable |
| **Broken** | Not made from this SWMMVis's Python, or its Python does not start |

From there you create, clone, check, repair and remove environments, and under
**Packages** install, upgrade, uninstall and list packages. New environments go
to `<application data>/python/envs/<name>` unless you choose another empty
folder. The packages SWMMVis depends on (`openswmm`, `swmmvis`, `numpy`, `pip`,
`ruff` and `jedi-language-server`) cannot be replaced, from SWMMVis or from a
terminal. Package installs follow **Preferences → Extensions → Network**: offline
means no index is used, and pip uses the proxy SWMMVis uses.

**Start Python in** chooses the default environment. Python starts in the
environment the first open project's workspace names, else in the default. A
change after Python has started takes effect when SWMMVis restarts, and SWMMVis
says so. A script whose workspace uses another environment than the one Python
runs in asks whether to run it isolated in its own environment.

### Python tools

A Python tool is a function in a file in a workspace's `tools/` folder:

```python
from swmmvis import tool, params as p

@tool(title="Peak flow summary", toolset=["Results"], tags=["results", "statistics"])
def run(ctx, nodes: p.Objects("node", multiple=True), threshold: p.Float(0.5, unit="cms")):
    """Summarize peak flows at nodes."""
    ...
```

The tool appears in the **Analysis Toolbox** under **Python tools** → the
workspace's name → its toolset, with its tags, and its panel has one field per
parameter. Parameter types come from `swmmvis.params`: `Session`, `Objects`,
`Layer`, `Results1D`, `Results2D`, `FileIn`, `FileOut`, `FolderIn`, `FolderOut`,
`Float`, `Integer`, `Boolean`, `Text`, `Choice`, `DateTimeRange` and
`TimeSeriesName`. SWMMVis reads tools from the file's text without running it,
so the decorator's arguments must be literal values; a tool that cannot be read
is left out, and **Output** names its file and line. Saving the file updates the
toolbox.

**Run** in the tool's panel runs it as a job, or in its own process when
**Run isolated (separate process)** is checked. The run appears in the toolbox's
**History** with its progress, results and messages, and **Cancel** stops it.
The tool's first argument, `ctx`, has `progress()`, `message()`,
`result_value()`, `result_file()`, `result_layer()` (adds a layer to the
project) and `cancelled`.

**New Tool** writes a tool file from a template and opens it. **Save Script as
Tool**, in the editor's context menu, makes a tool that runs a script. An
installed Python package can also add tools through `swmmvis.tools` entry
points; they appear under its distribution's name and in **Tools → Plugins…**.

### Coupling runs

A coupling run drives two or more engines in step from a Python script, the
driver. It is a run configuration in `swmmvis-workspace.json`:

```json
{"name": "Exchange", "kind": "coupling", "driver": "coupling/exchange.py",
 "models": {"upstream": "../weir_model.inp", "downstream": "models/receiver.inp"},
 "interval": 300, "parameters": {"outfall": "O1", "cell": 0}, "mode": "isolated"}
```

Start it from **Python tools → Coupling** in the **Analysis Toolbox** or from the
**Workspace** dock. Each role's model is copied into the run's folder, as a
snapshot when the model is open in SWMMVis, so unsaved edits count. When the run
succeeds, each role's output is listed in **History**, and the output of a model
open in SWMMVis goes onto its map like a finished run's results.

In the driver, `swmmvis.coupling.config()` gives the roles, the interval and
the parameters, `solver(role)` makes an engine on a role's files, and
`windows(until)` yields the exchange windows and reports progress.

**New Coupling Run** copies one of the shipped templates into the workspace's
`coupling/` folder and adds a configuration with the active model as its first
role:

| Template | What it does |
|---|---|
| `external_inflow.py` | A linear reservoir in Python adds its outflow to a node each window |
| `control_loop.py` | Each window, a link's setting follows a node's depth |
| `split_peers.py` | The engine's native network and surface peers on one 2D model |
| `runtime_2d.py` | Sources into a model's 2D surface and groundwater, with their receipts |
| `two_engine_exchange.py` | An upstream model's outfall flows onto a downstream 2D surface, with a volume check |

A workspace can also hold a participant configuration (`"kind":
"participant"`): its **Attach** button in the **Workspace** dock adds Python
code that SWMMVis calls before and after each step of your own runs of the
model, until **Detach**.

## Tips and gotchas

- **Long scripts:** use **Run Script**, not **Run Interactive**. An interactive
  run holds the window, and **Stop** cannot interrupt it.
- **A received project's scripts do not run** until you trust its workspace in
  the **Workspace** dock.
- **`import openswmm.output` fails inside SWMMVis.** Read results with
  `openswmm.engine.Results` and run models with `openswmm.engine.Solver`.
- **A new default environment needs a restart** once Python has started.
- **pip refuses to replace `numpy` or `openswmm`** in an environment: SWMMVis's
  own versions are pinned so that scripts and the engine agree.

## Related

- \ref manual_extensions — enabling, disabling and troubleshooting extensions
- \ref manual_running — **Simulation Status**, where jobs and script-started runs appear
- \ref manual_results — results on the map
- \ref manual_time_series_plots — the plots `app.plots.time_series` adds to
- \ref manual_about — credits and licenses
