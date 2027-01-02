@page manual_hydraulics 14 — Hydraulics: Nodes, Links, Cross-Sections, Streets, Inlets and Controls

## What you'll do

Build the conveyance network — junctions, virtual and inlet junctions, outfalls,
dividers and storage units joined by conduits, pumps, orifices, weirs and
outlets — give the conduits cross-sections, transects or street sections, attach
inflows and treatment to the nodes, and drive the whole thing with control rules.

## Where to find it

| Task | Where |
|---|---|
| Add a node | **Model → Add Node → Add Junction / Add Virtual Junction / Add Inlet Junction / Add Outfall / Add Flow Divider / Add Storage** (ribbon **Model ▸ Nodes**) |
| Add a link | **Model → Add Link → Add Conduit / Add Pump / Add Orifice / Add Weir / Add Outlet** (ribbon **Model ▸ Links**) |
| Edit a selected object | Properties panel (right dock) or the object's attribute table |
| Cross-section / inlet usage | The **Cross Section** and **Inlets** property rows on a conduit → **Edit…** |
| Inflows / DWF / RDII / Treatment | The matching property rows on a node → **Edit…** |
| Transects | **Model → Data Objects → Transects…** |
| Streets | **Model → Data Objects → Streets…** (ribbon **Data ▸ Data Objects ▸ Street**) |
| Inlets | **Model → Data Objects → Inlets…** (ribbon **Data ▸ Data Objects ▸ Inlet**) |
| Control rules | **Model → Data Objects → Control Rules…** (ribbon **Data ▸ Data Objects ▸ Control Rule**) |
| Offset convention | The **Offsets: Depth ⇄ Elevation** toggle on the status bar |

Drawing and snapping the network on the map is covered in
\ref manual_map_editing; this chapter is the reference for what the objects
*are*.

\fig{14_model_ribbon_nodes_links.png, The Model ribbon tab with the node and link groups}

## Step-by-step

### Link offsets — Depth or Elevation

The status bar carries an **Offsets** toggle flanked by the labels
**Depth** and **Elevation**; the active side is shown bright. It writes the
`[OPTIONS]` key `LINK_OFFSETS` (`DEPTH` is the SWMM default and the unchecked
position). Flipping it changes the *convention*, and the property labels follow:
a conduit's rows read **Inlet Offset** / **Outlet Offset** in depth mode and
**Inlet Elevation** / **Outlet Elevation** in elevation mode; an orifice's or
outlet's single row reads **Offset** or **Elevation**.

The switch happens whether or not you convert; when the model already has links,
SWMMVis then offers to convert the existing offset values to the new convention
(matching legacy EPA SWMM behavior, which skips the prompt on an empty
network). Both the Properties panel and the attribute tables re-label and
re-value together.

\figtodo{14_offset_mode_toggle.png, The status-bar offset-mode toggle in elevation mode}

### Node types and their properties

Every node carries **Name**, **Node Type** (read-only), **Invert Elev.**,
**Tag**, **X Coordinate**, **Y Coordinate**, a read-only computed block
(**Crown Elev.**, **Full Volume**, **Connected Links**) and, after a run,
**Max Depth, Sim.**, **Max Overflow**, **Vol. Flooded** and **Time Flooded**.
Every node also carries the five compound rows — **External Inflows**,
**Dry Weather Flow**, **RDII**, **Pollutant Treatment** and the read-only
**Groundwater Sources** — plus **Initial Quality** and **User Flags**.

Each node type below is described the same way: what it is, when to use it,
how to add one, its property rows, and any behavior specific to the type.
Placing nodes on the map is covered in \ref manual_map_editing.

\figtodo{14_node_types_gallery.png, One of each node type on the map with its default marker — junction; outfall; divider; storage; virtual and inlet junctions}

#### Junction

**What it is.** The ordinary node of a drainage network — a manhole, a channel
confluence, any point where conduits meet. Runoff from subcatchments,
dry-weather flow, RDII and external inflows enter the network at junctions,
and the water level at a junction is the hydraulic grade line the attached
links see. When that level rises above the ground surface (the invert plus the
maximum depth) the junction floods: the excess either leaves the model or, when
ponding is allowed, sits over a ponded area until the network can take it back.

**When to use it.** Every manhole, pipe junction and channel confluence; any
point where flow enters the network; any change of pipe size or slope you want
a flood check on. Use a positive junction **Storage Area** for a constant-area manhole; use a **storage unit** for a pond or depth-varying storage geometry, an
**outfall** when it is the downstream boundary, and a **virtual junction** when
it is only a computational break in one continuous pipe.

**How to add one.** **Model → Add Node → Junction** (ribbon **Model ▸ Nodes**),
then click the map; clicking on a conduit inserts the junction into it — see
\ref manual_map_editing "placing a node".

**Properties.**

| Property | What it does | Writes |
|---|---|---|
| **Max Depth** | Depth from the invert to the ground surface; 0 lets the engine use the highest connecting crown | `[JUNCTIONS]` |
| **Initial Depth** | Water depth at the start of the run | `[JUNCTIONS]` |
| **Surcharge Depth** | Extra depth above the maximum depth that the node can hold under pressure before it floods — a sealed or bolted manhole cover | `[JUNCTIONS]` |
| **Storage Area** | Physical chamber area (ft²/m²); 0 retains legacy junction behavior. Positive area stores water below the rim, including above connected pipe crowns | Optional seventh `[JUNCTIONS]` field |
| **Ponded Area** | Surface area available to store floodwater above the rim when **Allow ponding at nodes** is enabled. For a 1D junction, an omitted or zero value means floodwater leaves the model | `[JUNCTIONS]` |

**Type-specific behavior.** Surcharge depth and ponded area are two different
answers to "what happens when the node is full". A surcharge depth keeps the
water *inside* the system, pressurized, until the head exceeds the ground plus
the surcharge depth; a ponded area lets the water *leave* the pipes, sit on the
surface, and drain back in as the network recovers. A node with a surcharge
depth does not start ponding until that depth is exceeded.

**Physical chamber storage.** In updated OpenSWMM 5.3.0 and 6.0.0, set **Storage Area** in Properties or the junction attribute table. The node keeps its junction symbol. Below the rim its volume is area × depth, including when connected pipes are surcharged. Above-rim shaft volume is capped; surface ponding uses **Ponded Area** separately. **Surcharge Depth** permits pressure head and does not lengthen the chamber. With ponding enabled, the pond starts at the rim; pressure allowance applies when ponding is off.

With the default **Storage Area** of zero, the solver uses legacy junction behavior. **Minimum Nodal Surface Area** (`MIN_SURFAREA`) sets the project-wide minimum area for computing changes in node depth. A positive junction **Storage Area** supplies the actual chamber area even when it is smaller than this minimum. Set a default Storage Area in Preferences → Object Defaults when creating many manholes.

Use dynamic-wave routing for 5.3.0; 6.0.0 also supports physical storage through its CPU finite-volume paths with zero Surcharge Depth. Use dynamic wave for above-rim pressure allowance. Dynamic Slot currently refuses positive chamber areas; select EXTRAN or SLOT instead. Kinematic/steady routing rejects positive Storage Area. Virtual and inlet junctions keep their zero-storage semantics. Stock EPA 5.2.4 and older workers do not support this field: the GUI refuses such a run, and stock-EPA export refuses to drop the volume. Use an updated worker when selecting 5.3.0. For very small chambers, use a shorter routing step and enough trials to resolve filling and drying. A run that cannot close the chamber water budget stops with a timestep/convergence message; the engine does not enlarge the area to make it run.

#### Virtual junction

**What it is.** A grade break inside an otherwise continuous pipe — a
computational point between two conduits, with no manhole, no storage and no
depth of its own. It carries only a name and an invert; everything else is
derived from the two attached conduits (max depth is the pipe crown, surcharge
depth and ponded area are zero), so it has **no** depth or ponding rows. The one
editable depth is **Max Depth, Display** — the optional `[VIRTUAL_JUNCTIONS]`
MaxDepth that supplies the ground line profile views draw. It feeds no
hydraulics.

**When to use it.** A change of slope, size or roughness along one pipe where
you want a profile point but no manhole, or a long pipe you want split for
finer results. Use a junction instead when the node must accept a third link,
real storage or 2D surface coupling. Virtual junctions require dynamic-wave
routing.

**How to add one.** **Model → Add Node → Virtual Junction** is a split tool:
click a conduit and the virtual junction is inserted there — see
\ref manual_map_editing "virtual junctions". An existing junction that sits
between two identical conduits can also be promoted with **Convert To ▸
Virtual Junction**.

**Properties.** Besides the shared node rows, only **Max Depth, Display**.
Point lateral inflows *are* allowed at a virtual junction, so the Inflows / DWF /
RDII / Treatment rows are present exactly as on a junction. Only 2D surface
coupling stays prohibited.

Deleting or re-fusing a virtual junction cascades like any other node delete —
its inflow, DWF and RDII rows are erased and any subcatchment that drained to
it loses its outlet — and the prompt names the counts before you commit.

**Type-specific behavior.** The rules a virtual junction must satisfy; the
message is shown verbatim when an edit is refused:

| Rule | Text |
|---|---|
| 609 | A virtual junction must connect exactly two conduits (no pumps; orifices; weirs or outlets) |
| 611 | The two conduits must have identical cross sections (shape; dimensions and barrels) |
| 613 | Both conduit offsets at the node must be zero (invert continuity) |
| 615 | The conduit inverts do not agree at the node |
| 617 | A virtual junction cannot be coupled to a 2D surface mesh (it has no opening) |
| 619 | Virtual junctions require dynamic-wave (`DYNWAVE`) flow routing |

#### Inlet junction

**What it is.** A virtual junction that also carries one street inlet of its
own — a grate, curb opening, combination or slotted drain at a real point on a
street conduit, capturing flow into a sewer node. Modeling the inlet as its own
node, rather than as an attribute of the street conduit, gives it a real
location: the gutter depth at the inlet is the node depth, it can flood above
the curb, and backflow from a surcharged capture node re-enters the street at
that point instead of at the end of the host conduit.

**When to use it.** Street inlets whose location, gutter depth and flooding
you want to see explicitly. For a simpler inlet booked at the downstream end
of a street conduit, use the conduit's **Inlets** row instead (*Inlet usage on
a conduit*, below); \ref tutorial_street_inlets puts the two side by side.

**How to add one.** By **splitting a STREET conduit** with **Model → Add Node →
Inlet Junction**, or by promoting an existing junction that sits between two
same-section STREET conduits (**Convert To ▸ Inlet Junction**). See
\ref manual_map_editing "inlet junctions".

**Properties.** It inherits the whole virtual-junction surface and adds:

| Property | What it does | Writes |
|---|---|---|
| **Inlet Design** | The `[INLETS]` design placed here | `[INLET_USAGE]` |
| **Capture Node** | The underdrain node that receives captured flow | `[INLET_USAGE]` |
| **Number of Inlets** | Inlets in the group | `[INLET_USAGE]` |
| **% Clogged** | Clogging fraction | `[INLET_USAGE]` |
| **Flow Restriction** | Maximum captured flow; 0 = unrestricted | `[INLET_USAGE]` |
| **Local Depression Height** / **Width** | Extra gutter depression at the inlet | `[INLET_USAGE]` |
| **Placement** | `AUTOMATIC` / `ON_GRADE` / `ON_SAG` | `[INLET_USAGE]` |
| **Approach Street** | Read-only — the street section of the host conduits | — |
| **Street Max Depth** | The optional `[INLET_JUNCTIONS]` MaxDepth — the flood threshold and the profile ground line; not read by the routing | `[INLET_JUNCTIONS]` |

**Type-specific behavior.** Because an inlet junction is also a virtual
junction, rules 609–619 apply, plus:

| Rule | Text |
|---|---|
| 623 | An inlet junction sits between two STREET conduits (RECT_OPEN or TRAPEZOIDAL for a drop inlet) |
| 625 | The inlet design named on this row does not exist |
| 627 | The capture node must be an existing node other than the inlet itself; and not a virtual or inlet junction |
| 629 | An inlet cannot be placed on both conduits of an inlet-junction pair |
| 633 | This inlet junction has no inlet design assigned |
| 635 | The inlet design is not compatible with the host's cross section |

Creation asks first rather than inserting a half-configured node: the **Inlet
Junction Setup** dialog collects the **Inlet Design** (with a "…" button that
opens the Inlet editor filtered to the gutter types), the **Capture Node** (the
list already excludes the host conduit's end nodes and every virtual or inlet
junction; its "…" button lets you click the node on the map instead — the
dialog is a floating panel, so the map stays live while it is open) and the
**Placement**. **OK** stays disabled until both identity fields are set,
because the engine rejects a partial usage row. The same map pick sits behind
the "…" of an existing inlet junction's **Capture Node** property row.
Link-drawing rejects
inlet junctions as endpoints exactly as it rejects virtual junctions.

\figtodo{14_inlet_junction_setup.png, The Inlet Junction Setup dialog}

\figtodo{14_inlet_junction_properties.png, Inlet junction property rows with the dashed capture-node connector on the map}

#### Outfall

**What it is.** The downstream boundary of the network — the point where water
leaves the model into a river, a lake, the sea or a treatment works. An outfall
has exactly one connecting link and no storage of its own; what it contributes
is the water-surface **stage** its link sees, which is how backwater from the
receiving water enters the model.

**When to use it.** Every point where the network discharges. If flow continues
downstream the node is a junction, not an outfall; a pond that discharges on is
a storage unit. An outfall cannot sit in the middle of a network.

**How to add one.** **Model → Add Node → Outfall** (ribbon **Model ▸ Nodes**),
then click the map. An outfall must end the network, so it cannot be inserted
into a conduit — see \ref manual_map_editing "placing a node".

**Properties.**

| Property | What it does | Writes |
|---|---|---|
| **Outfall Type** | `FREE` / `NORMAL` / `FIXED` / `TIDAL` / `TIMESERIES` — see below | `[OUTFALLS]` |
| **Stage Elev.** | Fixed stage — `FIXED` only | `[OUTFALLS]` |
| **Tidal Curve** | Tidal (hour → stage) curve picker — `TIDAL` only | `[OUTFALLS]` |
| **Stage Time Series** | Stage series picker — `TIMESERIES` only | `[OUTFALLS]` |
| **Flap Gate** | `NO` / `YES` — stops water flowing back from the receiving water into the network | `[OUTFALLS]` |

Outfalls have no depth or ponding rows.

**Type-specific behavior.** The stage source follows the type:

| Outfall Type | Stage used as the boundary |
|---|---|
| `FREE` | The lower of the critical and normal depth in the connecting link — no backwater from downstream |
| `NORMAL` | Normal depth in the connecting link |
| `FIXED` | A constant water-surface elevation (**Stage Elev.**) — a reservoir or pond at a known level |
| `TIDAL` | A stage that repeats every day from a tidal curve of hour against stage (**Tidal Curve**) |
| `TIMESERIES` | A stage that follows a time series (**Stage Time Series**) — a river or a measured downstream level |

When mapped to a 2D surface, `FREE` outfalls discharge without receiving surface
backwater or return flow. Other boundary types retain the existing surface-tailwater
interaction. **2D Discharge Spread** remains active for `FREE`; **2D Tailwater
Relaxation** is inactive and its stored value is retained when switching types.

The three stage rows follow the live **Outfall Type**: they enable and disable
as you change it, so an outfall never carries a stale stage source. The stage
only reaches upstream under dynamic-wave routing, which carries backwater;
under steady or kinematic-wave routing an outfall simply records what leaves.

#### Flow divider

**What it is.** A node that splits its inflow between two outgoing links
according to a rule you choose, rather than leaving the split to the
hydraulics. One of the two links is the *diverted* link; the other carries
whatever is not diverted. The split is only applied under **kinematic-wave**
routing — under dynamic-wave routing a divider behaves as a junction and the
two links share the flow hydraulically.

**When to use it.** A side-weir overflow into a relief sewer or a channel, a
cutoff that sends everything above a threshold down a bypass, or a diversion
you know as a table of diverted flow against inflow — when you are not running
dynamic wave. Under dynamic wave, model the overflow with a real weir or
orifice link instead and let the hydraulics split the flow.

\figtodo{14_flow_divider_concept.png, A kinematic-wave network with a flow divider sending overflow to a side channel — the diverted link highlighted}

**How to add one.** **Model → Add Node → Flow Divider** (ribbon **Model ▸
Nodes**), then click the map or an existing conduit, and draw the second
outgoing link afterwards — a divider needs exactly two. See
\ref manual_map_editing "placing a node".

**Properties.**

| Property | What it does | Writes |
|---|---|---|
| **Divider Type** | **Cutoff**, **Overflow**, **Tabular** or **Weir** — see below | `[DIVIDERS]` |
| **Max Depth**; **Initial Depth**; **Surcharge Depth**; **Ponded Area** | As for a junction | `[DIVIDERS]` |

\figtodo{14_flow_divider_properties.png, The Properties panel for a flow divider showing Divider Type and the depth rows}

**Type-specific behavior.** Each type decides the diverted flow differently:

| Divider Type | Diverted flow | Parameters |
|---|---|---|
| **Cutoff** | All inflow above a threshold is diverted; everything up to the threshold stays in the non-diverted link | Cutoff flow |
| **Overflow** | Whatever exceeds the capacity of the non-diverted link is diverted — the non-diverted link fills first | none |
| **Tabular** | A diversion curve gives the diverted flow as a function of the total inflow | Diversion curve |
| **Weir** | Diverted flow from a weir equation: nothing below the minimum flow, then rising with inflow up to the maximum depth, scaled by the weir coefficient | Minimum flow; maximum depth; weir coefficient |

**What you must do in the `.inp` in this release.** Only the **Divider Type**
and the depth rows have Properties-panel and attribute-table rows. The diverted
link and the type-specific parameters — the cutoff flow, the weir's minimum
flow, maximum depth and coefficient, the tabular diversion curve — have no rows
yet. They round-trip through the file untouched, so set them by editing the
node's line in the `[DIVIDERS]` section of the `.inp` (the file layout is in
\ref manual_file_formats) and reopen the model.

#### Storage unit

**What it is.** A node with real volume — a detention pond, a tank, a vault or
a pump wet well — whose water surface rises and falls as it fills and drains.
A stage–area relationship (a function, a table or a geometric shape) says how
much surface area the unit has at each depth, and so how depth maps to volume.
Evaporation and seepage act on the stored water, and the unit can host LID
layers (*Storage-node LID hydraulics*, below).

**When to use it.** Any node whose storage volume affects the result: ponds,
tanks, wet wells, the headwater of an orifice, weir or outlet. A manhole with
negligible volume is a junction, not a storage unit.

**How to add one.** **Model → Add Node → Storage** (ribbon **Model ▸ Nodes**),
then click the map or an existing conduit — see \ref manual_map_editing
"placing a node".

**Properties.**

| Property | What it does | Writes |
|---|---|---|
| **Max Depth**; **Initial Depth**; **Surcharge Depth**; **Ponded Area** | As for a junction | `[STORAGE]` |
| **Seepage Rate** | Bottom seepage | `[STORAGE]` |
| **Storage Shape** | `Tabular` / `Functional` / `Cylindrical` / `Conical` / `Paraboloid` / `Pyramidal` | `[STORAGE]` |
| **Storage Curve** | Depth–area curve picker — `Tabular` only | `[STORAGE]` / `[CURVES]` |
| **Functional Coeff. (A)**; **Functional Exponent (B)**; **Functional Constant (C)** | `Area = A·Depth^B + C` — `Functional` only | `[STORAGE]` |
| **Shape Param 1 / 2 / 3** | The three raw dimensions of a geometric shape | `[STORAGE]` |

**Type-specific behavior.** The stage–area relationship follows **Storage
Shape**:

- **Functional** — `Area = A·Depth^B + C` from the three coefficients; a quick
  way to describe a pond whose area grows with depth.
- **Tabular** — a **Storage Curve** of depth against surface area, for a
  surveyed pond or an irregular vault.
- **Cylindrical**, **Conical**, **Paraboloid**, **Pyramidal** — geometric shapes
  described by the three **Shape Param** rows.

The three shape-parameter rows carry generic labels because their meaning
depends on the shape; the row's tooltip and the Section View supply the specific
one:

| Shape | Param 1 | Param 2 | Param 3 |
|---|---|---|---|
| `CYLINDRICAL` | Major Axis Length | Minor Axis Width | — |
| `CONICAL` | Major Axis Length | Minor Axis Width | Side Slope (run/rise) |
| `PARABOLIC` (paraboloid) | Top Major Axis | Top Minor Axis | Height at Top Axes |
| `PYRAMIDAL` | Base Length | Base Width | Side Slope (run/rise) |

`TABULAR` and `FUNCTIONAL` use no raw dimensions. For the elliptical shapes the
first two parameters are the **full** axes, not semi-axes.

\figtodo{14_storage_shapes.png, Storage shape rows for a conical unit}

### Node coupling to a 2D mesh {#manual_node_2d_coupling}

Select a junction, divider, storage unit or outfall and use its Properties
panel to choose how it exchanges water with a 2D surface. **2D Coupleable**
and **2D Coupling Structure** describe the node's opening; the mesh must also
map that node to a cell or vertex. See \ref manual_2d_mesh for generating or
remapping those spatial connections.

\fig{14_coupling_structures.png, The five coupling structures in section with the keys each one uses}

| Property | What it does | Writes |
|---|---|---|
| **2D Coupleable** | Allows the node to participate in mesh coupling. Turning it off selects `NOT_COUPLEABLE` and clears its structure parameters; turning it back on restores the node class's default structure. | `[2D_NODE_COUPLING]` type |
| **2D Coupling Structure** | Chooses `NOT_COUPLEABLE`, `MANHOLE`, `GRATE`, `CURB`, `OPEN_STORAGE` or `OUTFALL_2D`, as allowed for the node class. Changing the structure clears its previous parameters. | `[2D_NODE_COUPLING]` type (`NONE`, `MANHOLE`, `GRATE`, `CURB`, `OPEN` or `OUTFALL`) |
| **2D Manhole Diameter** | Diameter of a MANHOLE opening, in project length units; must be positive. | `D` |
| **2D Weir Perimeter** | Weir crest length for GRATE, CURB or OPEN_STORAGE, in project length units; must be positive. | `PERIMETER` |
| **2D Opening Area** | Orifice/open area for GRATE, CURB or OPEN_STORAGE, in project area units; must be positive. | `AREA` |
| **2D Chamber Area** | 1D chamber plan area above the rim, in project area units; must be positive. | `CHAMBER_AREA` |
| **2D Lid Open Fraction** | Open fraction of the lid, greater than zero and at most one. | `LID_OPEN_FRACTION` |
| **2D Crest Policy** | `NODE_RIM`, `MESH_BED`, `CREST_MAX` or `CREST_MIN`; the last two choose the higher/lower elevation. `CREST_DEFAULT` leaves the policy at its structure default. This is a policy selector, not a numeric elevation. | `CREST` |
| **2D Exchange Law** | `ORIFICE` or `WEIR_ORIFICE`; `LAW_GLOBAL` inherits the global coupling law from Simulation Options. | `LAW` |
| **2D Coefficient Preset** | Selects `COEFFS_DEFAULT`, `RUBINATO2017`, `RUBINATO2017_LOWER` or `RUBINATO2017_UPPER` for WEIR_ORIFICE. `COEFFS_GLOBAL` inherits the global preset; individual coefficient rows override the selected preset. | `COEFFS` |
| **2D Free-Weir Coeff. (Cw)** | Positive free-weir coefficient override for WEIR_ORIFICE. | `CW` |
| **2D Submerged-Weir Coeff. (Csw)** | Positive submerged-weir coefficient override for WEIR_ORIFICE. | `CSW` |
| **2D Orifice Coeff. In (Coi)** | Positive surface-to-sewer orifice coefficient override for WEIR_ORIFICE. | `COI` |
| **2D Orifice Coeff. Out (Coo)** | Positive sewer-to-surface orifice coefficient override for WEIR_ORIFICE. | `COO` |
| **2D Law Regularization Head** | Positive head, in project length units, below which the WEIR_ORIFICE square-root laws bend to a finite slope. Default 0.02 m, a field scale; scale it with the structure on a laboratory rig. | `H_EPS` |
| **2D Blowout Duration (h:mm:ss)** | MANHOLE, GRATE and CURB only. How long the lid of a sealed node (positive **Surcharge Depth**) stays blown out before it is capped again: seconds or H:MM:SS, 0 never re-caps. Blank uses **Lid blowout duration** under Simulation Options → 2D → Coupling (24:00:00 by default). See \ref manual_sealed_lids. | `BLOWOUT_DURATION` |
| **2D Discharge Spread** | OUTFALL_2D discharge spread radius, in project length units; must be nonnegative. | `SPREAD` |
| **2D Tailwater Relaxation (s)** | OUTFALL_2D tailwater relaxation time in seconds; must be nonnegative. Inactive for `FREE` boundaries; the stored value is retained when switching types. | `TAILWATER_RELAX` |

The numeric rows are text fields: leave one blank to use the inherited or
structure default. Length/area labels carry the current project units, and
all supplied numbers must be finite. Structure parameters belong to
`[2D_NODE_COUPLING]`; edits are undoable. A legacy coupling-map **Cd** or
**Area**, when explicitly authored, retains precedence over the corresponding
resolved orifice coefficients or opening area.

The **2D Coupling** group is contextual: it lists the coupleable switch, the
structure and only the parameters that structure uses. A MANHOLE shows its
diameter; GRATE, CURB and OPEN_STORAGE show the weir perimeter and opening
area; every one of those structures shows the chamber area, lid fraction, crest
policy, exchange law, coefficient preset, the four coefficients, the law
regularization head and the blowout duration; OUTFALL_2D shows the discharge spread and, for non-FREE
boundaries, the tailwater relaxation. Not coupleable hides every parameter
row. A value authored for a row the structure does not use (for example a
diameter kept in the input file from an earlier GRATE row) stays visible but
read-only until the structure changes, which clears its parameters. The node
attribute tables apply the same rule: see @ref manual_attribute_tables.

The exchange law narrows the list further, because the engine reads the
structure's geometry and coefficients only under `WEIR_ORIFICE`. Under
`ORIFICE` (the engine default) the exchange uses the coupling map's **Cd** and
**Area**, or their defaults, with the gate at the rim and a fixed 2 cm
regularization head. So a node whose law is `ORIFICE` hides the diameter,
perimeter, opening area, lid fraction, crest policy, coefficient preset, the
four coefficients and the regularization head, and keeps the exchange law,
chamber area and blowout duration. The law is the node's own **2D Exchange Law**
when set, otherwise **Exchange law** under Simulation Options → 2D → Coupling.
Choose `WEIR_ORIFICE` in either place and those rows appear; an open Properties
panel follows a project law change at once. The crest policy gates no other
row; it is one of the rows that only `WEIR_ORIFICE` reads.
An outfall can use only OUTFALL_2D or NOT_COUPLEABLE; OPEN_STORAGE requires a
storage node. Ordinary junctions and dividers default to MANHOLE, storage units
to OPEN_STORAGE, and outfalls to OUTFALL_2D. Inlet and virtual junctions remain
excluded from mesh coupling as described above.

The five captures below come from the coupling structures teaching model
(`docs/manual/tutorials/models/coupling_structures.inp`), which maps one node of
each structure onto a small plaza mesh and sets `COUPLING_LAW WEIR_ORIFICE`, so
every row a structure uses is listed. Compare the rows each one lists.

\fig{14_node_coupling_manhole.png, A MANHOLE lists its diameter and the exchange rows but no perimeter or opening area}

\fig{14_node_coupling_grate.png, A GRATE lists its weir perimeter and opening area and no diameter}

\fig{14_node_coupling_curb.png, A CURB inlet with the RUBINATO2017 coefficient preset}

\fig{14_node_coupling_open_storage.png, OPEN_STORAGE on a storage node with its area and perimeter left to the storage curve}

\fig{14_node_coupling_outfall.png, An OUTFALL_2D on a NORMAL boundary lists the discharge spread and the tailwater relaxation}

#### How the structures exchange water

Under `WEIR_ORIFICE` every structure uses the same law with its own weir length
L, orifice area A and crest. When the surface is above the crest and the node
head is below it, water drains over a free weir (⅔·Cw·L·√(2g)·h^1.5) until the
opening runs full as a free orifice (Coi·A·√(2g·h)); a smooth minimum picks the
smaller of the two, so small heads behave as a weir and deep ponding as an
orifice. When the node head rises above the crest, the submerged forms (Csw and
the head difference) take over, and once the node head exceeds the surface the
flow reverses through the opening as an orifice with Coo. **2D Law
Regularization Head** rounds the square roots off below that head so the
exchange stays smooth as either side dries. **2D Crest Policy** chooses the
threshold: the rim (invert + MaxDepth), the mapped mesh bed, or the higher or
lower of the two. The legacy `ORIFICE` law instead uses the map row's Cd and area
with a gate at the rim.

\fig{14_coupling_exchange_regimes.png, Exchange discharge against head for the free weir; free orifice; submerged and surcharge regimes of a 1.2 m manhole; with the four crest policies}

#### Sealed lids and blowouts {#manual_sealed_lids}

A coupled MANHOLE, GRATE or CURB node with a positive
**Surcharge Depth** has a sealed lid. An OPEN_STORAGE structure has no lid: its
surcharge depth is ignored (the run log warns), and it ponds and exchanges at
the rim from the start, so it has no **2D Blowout Duration** row. While the lid holds, the node behaves
like a bolted cover: no water passes in either direction between the sewer
and the 2D surface, and the node pressurizes up to its rim plus the
surcharge depth. When the head reaches that level the lid blows out: the
head drops to the rim, and from then on the node exchanges with the mesh at
the rim, through the structure's law, and ponds on its 2D footprint like any
open coupled node.

The lid stays off for the node's **2D Blowout Duration**, or for **Lid
blowout duration** under Simulation Options → 2D → Coupling when the node
leaves it blank (24:00:00 by default; 0 keeps it off for the rest of the
run). When that time runs out the lid is capped again at once, whatever the
head: exchange with the mesh stops, water still ponded above the rim moves
onto the node's 2D cells in that step, and the node keeps its depth as the
pressure head of a sealed junction. If that head reaches the rim plus the
surcharge depth again, the lid blows out again and the count goes up. A node
that still passes a lot of water when it is capped can do this within a few
steps.

A node with a zero **Surcharge Depth** has no lid and couples exactly as
before. The status report lists every sealed node in a **Coupled Node
Blowout Summary** (blowouts, first blowout, hours blown and the state at the
end of the run), and the 2D results file carries each sealed node's state
(sealed or blown out) at every 2D reporting step. On the map a node
whose lid is blown out carries a red marker, live during a run and when you
play back the 2D results (see \ref manual_blown_out_lids).

\fig{14_sealed_lid_timeline.png, A sealed lid holds to the rim plus the surcharge depth; blows out; couples at the rim; and is capped again when the blowout duration ends}

### Storage-node LID hydraulics

Assign a **LID Control** and **LID Initial Saturation (%)** to the storage
node, then use **Model → LID Control** to edit its ordered layers. The node
footprint supplies layer areas. **Existing formulation (with backwater)** uses
five numerical cells per MEDIA layer; **Richards 1D** uses the configured
**Numerical cells per porous layer**. Dynamic Wave routes ordinary network links
and downstream heads.

The storage node's **Bottom Connection** row opens the **Node beds** page of
**Groundwater Tables**, focused on that node. Assign a storage-node **LID Control**
first; a node without one shows **No storage LID**. Choose **Bottom destination**:

| Choice | Meaning |
|---|---|
| **Keep current behavior** | Preserve the existing bottom-drainage and aquifer-bed behavior |
| **Sealed** | Prevent both local bottom loss and aquifer exchange |
| **Mesh aquifer** | Route bottom exchange through the assigned mesh-aquifer bed instead of local BOTTOM loss |

For **Mesh aquifer**, select the receiving cell, enable **Exchange**, and enter a
positive **Exchange area** in the displayed project area units. **Use current LID
footprint** copies the node's current geometric base area into that contact area;
use it again after changing the footprint. Review **Bed Kc** and **Bed thickness**:
a positive conductivity represents a semi-confining bed; zero represents direct
aquifer contact. Automatic bed rows are read-only. Press **Apply** to save the
reviewed connection before initializing the simulation. A single receiving cell
is a lumped contact, and Richards mesh coupling uses the CPU water-only solver.

Conventional subcatchment LIDs use one underdrain definition, with one
opening/closing threshold pair and an optional head-based discharge curve.
A storage-node LID supports any number of network connections at different
elevations. Configure each link's offset or LID outlet anchor separately;
use control rules to operate each controllable link independently. Orifices
used as valves accept settings from 0 (closed) to 1 (fully open), including
partial openings. The setting specifies opening, not a linear fraction of
discharge. This supports distinct drawdown, intermediate-release and
emergency-overflow paths with downstream-head feedback.

Choose **Richards 1D** in the LID editor to use the optional semi-discrete
column. Enter residual water content, retention alpha/n, pore connectivity
and positive specific storage for every porous material. The column owns
complete pore/elastic water and local pressure; the node owns surface
ponding. Each interface flux uses a signed total-head difference and both
materials' conductivity. Different materials use half-cell resistances in
series. Node HEAD/DEPTH then describes surface ponding, so review existing
control thresholds. Check cell count, routing step and ODE tolerance.
See \ref tutorial_lid_active_chain for reproducible examples.

The following equations describe **Existing formulation (with backwater)**.

For cell geometry G, retained fraction theta and porosity phi, total water
is the retained sum `sum(theta * G)` plus mobile pore water
`sum((phi - theta) * G * submerged_fraction)`. Reported node volume includes
both. Internal drainage transfers the same volume between these stores.

MEDIA drainage is `q = Ks * exp(-slope * (phi - theta))` above field capacity,
otherwise zero. **Conductivity slope** is dimensionless and nonnegative;
it is not an exponent. AGGREGATE drains at its specified conductivity.
SURFACE → first MEDIA entry uses modified Green–Ampt; for an existing ponded
front, capacity is `Ks * (1 + (suction + ponded_depth) * deficit / F)`.
The native routine handles F = 0 and supply limits. Actual ponded depth is
`theta_surface * thickness / surface_void_fraction`. Only accepted entry
advances infiltration history. All transfers use donor water and receiver
space limits, with explicit substeps at most one second.

A reversed link enters its physical port. A cell intersected by the mobile
table receives into mobile storage even when the inlet lies above that table;
only wholly exposed cells fill retained pore capacity. Partially submerged
cells continue draining retained excess; only fully submerged cells skip
free drainage. These consistent rules prevent retained water from accumulating
to porosity and producing a sudden head jump that a continuity check misses.
The rising mobile table fills
submerged pores and reconciles upper-zone infiltration deficit/wetness;
reverse inflow does not increment surface infiltration F. Full resaturation
clears the old front. Gradual recession tracks remaining moisture until
accepted surface entry starts the next approximate front. Previously submerged
cells retain field-capacity moisture. Dry recovery respects actual moisture
and is suppressed for an empty surface over a backwater-wetted upper zone.

Node HEAD/DEPTH follows the mobile table; surface ponding can be higher and
supplies the local overflow head. Use physical weir crests and layer-relative
anchors consistently. A depth-relief rule does not replace a surface overflow.
This model omits intercell matric-gradient redistribution and upward capillary
flow. Check smaller routing steps for both continuity and performance.
See \ref tutorial_lid_active_chain for equations, simulated figures and the
six-minute resaturation example, and \ref manual_water_quality for mass accounting.
Native V10 hotstarts save infiltration history and retained quality; compatible
older files reconstruct missing history and issue a continuation warning.

### Node compound editors — Inflows; DWF; RDII; Treatment

The four compound rows open one modal dialog showing the form matching the
row you opened. There are no tabs to switch between them: close the dialog
and open another compound row. Inflows, DWF and RDII have an existing-entry
table with **Remove Selected** and an add/update form below. Treatment is
an inline expression table. Changes apply immediately; closing does not undo
them. The property summary refreshes when the dialog closes.

**External Inflows** (`[INFLOWS]`)

| Control | What it does |
|---|---|
| **Constituent** | `FLOW` or a defined pollutant |
| **Type** | `FLOW`, `CONCEN` or `MASS` — `MASS` is pollutant-only and is disabled (with the selection stepped down) when the constituent is `FLOW` |
| **Time Series** | Inflow series picker; the "…" button opens the Time Series editor |
| **Baseline** | Constant baseline added to the series |
| **Multiplier (M)** | Baseline multiplier |
| **Scale Factor (S)** | Series scale factor |
| **Pattern** | Optional baseline pattern; the "…" button opens the Pattern editor |
| **Add / Update** | Commits the row; adding a second entry for a constituent that already has one prompts to replace |

Table columns: *Constituent*; *Type*; *Time Series*; *Baseline*; *M-Factor*;
*S-Factor*; *Pattern*.

**Dry Weather Flow** (`[DWF]`)

Form: **Constituent**, **Average Value**, and four pattern pickers —
**Monthly Pattern**, **Daily Pattern**, **Hourly Pattern**, **Weekend
Pattern** — each with a "…" button into the Pattern editor. Table columns:
*Constituent*; *Average*; *Monthly*; *Daily*; *Hourly*; *Weekend*.

\fig{14_node_dwf_page.png, J1 dry-weather flow assignments; FLOW is 0.2 cfs with the HOURLY pattern and TSS is 20 mg/L}

**RDII** (`[RDII]`)

Form: **UH Group Name** (picker whose "…" button opens the Unit Hydrograph
editor — see \ref manual_hydrology) and **Sewer Area**. Table columns:
*UH Group*; *Sewer Area*.

\fig{14_node_rdii_page.png, J1 RDII assignment to UH1 over a five-acre sewer area}

**Pollutant Treatment** (`[TREATMENT]`)

A two-column table — *Pollutant* | *Expression* — edited inline, one removal
expression per pollutant. The expression cell hosts a syntax-highlighting,
completing editor that validates as you type; a banner above the table
shows the verdict (**● Valid expression**, or **⚠ Column N: …**). Clearing a cell
clears that pollutant's treatment.

Expression vocabulary, mirroring the engine's treatment grammar: variables
`C`, `R`, `DT`, `HRT`, `Q`, `V`, `D`, `AREA`; functions `exp`, `log`, `ln`,
`sqrt`, `min`, `max`, `abs`, `sgn`, `step`. The authoritative accept/reject
verdict always comes from the engine, so the highlighter can lag the grammar
without ever mis-validating.

\fig{14_node_inflows_page.png, The External Inflows page of the node compound editor}

\fig{14_treatment_page.png, J1 loaded TSS treatment expression R = 0.25}

**Reproducing the populated editors.** Open a disposable copy of
`tutorials/models/node_editor_example.inp`. Select J1 in the Junctions
attribute table, then open **Dry Weather Flow**, **RDII** or **Pollutant
Treatment** through that property cell's **Edit…** button. The assignment
tables show the stored values; the lower add-entry forms initially show
defaults. Select an existing assignment row to load its values into the form
before using **Add / Update**. For the matching data, open **Model → Data
Objects → Time Series…** and select QEXT, or **Time Patterns…** and select
HOURLY. The Initial Quality dialog contains J1 and C1 TSS rows (see
\ref manual_water_quality).

This synthetic CFS model is uncalibrated and is supplied to demonstrate loaded
editor state. Its reference engine run completed with routing continuity
−0.091 percent and RDII continuity 0.000 percent, but quality routing
continuity was **22.434 percent**. That imbalance remains unresolved: do not
use this example to validate treatment removal, pollutant mass balance or
initial-quality behavior. The captures verify displayed assignments; editing,
saving and reopening these assignments still require separate verification.


### Link types and their properties

Every link carries **Name**, **Link Type** (read-only), **From Node**,
**To Node**, **Tag**, **Initial Quality**, **User Flags** and a read-only
post-run block (**Max Flow, Sim.**, **Max Velocity**, **Max/Full Depth**,
**Total Flow Volume**, **Time Surcharged**).

Each link type below follows the same pattern as the nodes: what it is, when to
use it, how to add one, its property rows, and any type-specific behavior.
Drawing links on the map is covered in \ref manual_map_editing "adding a link".

#### Conduit

**What it is.** A pipe or open channel that carries flow from its upstream node
to its downstream node. Its length and roughness decide how fast water travels
and how much head it loses; the inlet and outlet offsets raise each end above
the node invert (a pipe entering a manhole above its floor); the entry, exit
and average loss coefficients add the minor losses at bends, fittings and
transitions; and the cross-section, on the **Cross Section** row, decides its
capacity.

**When to use it.** Every pipe, culvert, channel, swale and street. When flow
is controlled by a structure rather than by friction, use a pump, orifice, weir
or outlet instead.

**How to add one.** **Model → Add Link → Pipe** (ribbon **Model ▸ Links**): click
the upstream node, add any bends, and click the downstream node.

**Properties.**

| Property | What it does | Writes |
|---|---|---|
| **Length** | Conduit length | `[CONDUITS]` |
| **Manning's n** | Roughness | `[CONDUITS]` |
| **Inlet Offset** / **Outlet Offset** (or *Elevation*) | End offsets in the current `LINK_OFFSETS` convention | `[CONDUITS]` |
| **Initial Flow**; **Maximum Flow** | Initial and limiting flow | `[CONDUITS]` |
| **Entry Loss Coeff.**; **Exit Loss Coeff.**; **Avg. Loss Coeff.** | Minor losses | `[LOSSES]` |
| **Flap Gate** | `NO` / `YES` | `[LOSSES]` |
| **Seepage Rate** | Conduit seepage | `[LOSSES]` |
| **Cross Section** | Summary + **Edit…** → the cross-section editor | `[XSECTIONS]` |
| **Geom 1** … **Geom 4** | The four raw geometry slots, inline | `[XSECTIONS]` |
| **Barrels** | Number of barrels | `[XSECTIONS]` |
| **Culvert Code** | FHWA HDS-5 inlet-geometry code; summary + **Edit…** → the culvert code chooser | `[XSECTIONS]` |
| **Inlets** | Summary + **Edit…** → the inlet-usage page | `[INLET_USAGE]` |

**Edit…** on the **Culvert Code** row opens the culvert code chooser. Its tiles
draw every one of the 57 HDS-5 codes under its family heading (*Circular
Concrete*, *Rectangular Box; Flared Wingwalls*, …), after a "(none)" tile for
code 0 — no culvert, no inlet control. Each tile is labeled `N) <inlet edge
description>`, for example `3) Groove end projecting` under *Circular
Concrete*. Codes whose HDS-5 chart is for a barrel like the conduit's are drawn
normally and the rest dimmed, though still selectable; a shape no chart is for,
such as a trapezoidal channel, dims nothing. Beside the tiles the chosen code is
described — its inlet, its HDS-5 chart and scale, the barrel the chart is for —
and drawn in front, plan and section views, on the conduit's own cross-section
with its rise and span when the code suits it. **OK** writes the code;
**Cancel** leaves it as it was.

The Attribute Table's **Culvert Code** cell opens the same chooser, and so does
its **Apply "Culvert Code" value to N selected rows…**. With several conduits
selected in Properties, the chooser writes all of them in one undoable step;
when their codes differ the cell reads *Mixed* and the chooser opens with no
code chosen, so **OK** waits until you pick one. The codes and their HDS-5
sources are listed in \ref manual_reference_tables.

\fig{14_culvert_code_editor.png, The culvert code chooser for a circular conduit: the codes drawn under their families; the chosen inlet described and drawn on the conduit's own section}

#### Pump

**What it is.** A link that lifts water from its inlet node to its outlet node
according to a pump curve, instead of by gravity. It starts and stops on the
depth at its inlet node (**Startup Depth** / **Shutoff Depth**) and can be
operated by control rules.

**When to use it.** Lift stations, wet wells, anywhere water must go uphill. An
*ideal* pump — one with no curve — simply passes on whatever arrives, which is
useful as a placeholder.

**How to add one.** **Model → Add Link → Pump** (ribbon **Model ▸ Links**), then
click the inlet node and the outlet node.

**Properties.** **Pump Curve** (curve picker), **Initial Status** (`OFF` /
`ON`), **Startup Depth**, **Shutoff Depth**. Post-run adds **Pump Cycles**,
**Pump On Time** and **Volume Pumped**. Writes `[PUMPS]`.

**Type-specific behavior.** The pump's behavior follows the curve *type* you
pick, which is set in the Curve editor (\ref manual_data_objects):

| Curve type | Relation | In words |
|---|---|---|
| Pump 1 | Volume → Flow | An off-line pump: flow steps with the volume stored in the wet well (the inlet node) |
| Pump 2 | Depth → Flow (on/off) | Flow steps with the depth at the inlet node |
| Pump 3 | Head → Flow (continuous) | A centrifugal pump: flow varies continuously with the head difference between the two end nodes |
| Pump 4 | Depth → Flow (continuous) | Flow varies continuously with the depth at the inlet node |
| Pump 5 | Head → Flow (variable speed) | A variable-speed pump: the curve is scaled by the pump's speed setting, which control rules can change |

#### Orifice

**What it is.** An opening in the wall or floor of a node — a plate with a
circular or rectangular hole — through which flow passes under the head across
it. A **side** orifice is a vertical opening in the wall of a manhole or tank;
a **bottom** orifice is a horizontal opening in its floor, driven by the depth
of water above it. Orifices are gates: control rules can open and close them,
at the **Open/Close Rate** you set.

**When to use it.** Outlet structures of ponds and tanks, sluice gates, flow
regulators, the drawdown opening of a storage node — anywhere discharge is set
by an opening and a head rather than by a pipe's friction.

**How to add one.** **Model → Add Link → Orifice** (ribbon **Model ▸ Links**),
then click the two end nodes.

**Properties.** **Type** (`SIDE` / `BOTTOM`), **Offset** (or **Elevation**),
**Discharge Coeff.**, **Flap Gate**, **Open/Close Rate (1/s)**, plus a **Cross
Section** row and the four **Geom** rows (an orifice's opening is a
cross-section like a conduit's — circular or closed rectangular). Writes
`[ORIFICES]`.

#### Weir

**What it is.** A crest that water spills over once the upstream level rises
above it — an overflow in a tank wall, a diversion structure in a channel, or a
road embankment that is overtopped. Discharge follows a weir equation driven by
the head above the crest; the type decides the shape and so the equation.

**When to use it.** Overflow and bypass structures, flow splits in open
channels, combined-sewer overflows, roads and embankments that flood over.

**How to add one.** **Model → Add Link → Weir** (ribbon **Model ▸ Links**), then
click the two end nodes.

**Properties.** **Type** (`TRANSVERSE` / `SIDEFLOW` / `VNOTCH` / `TRAPEZOIDAL` /
`ROADWAY`), **Inlet Offset** and **Outlet Offset**, **Crest Height**,
**Discharge Coeff.**, **End Contractions**, **Flap Gate**, plus **Cross
Section** and the four **Geom** rows. Writes `[WEIRS]`.

**Type-specific behavior.** The weir shape is derived from the type — there
is no separate shape control:

| Type | Shape and typical use |
|---|---|
| `TRANSVERSE` | Rectangular crest across the direction of flow — an overflow at the end of a channel or tank |
| `SIDEFLOW` | Rectangular crest along the side of a channel — a side overflow into a relief sewer |
| `VNOTCH` | Triangular notch — small flows measured accurately |
| `TRAPEZOIDAL` | Trapezoidal (Cipolletti) crest |
| `ROADWAY` | A road embankment overtopped by flood water, using the FHWA roadway-overflow relation |

#### Outlet

**What it is.** A link whose discharge is given directly by a rating you supply
— flow against head or depth — rather than by a pipe, orifice or weir equation.
It stands in for any special-purpose control: a proprietary flow regulator, a
vortex valve, a tabulated outlet structure.

**When to use it.** When you have a manufacturer's or measured rating rather
than a geometry, or when none of the standard structures fits.

**How to add one.** **Model → Add Link → Outlet** (ribbon **Model ▸ Links**),
then click the two end nodes.

**Properties.** **Rating Curve** type (`FUNCTIONAL_HEAD`, `FUNCTIONAL_DEPTH`,
`TABULAR_HEAD`, `TABULAR_DEPTH`), **Offset** (or **Elevation**), **Coefficient**
and **Exponent** for the functional forms, a **Tabular Curve** picker for the
tabular forms, and **Flap Gate**. The exponent and curve rows show and hide with
the chosen type. Writes `[OUTLETS]`.

**Type-specific behavior.** The rating's form follows the type:

| Type | Discharge |
|---|---|
| `FUNCTIONAL_HEAD` | `Q = C·Hⁿ`, with H the head difference across the outlet |
| `FUNCTIONAL_DEPTH` | `Q = C·Dⁿ`, with D the depth above the outlet's offset at the inlet node |
| `TABULAR_HEAD` | A rating curve of flow against head difference |
| `TABULAR_DEPTH` | A rating curve of flow against depth |

\fig{14_link_properties_conduit.png, Conduit property rows including cross-section and losses}

### Cross-section editor and the Section View

The conduit's **Cross Section** row opens a three-pane editor:

- **Left**: the shape gallery, with one icon for each shape the link allows.
- **Middle**: the parameters form. Its rows re-label themselves for the shape,
  and a picker takes the place of a slot that names a transect, street or curve.
- **Right**: the section geometry editor, which draws the section the engine
  computes and lets you edit it on the drawing (described below).

Changes are held until you choose **Apply** in the editor's footer, and each
Apply is one step of the project's Undo. **Revert** discards the changes not yet
applied. Closing the editor, saving the model or running it while changes are
unapplied asks whether to apply them first. If the model refuses the section,
nothing is changed and the footer gives the reason.

| Shape | Geom 1 | Geom 2 | Geom 3 | Geom 4 |
|---|---|---|---|---|
| `CIRCULAR` | Diameter | | | |
| `FILLED_CIRCULAR` | Diameter | Filled Depth | | |
| `RECT_CLOSED` | Max Depth | Width | | |
| `RECT_OPEN` | Max Depth | Width | | |
| `TRAPEZOIDAL` | Max Depth | Bottom Width | Left Slope | Right Slope |
| `TRIANGULAR` | Max Depth | Top Width | | |
| `PARABOLIC` | Max Depth | Top Width | | |
| `POWER` | Max Depth | Top Width | Exponent | |
| `RECT_TRIANGULAR` | Max Depth | Top Width | Triangle Height | |
| `RECT_ROUND` | Max Depth | Top Width | Bottom Radius | |
| `MOD_BASKETHANDLE` | Max Depth | Bottom Width | Top Radius | |
| `HORIZ_ELLIPSE` | Max Height | Max Width | | |
| `VERT_ELLIPSE` | Max Height | Max Width | | |
| `ARCH` | Max Height | Max Width | | |
| `EGGSHAPED` | Max Depth | | | |
| `HORSESHOE` | Max Depth | | | |
| `GOTHIC` | Max Depth | | | |
| `CATENARY` | Max Depth | | | |
| `SEMIELLIPTICAL` | Max Depth | | | |
| `BASKETHANDLE` | Max Depth | | | |
| `SEMICIRCULAR` | Max Depth | | | |
| `FORCE_MAIN` | Diameter | Roughness (C or e) | | |
| `IRREGULAR` | *Transect picker* | | | |
| `CUSTOM` | Max Depth | *Shape-curve picker* | | |
| `STREET` | *Street picker* | | | |
| `POLYGON` | Scale | *Open channel check box* | *XPOLYGON curve picker* | |
| `DUMMY` | — | — | — | — |

For `IRREGULAR` and `STREET` the first geometry slot is an *index* into the
transect or street list, so the raw spin box is replaced by a name picker whose
"…" button opens the Transect or Street editor; the picked name is translated
back to an index on Apply. `CUSTOM` keeps Geom 1 as a real dimension and
replaces only Geom 2 with a picker of the model's shape curves. `POLYGON` draws
the section from an XPOLYGON curve (see \ref manual_data_objects): Geom 1 scales
the curve, **Open channel** leaves the top of the section open, and the picker
names the curve. `FORCE_MAIN`'s second slot is the friction-law coefficient
(Hazen-Williams C or Darcy-Weisbach roughness height), not a dimension. `DUMMY`
has no geometry at all — it lets a link be routed without conveyance.

An orifice's or a weir's section is edited in the same gallery and form, beside
a drawing of the section; there a change is applied as you make it.

\fig{14_xsection_editor.png, The cross-section editor: shape gallery; parameters form; section geometry editor}

#### The section geometry editor {#manual_section_geometry_editor}

The editor has a drawing, a depth scrubber under it, two tabs below, and a
status strip at the bottom.

- **Drawing**: the section at true scale. A section much wider than it is
  deep, such as a street, is drawn taller, and the drawing states the ratio,
  for example "vertical exaggeration V:H 10:1". The mouse wheel zooms, dragging
  with the middle button pans, and double-clicking with the middle button fits
  the section to the view.
- **Depth scrubber**: the **Depth** slider fills the section with water. The
  readout gives the area, top width, hydraulic radius and wetted perimeter at
  that depth; enter a **Flow** to read its mean velocity as well.
- **Points tab**: the table of the points you are editing. It is named for
  what they are (**Vertices**, **Stations** or **Shape**) and is hidden when the
  section has no points, as for a standard shape or a street.
- **Properties tab**: area, top width, hydraulic radius and wetted perimeter
  against depth, each as a fraction of its full value, with the scrubber's
  depth marked.
- **Status strip**: the full depth, full area and maximum width; for a
  POLYGON, how many of the engine's pieces the section uses; and the engine's
  message when it cannot use the section.

Every edit on the drawing or in the table is one step of the editor's own Undo
(`Ctrl+Z` and `Ctrl+Shift+Z` while the editor has the focus) until you choose
Apply. What you can edit on the drawing depends on the shape:

| Shape | On the drawing | Table |
|---|---|---|
| Standard shapes | A diamond handle on each dimension; dragging it sets that row of the form, and the row you are typing in highlights its handle | — |
| `IRREGULAR` | The transect's stations, drawn at its station multiplier, and its two bank stations | **Stations** |
| `CUSTOM` | The shape curve's points, drawn at the conduit's depth (each point stands on the right wall and is mirrored on the left) | **Shape** |
| `STREET` | A handle on each of the street's dimensions: the road's width and cross slope, the curb height, the gutter's width and depression, and the backing's width and slope | — |
| `POLYGON` | The curve's vertices and arcs | **Vertices** |

A transect, shape curve, street or XPOLYGON curve can be shared by several
conduits. When it is, the form says "Also used by …: Apply changes their
sections too."

**Editing points.** A point is a square handle: drag it to move the point, and
double-click a segment to add a point there. In a POLYGON the middle of each
segment is also a circle: drag it to bend the segment into an arc, and
double-click it to straighten the arc again. Click selects a point and
`Ctrl`+click adds or removes one; **Delete** removes the selected points and
the arrow keys move them one grid step. While dragging, hold **Shift** to move
only up and down, **Ctrl** to move only across, or **Alt** to turn snapping off;
**Esc** puts the point back. A dragged point snaps to another point's X or Y,
then to a 45-degree line from a neighbor, then to the grid. The drawing and
the table share one selection, and the source keeps its rules: stations stay
in order and a transect keeps at least two; shape-curve depths stay between 0
and 1.

**POLYGON vertices.** The **Vertices** table lists X, Y and **Bulge** for each
vertex, with the arc's radius and the segment's length. The bulge describes the
arc from that vertex to the next: 0 is a straight segment, 1 is a half circle,
and a negative value bends the other way. Typing an **Arc radius** sets the
bulge. Two buttons at the right end of the tab bar move a boundary in and out of
a file:

- **Import…** replaces the boundary with one from a CSV or DXF file, as one step
  of Undo, and fits the drawing to it. CSV rows hold x, y and an optional bulge,
  separated by tabs, semicolons or commas, under an optional header row. From a
  DXF file the editor reads the 2D polylines (LWPOLYLINE, and POLYLINE as R12
  writes it) of its ENTITIES section with their arcs; when there are several, it
  asks which one by layer and vertex count. An arc of more than half a circle
  becomes two arcs of the same circle, and a ring that repeats its first point
  is read without the repeat. A file that cannot be read changes nothing, and
  the message names the line at fault.
- **Import…** also reads the line and polygon features of a GIS file
  (GeoPackage, shapefile, GeoJSON, KML, GML, FlatGeobuf or SpatiaLite). A dialog
  lists the file's layers and their features, named by an attribute you choose,
  and draws the section the picked feature makes. **Coordinates** says how its
  points become offset and elevation:
  - *X → offset, Y → elevation*, for a section drawn in section coordinates, as
    CSV and DXF are read;
  - *Distance along the line → offset, Z → elevation*, for a surveyed cut line
    drawn on the map with elevations. It is chosen for a line with Z values.

  A polygon gives its outer ring and keeps the **Open channel** setting. A line
  becomes an open channel the way a transect does: a vertical wall up to its
  higher end, closed across the top. **Open channel** is switched on in the
  same Undo step. Coordinates are used as the file stores them; the dialog
  shows the layer's unit beside the project's, so convert the file first if
  they differ. These formats have no arcs, so a curved boundary arrives as many
  short lines. When it needs more pieces than the engine has, vertices are
  removed until it fits, and the dialog gives both vertex counts and the
  engine's budget. **Import** is enabled only when the boundary compiles.
- **Export…** writes the boundary as CSV, or as an R12 DXF file of one closed
  polyline, with numbers that read back exactly.

**Export…** is there for every section, not only a `POLYGON` boundary: it writes
the outline the drawing shows, in project length units, each corner once. A
standard shape is written as the engine's outline, an `IRREGULAR` section as its
transect's stations times the station multiplier, a `CUSTOM` section as its
shape curve at the conduit's full depth, and a `STREET` section as the street's
cross-section. **Import…** is offered for a `POLYGON` boundary only; to edit
another shape's outline vertex by vertex, use **Convert to POLYGON**.

**Convert to POLYGON.** For every shape but `POLYGON` and `DUMMY`,
**Convert to POLYGON** turns the section into a new XPOLYGON curve that you can
edit vertex by vertex; an `IRREGULAR`, `CUSTOM` or `STREET` section needs its
transect, shape curve or street picked first. Apply adds the curve to the
model. The section it replaces stays on the drawing and in the Properties chart
as a dashed "Original" for comparison, and a note under the form names it
("Converted from …"). A shape with more vertices than the engine can compile is
simplified to fit, and the note says so. A transect whose outline touches
itself cannot be converted.

The **Section View** dock (**View → Panels → Section View**, `Ctrl+9`) draws
the section of whatever link is selected on the same drawing, with its depth
scrubber and status strip, without opening a dialog. There the drawing is
read-only: it zooms and pans but edits nothing. With results loaded, the water
stands at the link's depth at the time on the results slider
(\ref manual_object_browser).

\fig{14_xsection_polygon_editor.png, A POLYGON conduit in the cross-section editor with its vertices; arc handles and the Vertices table}

### Transect editor

**Model → Data Objects → Transects…** opens a non-modal three-pane editor over
`[TRANSECTS]`:

- **Left** — the transect list with **New** and **Delete**.
- **Middle** — **Name**, a rich-text **Comments** field, property groups for
  *Roughness* (left / right / channel Manning's n), *Bank Stations*,
  *Encroachment* and the station/elevation *Modifiers*, and a station table with
  **Add** and **Delete** row buttons.
- **Right** — the cross-section chart: ground fill, the overbank and channel
  lines, bank markers and draggable point handles, with a toolbar for
  zoom-to-extent, zoom in/out, pan, edit-points, copy and chart properties.
  Right-clicking the chart offers **Chart properties…**, which edits the view's
  colors, handle size and handle visibility.

Dragging a handle on the chart and typing in the station table are the same
edit, so the list, the property tree, the table and the chart stay in
lock-step.

Assign a transect to a conduit by setting the conduit's cross-section shape to
`IRREGULAR` and picking the transect by name.

\figtodo{14_transect_editor.png, The Transect editor with the station table and the section chart}

### Street editor

**Model → Data Objects → Streets…** opens a three-pane editor over `[STREETS]`.
A street is parametric, so the middle pane is a field form rather than a station
table, and the right pane is a schematic section preview (drawn with vertical
exaggeration) of the crown, curb, depressed gutter and backing.

| Field | What it does |
|---|---|
| **Name** | Street id |
| **Road Width** | Crown-to-curb road width |
| **Curb Height** | Curb height |
| **Cross Slope (%)** | Road cross slope |
| **Road Roughness (n)** | Manning's n for the road surface |
| **Gutter Depression** | Depression depth at the curb |
| **Gutter Width** | Depressed-gutter width |
| **Sides** | **One Sided** or **Two Sided** |
| **Backing Width**; **Backing Slope (%)**; **Backing Roughness (n)** | The strip behind the curb |

Assign a street to a conduit by setting the conduit's cross-section shape to
`STREET` and picking the street by name.

\fig{14_street_editor.png, The Street editor with the schematic section preview}

### Inlet editor

**Model → Data Objects → Inlets…** opens a three-pane editor over `[INLETS]`:
the design list with **Add** / **Delete**, a middle pane with **Name**, a
comments field, an **Inlet Type** combo and a property tree whose rows are
filtered by the chosen type, and a drawing view showing the design in plan and
section with dimension callouts (toolbar: fit, zoom, copy, export image).

Inlet types (HEC-22): `GRATE`, `CURB OPENING`, `COMBINATION`, `SLOTTED DRAIN`,
`DROP GRATE`, `DROP CURB`, `CUSTOM`.

| Group | Rows | Applies to |
|---|---|---|
| Grate | **Grate — Type**, **Grate — Length**, **Grate — Width**, **Grate — Open Area Fraction**, **Grate — Splash-over Velocity** | `GRATE`, `DROP GRATE`, `COMBINATION` |
| Curb opening | **Curb Opening — Length**, **Curb Opening — Height**, **Curb Opening — Throat Angle** | `CURB OPENING`, `DROP CURB`, `COMBINATION` |
| Slotted drain | **Slotted Drain — Length**, **Slotted Drain — Width** | `SLOTTED DRAIN` |
| Custom | **Custom — Curve Type**, **Custom — Curve** | `CUSTOM` |

Grate bar patterns: `P_BAR-50`, `P_BAR-50x100`, `P_BAR-30`, `CURVED_VANE`,
`TILT_BAR-45`, `TILT_BAR-30`, `RETICULINE`, `GENERIC`. The open-area fraction
and splash-over velocity rows are only meaningful for `GENERIC` and are hidden
otherwise. Throat angles are `HORIZONTAL`, `INCLINED`, `VERTICAL`. A custom
inlet's curve is either a **Diversion** curve (captured flow versus approach
flow) or a **Rating** curve (captured flow versus water depth); the **…** button
next to the curve row picks it.

Deleting a design warns which conduits and inlet junctions reference it. Edits
are undoable — they push onto the project's undo stack like map edits.

When the editor is opened from an inlet-usage picker it filters the list to the
designs legal on the host cross-section: gutter types for `STREET`, drop types
for `RECT_OPEN` and `TRAPEZOIDAL`, `CUSTOM` everywhere.

\fig{14_inlet_editor.png, The Inlet editor with the plan-and-section drawing}

### Inlet usage on a conduit

A conduit's **Inlets** row opens the inlet-usage page — the same `[INLET_USAGE]`
row an inlet junction owns, but hosted on the link. The eight fields are
**Inlet Design**, **Capture Node**, **Number of Inlets**, **% Clogged**,
**Flow Restriction** (0 shows as *(none)* and means unrestricted), **Local
Depression Height**, **Local Depression Width** and **Placement**
(*Automatic* / *On Grade* / *On Sag*), with a **Remove Inlet** button.

Nothing is committed while either the design or the capture node is unset,
because the engine rejects a partial row. The capture-node list excludes the
conduit's own end nodes and every virtual or inlet junction (rule 627). The whole
row commits as one undoable command, so this edit and the same edit made on an
inlet junction's property rows are literally the same operation.

\fig{14_inlet_usage_page.png, The Inlets page of the link compound editor}


### Control rules editor

**Model → Data Objects → Control Rules…** opens a non-modal two-pane editor over
`[CONTROLS]`.

- **Left** — a searchable rule list, each row badged with its validation state
  (valid / invalid / pending), with **Add**, **Delete** and **Rename…**.
- **Right** — the rule name, a validation banner (**● Valid**, or
  **⚠ Line N: …**), and a code editor holding the whole `RULE` block.

The editor highlights the SWMM rule grammar and completes it:

| Token class | Vocabulary |
|---|---|
| Block keywords | `RULE`, `IF`, `THEN`, `ELSE`, `AND`, `OR`, `NOT`, `PRIORITY` |
| Object types | `NODE`, `LINK`, `CONDUIT`, `PUMP`, `ORIFICE`, `WEIR`, `OUTLET`, `SUBCATCH`, `SIMULATION`, `GAGE` |
| Variables | `DEPTH`, `HEAD`, `FLOW`, `VOLUME`, `INFLOW`, `SETTING`, `STATUS`, `CLOCKTIME`, `DATE`, `MONTH`, `DAY`, `TIME`, `OVERFLOW`, `INTENSITY`, `n-HR_DEPTH` |
| Operators | `=`, `<`, `>`, `<=`, `>=`, `<>`, `IS` |
| Numbers | Decimals and clock times `HH:MM[:SS]` |
| Comments | `;` to end of line |

Completion draws on that vocabulary **plus the live node, link, rain gage and subcatchment
names from the model**, so premises and actions can be completed against real
object ids. The popup triggers after two characters or on **Ctrl+Space**.

Validation uses the engine's own rule parser and runs about a quarter of a
second after you stop typing, checking `NODE` / `LINK` / `CURVE` / `TIMESERIES`
references against the live names without changing the model. There is also an
explicit validate-now button. Edits are saved when the editor loses focus and
when you change the selected rule.

Rain-gage conditions use `GAGE`, followed by a live gage ID and either
`INTENSITY` (in/hr or mm/hr) or `n-HR_DEPTH` (inches or millimeters). The
lookback `n` is from **1 to 48 hours**, matching the legacy solver. Use
`24-HR_DEPTH` for one day and `48-HR_DEPTH` for two days:

```text
RULE TwoDayRain
IF GAGE RG 48-HR_DEPTH >= 1.0
THEN ORIFICE O1 SETTING = 0
ELSE ORIFICE O1 SETTING = 1
```

Depth sums completed simulation-hour buckets and excludes the current partial
hour. History starts at zero; rainfall before the simulation start and
`DRY_DAYS` do not seed it. The gage must be used by hydrology; a gage referenced
only by a rule returns zero, matching legacy. A runoff interface file also
bypasses this accumulation. Longer lookbacks are rejected.

Use the documented hour spelling. The legacy parser accepts numeric prefixes,
so `3-DAY_DEPTH` means **three hours**, not three days. The editor offers
`INTENSITY` and representative hour depths and highlights any `n-HR_DEPTH`
token; engine validation checks the supported range.

The rule body is free text, so anything the engine's parser accepts can be
written here — including the engine's curve-, time-series- and PID-modulated
actions. Note that `PID` is *not* in the highlighter/completer vocabulary above,
so a PID action will not be colored or completed; the engine validator is still
the authority on whether it is accepted.

\fig{14_rules_editor.png, The control rules editor with syntax highlighting and a valid badge}

\figtodo{14_rules_completion.png, Rule completion offering live node names}

## Tips and gotchas

- **Virtual and inlet junctions need `DYNWAVE`.** Rule 619 refuses them under
  steady-flow or kinematic-wave routing; set the routing model in
  \ref manual_simulation_options first.
- **Changing a conduit away from `STREET`** while it hosts an inlet or touches an
  inlet junction is refused with rule 623 — remove the inlet usage first.
- **Flipping the offset convention is not a no-op on an existing model.** Answer
  the conversion prompt deliberately; the option flips either way.
- **`Geom 1` on `IRREGULAR` and `STREET` is an index, not a dimension.** Always
  set it through the name picker; typing a raw number is not offered because the
  indices are not stable across rename or reorder.
- **Divider parameters are `.inp`-only in this release.** The type is editable;
  the diverted link and its coefficients are not.
- **`MASS` inflows are pollutant-only.** The Type combo disables it (and steps
  the selection down) when the constituent is `FLOW`.
- **Inlet usage commits as a whole row.** A partial row is never written, so the
  page stays quiet until both the design and the capture node are chosen.
- **Deleting a data object cascades.** Deleting an inlet design, a transect or a
  street reports which links reference it before it commits.

## Related

- \ref manual_hydrology — subcatchments; rain gages; RDII unit hydrographs
- \ref manual_water_quality — pollutants and the treatment grammar in context
- \ref manual_data_objects — time series; curves; patterns used by the pickers
- \ref manual_map_editing — drawing; splitting and converting objects on the map
- \ref manual_object_browser — the Properties panel; compound editors and the Section View
- \ref manual_attribute_tables — editing the same rows in bulk
- \ref manual_simulation_options — flow routing; `LINK_OFFSETS` and the other model-wide options
- \ref manual_2d_mesh — coupling inlets and nodes to a 2D surface
- \ref manual_profile_plots — how virtual and inlet junctions are drawn in profiles
- \ref tutorial_street_inlets — a worked street-and-inlet model
- \ref tutorial_1d2d_coupling — capped street inlets coupled to a 2D surface
