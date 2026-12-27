@page manual_styling 08 — Styling, Labels and Legends

## What you'll do

Decide how everything on the map is painted: symbols and colors for SWMM object
kinds and GIS features, classified and rule-based renderers, color ramps,
labels, the 2D mesh and 2D flood-map display, annotation text, and the legend —
then save a style you like and reuse it.

## Where to find it

| Surface | How to open it | Shortcut |
|---------|----------------|----------|
| **Layer Properties** (the style dialog) | Layer right-click → **Properties…**, or **Styles ▸ Edit Symbology…**, or double-click a kind row | — |
| **Layer Styling** dock | **View → Layer Styling** (ribbon **View**) | `Ctrl+8` |
| **Style Manager** | **Tools → Style Manager** (ribbon **View**) | — |
| **Set Style** | **Animation → Set Style** (and the playback strip) | — |
| **Legend** dock | **View → Panels → Legend** | `Ctrl+5` |
| On-canvas legend | **View → Show Legend** (and the playback strip) | — |
| **Legend Properties** | Right-click the on-canvas legend → **Properties…** | — |
| Annotation style | Place or click a text annotation with the **Add Text** tool | — |

\fig{08_layer_style_dialog.png, The Layer Properties dialog on the Symbology tab with the kind tree beside the renderer editor}

## Step-by-step

### Two ways in: dialog and dock

The **Layer Properties** dialog buffers your edits. **Apply** commits without
closing, **OK** commits and closes, and **Cancel** rolls every subject back to
the snapshot taken when the dialog opened. When a canvas undo stack is available
the whole edit is pushed as one command on OK, so `Ctrl+Z` afterwards reverses
the styling change as a unit.

The **Layer Styling** dock is a docked, non-modal version of the same symbology
editing, aimed at the active layer's rule list. It has **no Apply/Cancel** — the
map repaints on every edit, so you can leave it open and style while panning and
zooming. Layers with no rule list (a plain basemap, for instance) show a
placeholder instead.

The dialog's tab set adapts to the layer type. Information, Rendering and
Metadata are universal; Source appears when the layer has an editable CRS;
Symbology and Labels appear only where they mean something. The
Information/Source/Rendering/Metadata tabs are described in \ref manual_layers —
this chapter covers Symbology, Labels, and the surfaces around them.

### Symbology: the four renderers

For a simple layer the Symbology tab opens with a **Renderer** dropdown over a
panel that changes with the selection:

| Renderer | What it does | Availability |
|----------|--------------|--------------|
| **Single Symbol** | One symbol for every feature. | Always. |
| **Graduated** | Classifies a numeric attribute into bands and colors (and optionally sizes) by band. | Needs at least one numeric attribute; grayed out otherwise, with the reason as the tooltip. |
| **Categorized** | One symbol per distinct attribute value. | Needs at least one attribute. |
| **Rule-based** | An ordered list of rules, each with its own renderer. | Needs at least one attribute. |

Switching the dropdown changes the layer's renderer and shows its editor. If
the renderer is changed from somewhere else — undo, or a style import — the
tab follows.

Whichever renderer you choose, the **Base symbol & labels** group — size or
line width, outline, marker shape and the label settings — is available under
it; the renderer only decides where the *color* comes from: a single color,
the ramp, or the category. With **Size by value** on, the static size is grayed
out because the value drives it.

#### Per-attribute theming for SWMM object kinds

A SWMM model layer or results layer is not one thing but eleven, so its
Symbology tab is a **tree on the left, editor on the right**:

```
Nodes                     Links                  Subcatchments  ☑  G
├ ☑ Junctions     S       ├ ☑ Conduits    G      Rain gages     ☑  S
├ ☑ Outfalls      S       ├ ☑ Pumps       S
├ ☑ Storage       S       ├ ☑ Orifices    S
└ ☑ Dividers      S       ├ ☑ Weirs       S
                          ├ ☑ Outlets     S
                          └ …
```

Each kind carries its own visibility checkbox and its own renderer; the badge
after the name is the renderer class (**S**ingle, **G**raduated, **C**ategorized,
**R**ule-based). Pick a kind and the right pane becomes that kind's Symbology
tab. Opening the dialog from a kind row's context menu focuses that kind
directly.

\fig{08_kind_tree_symbology.png, The kind tree on the Symbology tab with renderer badges beside each SWMM object kind}

#### Single Symbol

The editor matches the geometry archetype of what you are styling.

For a **SWMM element**: **Fill color**, **Outline color**, **Outline width**
(px), **Size / line width** (px); a **Labels** group with **Show element
labels**, font and color; and, for links, a **Flow direction arrows** group with
**Show flow arrows**, **Length**, **Width**, **Color** and **Only when flow >
0**. A live preview sits at the bottom.

For a **GIS vector layer** the editor is tabbed by geometry:

| Tab | Controls |
|-----|----------|
| **Marker** | **Size** (px) and **Shape**. |
| **Line** | **Width** (px), **Style** (dash pattern), **Render as polyline** (otherwise a midpoint glyph), and a **Flow arrows** group with length, width and color. |
| **Polygon** | **Outline color**, **Outline width** (px), **Fill opacity**. |
| **Labels** | The label editor described below. |

Nineteen marker shapes are available: circle, square, triangle, diamond, star,
cross, plus, ×-cross, pentagon, hexagon, arrow, equilateral triangle,
half-circle, downward triangle, octagon, hexagram, and up/down/left arrows.

#### Graduated

Graduated rendering classifies a numeric attribute. Its editor is the shared
**Classified rendering** panel:

| Control | What it does |
|---------|--------------|
| **Mode** | *None (single symbol)*, *Graduated (numeric ramp)*, *Categorized* (not yet implemented in this panel). |
| **Color by** | The numeric attribute driving the colors. |
| Classification editor | Method, class count, ramp, breaks table — see below. |
| **Size by value** | Off by default. When on, the symbol size (or line width) also varies with the value. |
| **Min** / **Max** | The size or width range the values map into. |
| **Size by** | The attribute driving size, or *(same as color)*. |
| **Flow direction arrows** | For link kinds: **Show flow arrows**, **Length**, **Width**, **Color**. |

The **Color by** attribute shown in the combo is the one the layer stores and
**Export style…** writes. On a results layer the attributes are named as they
appear on screen — **flow (m³/s)**, **depth (m)**, **velocity (m/s)** and
**capacity** for links; **depth (m)**, **head (m)**, **volume (m³)**, **inflow
(m³/s)**, **overflow (m³/s)** and **lateral inflow (m³/s)** for nodes; **runoff
(m³/s)** and the rest for subcatchments — plus one entry per pollutant or
species.

\figtodo{08_graduated_base_symbol.png, Junctions under the Graduated renderer with the Base symbol & labels group expanded}

#### The classification editor

Wherever something is classified — graduated symbols, 2D depth fill, elevation
bands, contour and isoline levels — the same editor appears:

| Control | What it does |
|---------|--------------|
| **Display** | *Continuous (smooth ramp)* or *Classified (discrete bands)*. |
| **Attribute** | The value being classified. |
| **Color ramp** | Ramp picker with gradient swatches, plus **Invert**. |
| **Method** | *Equal interval*, *Quantile*, *Natural breaks (Jenks)*, *Standard deviation*, *Logarithmic*, *Exponential*, *Manual*. |
| **Classes** | Number of classes. |
| **Range** | *Fixed over run*, *Per-frame auto-stretch*, *Fixed (user range)*. |
| **Custom range** + **Min** / **Max** | An explicit data range instead of the observed one. |
| **Label format** + **Digits** | *Decimal places* or *Significant figures*, and how many. |
| **Auto-classify from data** | Recomputes the breaks from a sample of the actual values. |
| Class table | One row per class: **Lower**, **Upper**, **Color** (click to pick), **Label** (editable). |

Editing a Lower or Upper cell switches the method to *Manual*, which is what you
want when you are hand-tuning breaks.

\fig{08_classification_editor.png, The classification editor showing the method combo; class count and the editable breaks table}

#### Categorized

| Control | What it does |
|---------|--------------|
| **Attribute** | The field whose distinct values become categories. |
| Category table | **Value**, **Label**, **Color** — all editable. |
| **Sample unique values** | Scans the data and fills the table with the values it finds. |
| **Add** / **Remove** / **Clear** | Manual table editing. |
| **Edit symbol…** | Opens a small dialog for the selected category's symbol: **Shape**, **Size**, **Line width** or **Outline width**, **Dash**. |

Model attributes also include defined **User flag: NAME** fields. Select one
in **Attribute**, then click **Sample unique values** to create its categories.
Changes to flag values refresh the feature colors.

#### Rule-based

The rule editor puts an **Active Rule** combo and a rule list above the renderer
editor:

| Control | What it does |
|---------|--------------|
| **Active Rule** | Which rule the editor below is editing. |
| **+** | Adds a rule. |
| **Duplicate** / **Delete** | On the active rule. |
| **↑** / **↓** | Reorder the rule list — order is paint order. |
| Rule list | Per-rule visibility checkboxes; drag to reorder. |
| **Renderer** | The renderer class used by the active rule. |

This is also what the **Layer Styling** dock hosts.

### Color ramps

Every ramp picker is a combo that previews each ramp as a gradient swatch.
Twenty-five built-in ramps ship with the application:

Grayscale · Viridis · Plasma · Magma · Inferno · Cividis · Turbo · RdBu ·
RdYlGn · Spectral · BrBG · Legacy SWMM (5-interval) · Legacy SWMM (pollutant) ·
Terrain · Plotly3 · IceFire · Blackbody · Electric · Hot · Jet · Picnic ·
Portland · Rainbow · Bluered · Water Depth.

The last row of the dropdown, **Edit Custom Ramp…**, opens the ramp editor:

| Control | What it does |
|---------|--------------|
| **Name** | Library name for the ramp. A warning appears when it collides with an existing custom ramp. |
| **Preset** | Seed the stops from any built-in ramp. |
| **Interpolation** | *RGB*, *HSV (short)*, *HSV (long)*. |
| **Reverse** | Mirrors the stop order. |
| Gradient preview | Live; repaints on every edit. |
| Stop table | **Position** (0–1) and **Color**, both editable, with **Add Stop** / **Remove Stop**. |
| **Saved custom ramps** + **Load** / **Delete** | Reopen or remove a ramp from your library. |

**OK** is disabled until the ramp is named and has at least two stops. Custom
ramps are stored per user, not in the project; deleting one leaves styles that
already reference it working, since they hold the ramp's stops.

\figtodo{08_color_ramp_editor.png, The custom color-ramp editor with the gradient preview and the stop table}

### Labels

The **Labels** tab configures how a layer's features are labeled.

| Group | Controls |
|-------|----------|
| **Labels** | **Show labels**; **Field** — a combo of the layer's attributes for kinds that have them, or a free-text field (blank = the element's name). |
| **Decimals** | *Auto* (6 significant digits) or 0–10 fixed decimals, applied to numeric fields and to numeric `{tokens}` in expressions. |
| **Expression** | A label template with `{token}` placeholders, plus a button that opens the expression builder. |
| **Font** | **Family**, **Size**, **Bold**, **Italic**, **Color**. |
| **Halo (outline around text)** | **Enable halo**, **Color**, **Radius**. |
| **Placement** | **Position**: *Auto*, *Above*, *Below*, *Left*, *Right*, *Center*. |
| **Visibility scale window** | **Hide when 1: ≥** (hide when zoomed further out than this denominator) and **Hide when 1: ≤** (hide when zoomed further in). `0` or *none* means no limit. |
| **Background frame** | **Draw background behind labels**, **Color**, **Padding**, **Corner radius**. |
| **Per-feature priority** | An attribute name; higher values win label collisions. |

\figtodo{08_labels_decimals.png, The Labels tab with Field = Slope and Decimals = 3}

#### The expression builder

The template language is deliberately small: literal text with `{token}`
placeholders, where `{name}` resolves to the element id and every other token is
an attribute lookup. A misspelled token is not an error — it silently substitutes
an empty string — which is exactly why the builder exists:

- the available fields are listed and insertable with a click;
- unknown tokens are called out as you type;
- a live preview resolves the template against a sample feature.

For a model layer, choose a static field such as **max depth** (`maxDepth`),
or enter `{name}: {maxDepth} m` in **Expression**. The expression overrides
**Field**. `depth` belongs to a results layer and means the value at the current
animation time; it is not a static model property. Select the results layer and
use its field picker for dynamic depth labels. Use the units advertised for the
chosen field; a literal `m` does not convert a value to meters.

\fig{08_label_expression_dialog.png, The label expression builder with the field list; the template and the live preview}

### Style Manager

The manager stays open while you select another layer in the Layers panel;
Apply and Save Current target that selected layer.

**Tools → Style Manager** browses a per-user library of saved styles — a folder
of `.swmm-rule.json` files, one per saved rule list, created on first use.

| Control | What it does |
|---------|--------------|
| **Style library** list | Every file in the library. |
| **Open folder…** | Reveals the library folder in the file manager. |
| **Preview** | Text summary of the selected style: rules loaded, rules skipped, per-rule names and renderer classes, hidden rules, and any warnings. |
| **Apply to layer** | Applies the selected style to the active layer and reports how many rules were loaded and how many skipped for unknown renderer ids. The map repaints immediately and the applied rules are what Layer Properties shows afterwards. |
| **Save current…** | Prompts for a name and saves the active layer's current rule list into the library, asking before overwriting. |
| **Import…** | Copies a `.swmm-rule.json` or a QGIS `.qml` into the library. |
| **Export…** | Writes the selected library entry to a path of your choosing. |
| **Delete** | Removes a library entry. |

With no active layer, Apply and Save Current are disabled but browsing,
previewing, importing and exporting still work — useful for curating the library.

Single-layer round-tripping is also available straight from the style dialog's
button bar: **Export style…** writes a `.swmm-style.json` capturing the layer's
full styling, and **Import style…** reads that format or a minimal subset of
QGIS `.qml`, reporting any warnings.

\figtodo{08_style_manager.png, The Style Manager with a library entry selected and its preview}

### Results → Set Style

**Animation → Set Style** opens the same Layer Properties dialog on whichever
layer is selected in the Layers panel, falling back to the topmost visible layer
when nothing is selected. For a results layer, that is where you choose the
result variable driving the colors and the ramp that maps it.

The variables a 1D results layer can color by are the node results
(depth, head, volume, total inflow, overflow, lateral inflow), the link results
(flow, depth, velocity, capacity) and the subcatchment results (runoff,
infiltration, evaporation, snow depth), plus any pollutant or species series the
file carries. The full list and what each means is in \ref manual_results.

The status bar also carries a per-attribute theming widget with one combo per
object family — Node, Link, Subcatchment — so you can change the colored
variable during playback without opening a dialog.

### The 2D mesh style panel

A 2D mesh layer's panel lists its rows on the left, grouped as in the layer
tree (**Vertices**, **Edges**, **Cells**), followed by a **Layer** group:
**Display** and the fixed **Boundary Conditions**, **Coupled Nodes**, **Coupled
Cells** and **Groundwater Markers** rows. A row colors the mesh by one
attribute of its kind; the checkbox beside it shows or hides the row. Under the
rows of a group, grayed out, are the attributes without a row: every column of
the cell, edge or vertex attribute table (edges and vertices also offer a
**Uniform color** row). Checking one adds a row for it and opens it; **Remove**
deletes the selected row, and the attribute is listed again. A mesh starts with
three rows: **Bed elevation** under Cells and the uniform **Mesh Edges** and
**Mesh Vertices** rows. The box above the list filters it.

Selecting a row shows its name, **Show** and **Opacity** above one tab per way
the row can be drawn. Several displays can be on at once: each display tab
starts with its own **Show** box, and a check on the tab marks a display that
is on.

| Row | Tabs |
|-----|------|
| Cells | **Fill** — **No-data color**, **Hillshade strength** and the classification editor (its Auto-classify samples the attribute's values); a categorical attribute (tag, infiltration method, ownership source, …) shows a class table instead, with **Show**, **Color**, **Value**, **Label** and **Cells** columns, a **Category palette** and **Reset Colors**. **Filled contours** — the band classification and **Interpolate band boundaries (marching triangles)**: on, the cell values are averaged to the vertices and the class boundaries interpolated through the triangles; off, each cell is flat-filled. **Contour lines** — **Mode** (level count or fixed interval + base), the level classification or **Interval** and **Base level**, line color, width, stroke style, **Index contour every** N, **Index width** and the contour labels. **Labels** — the value or category name at the cell centers at close zoom: **Decimals**, **Font size**, **Color**, **Halo**. A categorical row cannot be contoured: its two contour tabs are disabled. |
| Edges | **Symbology** — **Color** (the uniform row) or **No-data color** with the attribute's classification or class table, **Width** (px) and **Stroke style**; **Width by attribute** scales the width from **Thinnest** to **Widest** by a numeric edge attribute. The uniform **Mesh Edges** row also has a **Slope emphasis** tab: **Widen steep edges**, **Slope break**, **Wide width** and **Wide color**. |
| Vertices | **Symbology** — **Color** or **No-data color** with the classification or class table, **Marker size** (px), **Shape**, **Outline color** and **Outline width** (px); **Size by attribute** scales the marker from **Smallest** to **Largest** by a numeric vertex attribute. |
| Display | **Hillshade (sun lighting)**: **Azimuth** (°), **Altitude** (°), **Vertical exaggeration** (×) and **Shadow floor**; **Zoom thresholds**: **Show edges at** and **Show vertices at** (minimum on-screen pixels per cell before the wireframe and the markers appear). |
| Boundary Conditions | A per-type grid — one row per boundary-condition type with a visibility checkbox, **Color** and **Width**. Types with no edges in the mesh are labeled *(none in mesh)*. The interior-edge row recolors the wireframe rather than drawing its own lines, so its width column reads *(wireframe width)*. The boundary ring stays visible at every zoom. |
| Coupled Nodes | **Color** and **Marker size** for the mesh vertices coupled to 1D SWMM nodes. |

Mesh edge and boundary widths are the full stroke width in screen pixels,
independent of zoom and whether the mesh is active. With **Widen steep edges**
enabled, steep edges use **Wide width** and **Wide color**. While the
**Boundary Conditions** row is shown, its **Wall / interior edges** color
overrides the wireframe colors; turn that row off to use the edge rows' colors.
The wireframe widths still come from the first edge row.

Every control applies straight to its row, so the map repaints immediately;
the rows and their styles are saved with the project, and **Cancel** in the
dialog reverts them, added rows included.

\fig{08_mesh_style_panel.png, The 2D mesh style panel on the Bed elevation row's Fill tab}

### The 2D results style panel

A 2D results layer's panel lists its result fields on the left, grouped as in
the layer tree (**Surface water — Vector**, **Surface water — Scalar**,
**Groundwater — Vector**, **Groundwater — Scalar**), followed by a **Layer**
group: **Water visibility**, **Mesh vertices** and **Mesh edges** (plus **Flow
streaks** for a run that reports edge fluxes but no cell velocities). The
checkbox beside an item shows or hides it. Only the default fields have rows to
begin with (surface depth and velocity; groundwater water table elevation,
unsaturated water content and Darcy velocity). **Add field** adds a row for any
field of the run (a field may have several rows); **Remove** deletes the selected
row. Projects saved before this change drop their hidden rows of other fields
when opened.

Selecting a field shows its **Variable**, **Show** and **Opacity** above one tab
per way the field can be drawn. Several displays can be on at once: each display
tab starts with its own **Show** box, and a check on the tab marks a display that
is on.

| Field | Tabs |
|-------|------|
| Scalar | **Fill** — flat, or **Smooth (interpolated)**; the classification editor; colors for cells without a value. **Filled contours** — band count and method (colors and range come from the Fill classification). **Contour lines** — **Mode** (level count or fixed interval + base), the line classification or **Interval** and **Base level**, line color, width, stroke style, **Index contour every** N and **Index width**, contour labels. **Labels** — cell value labels: color, decimals, font size, halo. **Data** — availability, the selected cell's value, CSV and GIS export. |
| Vector | **Arrows** — size by vector magnitude (frame range or a fixed scale in px per unit), a constant or a scalar field; length scaling; shortest and longest arrow; spacing, head size, shaft width. **Streaks** — length, width and spacing. **Color** — constant, by magnitude or by a scalar field, with its classification. **Data**. Surface vectors also have a **Dry cutoff** beside **Opacity**. |

The depth row's display tabs edit the depth passes: **Fill** shows the classes of
the flat or smooth fill being drawn; **Filled contours** the band classes and
**Interpolate band boundaries (marching triangles)**; **Contour lines** the
isoline **Levels** (**Mode**, **Count**, **Method**, **Interval**, **Base
level**), **Symbology** and **Labels**. The surface velocity row's **Streaks**
tab holds the animated flow streak settings, and its **Color** tab colors the
arrows only. When a row takes over the depth or velocity displays (a new run, an
older project, or the previous row removed or changed), its **Opacity** shows the
opacity they draw at; changing it sets every display of the row.

Every control applies straight to its sublayer, so the map repaints
immediately and the setting survives a project round-trip.

\fig{08_2d_results_style_panel.png, The 2D results style panel with the depth field on its Contour lines tab}


### Legends

There are two legend surfaces, driven by the same data.

**The Legend dock** (`Ctrl+5`) is a tree of every visible layer's legend
rows, grouped Layer → Item, with three columns — **Item**, **Color** and
**Size**. The Color column is click-to-edit, and each edit is pushed onto the
canvas undo stack, so `Ctrl+Z` reverses it uniformly across the dock, the
on-canvas legend and the map. The check box beside a layer takes the whole layer
out of the on-canvas legend while the map still draws it (the Layers panel hides
a layer on the map). Under each layer, its sublayers (and a SWMM model's element
types) are branches of the tree with their rows under them: a sub-heading holds
the rows of its section, and rows of one sublayer or element type without a
heading are gathered under its name. Each branch and row has a check box; a
branch's box shows or hides all its rows and is partly checked when only some
are shown. Right-clicking a sublayer row offers **Edit
Style…**, which opens the Layer Properties dialog focused on that sublayer's tab.

**The on-canvas legend** is a nearly opaque, draggable card painted over the map.
**View → Show Legend** toggles it. Drag it to move it, drag an edge or corner to
resize it, and use the mouse wheel to scroll its rows when it is taller than the
map. In the 3D view it stays clear of the view controls until you drag it; then
it stays where you put it. Right-clicking it opens:

| Item | What it does |
|------|--------------|
| **Change color…** | On a legend class row — recolors that class. |
| **Hide in legend** | Leaves the clicked row, layer heading, group or text line out of the legend (the map is unchanged). Hiding a sub-heading hides the rows under it; hiding a color bar hides the bar. |
| **Rename in legend…** | Changes the clicked line's text in the legend only; an empty name restores the original. For a color bar's title, the new text replaces both the name and the units. |
| **Start new column here** | Starts a new legend column at the clicked line. |
| **Hide layer "…"** | Hides the layer the clicked row belongs to. |
| **Move layer up** / **Move layer down** | Reorders that layer in the stack. |
| **Properties…** | Opens Legend Properties. |
| **Copy legend as image** | Puts the whole legend, also rows scrolled out of view, on the clipboard. |
| **Auto-size legend** | Sizes the box to its contents. |
| **Reset layout** | Returns every legend setting to its default. |
| **Hide legend** | Same as clearing **Show Legend**. |

Every legend edit — from this menu, Legend Properties, the Properties panel, the
Legend dock, or dragging and resizing — is a step on the map's undo stack, so
`Ctrl+Z` undoes it. Quick edits of one setting (holding a spin box arrow, for
example) are one step.

#### Legend Properties

**Legend Properties** is a modeless dialog over the shared legend style. Edits
apply at once; **Close** keeps them and `Ctrl+Z` undoes them. **Reset** restores
every built-in default. The tabs:

| Tab | Settings |
|-----|----------|
| **Items** | **Follow the map** (layers in map order, new layers added). Clear it to choose the order, add groups and text lines, and keep new map layers out until **Add layers…** lists them. The tree shows every layer, its sublayers and their rows (arranged as in the Legend dock), groups and text lines; a check box shows or hides the item in the legend (the map still draws it) and double-clicking renames it. Clearing a sub-heading (such as **Depth (m)** or **Conduits — Flow**) also leaves out the rows under it, and clearing any row of a color bar leaves out the bar; those rows show grayed out. **Up**/**Down** reorder, **Into group**/**Out of group** move a layer, group or text line into the group above it or out of its group, **Add group** and **Add text** add after the selection, and **Remove** takes an item out (a group's contents stay). The selected item's settings are on tabs. **General**: its name in the legend, its heading (group heading, sub-heading or hidden), **Start a new column here**, **Rows side by side** (a layer's rows in several sub-columns), how its color ramps are shown, and its symbol width and height. **Numbers**: the layer's own number format — decimal places or significant figures and how many, dropping trailing zeros, a thousands separator, text before the values, units after them and the text between a range's two ends. It is the layer's style setting, so the Layer Style dialog and the Legend dock show the same numbers, and it applies to every color scheme of the layer (each element type of a SWMM model, every 2D result). **Color bar**: the layer's own bar direction, value labels (at the two ends or evenly spaced), length, thickness, number of evenly spaced values, high or low value at the top, and out-of-range caps. **Text**: the layer's (or group's) own heading font and color, and the layer's own font and color for its rows and color bar values. **Counts**: the layer's own choice of feature counts and of only the rows seen in the map view. Each layer setting left at **As the legend** follows the legend's tabs. Turning **Follow the map** back on keeps each item's settings but drops the order, groups and text lines. |
| **Layout** | The title and its text; the number of columns, equal column widths, whether a layer's rows may continue in the next column, the space between columns and lines between them; long labels shortened with "…" or wrapped onto more lines (at the widest label, and optionally at a chosen text such as `\|`); a fixed width and height or **Fit to content**; **Only items with features in the map view** and **Feature counts after the labels** (vector layers; other layers list all their rows). |
| **Fonts** | Font, size, bold, italic, color and alignment of the title, group headings, sub-headings and items; font and color of the color bars' titles and values. |
| **Symbols** | The swatch size and symbol width and height; symbols as on the map (the space grows) or fitted to the width and height; the smallest and largest symbol drawn; symbols left or right of their labels and the space between; line samples straight, zigzag or S-curve; fill samples as rectangles, rounded rectangles or ellipses, outlined in a darker shade of the fill or a chosen color. **Color ramps**: continuous fields as a color bar or as swatches, the bar's direction, length and thickness; its values at the two ends or evenly spaced, and how many; **Say "and above" at the top value**; the title above the bar and the space below it; the units in the title or after each value; high values at the top or bottom, the number format and decimals, its outline and tick marks, end caps in the below- and above-range colors, and the space to its values. |
| **Spacing** | Margins inside the box (left, top, right, bottom); space below the title, above groups, below group headings, above sub-headings, below rows and between wrapped lines; indents of group headings (and each group level), sub-headings and rows. |
| **Box** | The anchor (a corner, a side's middle, or where dragged) and its gaps to the map's sides and top and bottom; opacity; the frame (shown, color, width, solid, dashed, dotted or dash-dot, corner radius); the background (none, solid or a gradient); and a drop shadow (color and offset). The date/time box has the same box settings. |

**Presets** starts with the two built-in looks. **Card (horizontal bars)**, the
look of a new legend, draws each color bar lying down in a white card, with its
name and units above it and its lowest and highest value below its ends.
**Classic (vertical bars)** is the look of earlier versions: a standing bar with
evenly spaced values that each carry the units. Either is a starting point for
your own changes, and one `Ctrl+Z` undoes the switch.

**Presets** also saves the legend's look to a `.oswlegend` file and loads one — the
look only: the title text, the items, the position and a fixed size stay as they
are. **Use as default for new legends** makes the current look the starting point
of every new legend; **Restore built-in default for new legends** undoes that.

Continuous color fields (a pseudo-color or graduated raster, the 2D depth and
result fills) are drawn as a color bar by default. The bar's title is the
result's name and units, such as *Tracer, mg/L*, on two lines when it is long; a
raster's bar has no title of its own, as the layer heading names it. The highest value reads, for example,
*25 and above* when the layer's range was set by hand and higher values take the
top color. Evenly spaced values that would touch each other are thinned out. A
legend narrower than a horizontal bar shortens the bar. While the
**Symbols** tab's number format is **Auto**, a bar writes its values in its
layer's number format.

Clicking the legend on the map shows the same settings in the Properties panel,
grouped as on the tabs, and edits made in either place, or by dragging the
legend, show in both. A legend saved by an earlier version keeps its Classic look
when it is opened; choose **Presets → Card (horizontal bars)** to change it.

\figtodo{08_legend_dock_and_overlay.png, The Legend dock beside the draggable on-canvas legend}

### Annotation text style

Placing a text annotation with the **Add Text** tool opens **Add Text
Annotation**; clicking an existing annotation with the same tool reopens it as
**Edit Text Annotation**. A **Text** field sits at the top for the label itself,
above a property tree exposing every style attribute with a type-appropriate
editor — color pickers for colors, a font dialog for fonts, checkboxes for
toggles, spin boxes for numbers:

- position (**x**, **y**) and **rotation**;
- **font** and **fill color**;
- outline: **enabled**, **color**, **width**;
- halo: **enabled**, **color**, **radius**;
- background: **enabled**, **fill color**, **outline color**, **outline
  width**, **padding**, **corner radius**.

Placement is undoable. Note that edits made while *editing* an existing
annotation commit as you make them — Cancel does not roll them back.

### Where styles are stored

Styling lives in the project's `.oswp` sidecar, not in the `.inp` — SWMM's input
format has nowhere to put it. The sidecar records each layer's renderer, the
per-kind renderers for model and results layers, rule lists and their metadata,
label configuration, per-sublayer visibility, opacity and style settings, the
legend overlay style, and basemap connection details. Custom color ramps and
the style library are stored per user, outside the project, so they follow you
between projects. See \ref manual_projects.

Two file formats are easy to confuse. A `.swmm-style.json`, written by **Export
style…** in Layer Properties, holds *one layer's full style* — renderer,
attribute, classification, labels — and is read back with **Import style…**. A
`.swmm-rule.json` is the Style Manager's library format: a *rule list* saved
with **Save current…** and applied to any layer of the same kind with **Apply
to layer**.

## Tips and gotchas

- **The dock has no Cancel.** Edits in the Layer Styling dock are live and
  immediate. Use the dialog when you want a Cancel to fall back on.
- **Cancel in the dialog rolls back *everything*** you changed since it opened,
  including edits you already pressed Apply for.
- **A grayed-out renderer tells you why.** Graduated needs a numeric attribute,
  Categorized and Rule-based need any attribute; the tooltip on the disabled
  entry names the reason.
- **Editing a break switches the method to Manual.** That is intended — otherwise
  the next recompute would throw your hand-tuned edge away.
- **Per-frame auto-stretch changes the legend every frame.** For an animation
  people will compare across time steps, use *Fixed over run* or an explicit
  custom range.
- **Custom ramps are per user, not per project.** A colleague opening your
  `.oswp` sees the ramp's colors (they are stored with the style) but will not
  find it in their ramp library.
- **A few entries are placeholders.** The kind-row Style submenu was folded into
  the Symbology tab's renderer dropdown, and Copy Style / Paste Style on the
  layer context menu are disabled — use Export style… / Import style… or the
  Style Manager instead.
- **`.qml` import is a minimal subset.** Rules whose renderer has no counterpart
  here are skipped, and the count of skipped rules is reported.

## Related

- \ref manual_layers — the Layers panel; layer properties and data sources
- \ref manual_map_navigation — how styled layers are composited on the canvas
- \ref manual_results — result variables and map animation
- \ref manual_2d_mesh — what the mesh sublayers represent
- \ref manual_map_editing — placing text annotations
- \ref manual_projects — what the `.oswp` sidecar stores
- \ref manual_preferences — default node and link pens; brushes and sizes
- \ref manual_performance — the cost of labels; wireframes and isolines
