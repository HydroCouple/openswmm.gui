# SWMMVis

SWMMVis is HydroCouple’s Qt desktop interface for stormwater modeling. [OpenSWMM Engine](https://github.com/HydroCouple/openswmm.engine) is developed by Caleb Buahin and HydroCouple Developers. It builds on EPA SWMM 5.

[![Build and Package](https://github.com/HydroCouple/openswmm.gui/actions/workflows/build_and_test.yml/badge.svg?branch=swmm6_gui)](https://github.com/HydroCouple/openswmm.gui/actions/workflows/build_and_test.yml)
[![Documentation](https://github.com/HydroCouple/openswmm.gui/actions/workflows/documentation.yml/badge.svg?branch=swmm6_gui)](https://github.com/HydroCouple/openswmm.gui/actions/workflows/documentation.yml)
[![CodeQL](https://github.com/HydroCouple/openswmm.gui/actions/workflows/codeql.yml/badge.svg?branch=swmm6_gui)](https://github.com/HydroCouple/openswmm.gui/actions/workflows/codeql.yml)
[![OpenSSF Scorecard](https://api.securityscorecards.dev/projects/github.com/HydroCouple/openswmm.gui/badge)](https://securityscorecards.dev/viewer/?uri=github.com/HydroCouple/openswmm.gui)
[![Issues](https://img.shields.io/github/issues/HydroCouple/openswmm.gui)](https://github.com/HydroCouple/openswmm.gui/issues)
[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)

<table>
  <tr>
    <td width="50%">
      <img src="https://raw.githubusercontent.com/HydroCouple/openswmm.gui/swmm6_gui/resources/images/bellinge-3d.gif" alt="SWMMVis flying through a 3D view of the Bellinge model as flood water spreads: the sewer network at its true depths under the terrain, flow streaks on the water, and the sewer and ground profiles filling in step">
    </td>
    <td width="50%">
      <img src="https://raw.githubusercontent.com/HydroCouple/openswmm.gui/swmm6_gui/resources/images/outfall-plume.gif" alt="3D view of a storm sewer discharging into a river: a red tracer plume leaves the outfall, hugs the near bank and stretches downstream, then drains away once the release stops">
    </td>
  </tr>
  <tr>
    <td valign="top"><em>Bellinge, Denmark: the 29 June 2012 storm scaled to ten times the rain, heights drawn four times.</em></td>
    <td valign="top"><em>Example on a made-up river reach: a tracer enters the sewer at 100 mg/L for 20 minutes. Simulated with the full 2D shallow-water solver; heights drawn two and a half times.</em></td>
  </tr>
</table>

[GUI documentation](https://www.hydrocouple.org/openswmm.gui/) · [Engine documentation](https://hydrocouple.org/openswmm.engine) · [Engine source](https://github.com/HydroCouple/openswmm.engine)

> **Alpha software.** SWMMVis 6.0 is in alpha testing. Expect rough edges, keep copies of your
> models, and please [report what you find](https://github.com/HydroCouple/openswmm.gui/issues).

---

## Download and install

Installers are on the [Releases page](https://github.com/HydroCouple/openswmm.gui/releases). Each
release lists a `SHA256SUMS` file for checking a download.

| Platform | File | Install |
|---|---|---|
| macOS 14 or later (Apple Silicon or Intel) | `.dmg` | Open it and drag SWMMVis to Applications. Pick the file for your processor. |
| Windows 10 and 11 (64-bit) | `.exe` | Run the installer. See the note below. |
| Linux (x86-64) | `.AppImage` or `.tar.gz` | Make the AppImage executable (`chmod +x`) and run it, or unpack the archive and run `bin/SWMMVis`. |

**Windows: the installer is not signed yet.** Windows shows a blue "Windows protected your PC"
panel; choose **More info**, then **Run anyway**. On Windows 11 with Smart App Control turned on,
unsigned programs are blocked and there is no override: the installer runs only with Smart App
Control off. To check that your download is the file we published, compare its hash with
`SHA256SUMS`:

```powershell
Get-FileHash .\SWMMVis-<version>-win64.exe -Algorithm SHA256
```

## What it does

- **Network models.** Build, edit and validate SWMM models on a map, with undo, and open and save standard `.inp` files.
- **GIS map.** Vector, raster, WMS/WMTS and XYZ tile layers with coordinate-system reprojection; import and export through GDAL.
- **2D overland flow.** Generate a 2D mesh, assign cell data by layer or selection, and couple the mesh to the network.
- **3D view.** The network at its true depths under the terrain, the water surface, flow streaks and particles, on your own terrain or online terrain.
- **Results, live and saved.** Maps, time-series plots, profile plots along the network and across the mesh, and tables, updating during a run or read from a saved one.
- **Scenarios.** Named runs, compared side by side in plots and reports.
- **Groundwater (experimental).** Not yet validated. Options, boundaries and layer assignments for the 2D aquifer, with the water table and unsaturated zone drawn in the profiles.
- **Particle tracking.** Trace paths through the 2D velocity field.
- **Flow-unit conversion.** Change a model's flow units and convert its values in one step.
- **Two engines.** Run a model with OpenSWMM Engine 6 or with the bundled EPA SWMM 5.2.4.
- **GPU acceleration.** The 2D solver runs on multi-core CPUs, on Apple GPUs (Metal, macOS 15 or later) and, experimentally, on NVIDIA GPUs (CUDA).
- **Automation (Python).** Run scripts against open models and write your own Analysis Toolbox tools; ships with its own Python.
- **Data Sources.** Extensions from the plugin catalogue that find USGS monitoring locations and 3DEP elevation products for the map area, download the observations or elevation tiles you select, and build design storms from NOAA Atlas 14.
- **Extensions.** A public SDK for adding ribbon commands, panels and views as plugins.

## Build from source

Build and install [OpenSWMM Engine](https://github.com/HydroCouple/openswmm.engine) first, set
`VCPKG_ROOT` and `QT_ROOT_DIR` (Qt 6.9.3), then:

```bash
git clone -b swmm6_gui https://github.com/HydroCouple/openswmm.gui.git
cd openswmm.gui
cmake --preset=Darwin            # or Linux, Windows
cmake --build --preset=Darwin
```

The full instructions, the dependency versions, the plugin options and the tests are in
[docs/development/BUILDING.md](docs/development/BUILDING.md).

## Documentation

The [GUI documentation](https://www.hydrocouple.org/openswmm.gui/) holds the user manual, the
**GUI Extensions** author guide and the SDK reference.

## How to cite

Cite [SWMMVis (OpenSWMM GUI)](CITATION.cff) with its version or full commit. For simulations, also cite the [OpenSWMM Engine version used](https://github.com/HydroCouple/openswmm.engine#how-to-cite).

## Contributing

Contributions are welcome: bug reports, fixes, new features, docs, tests, and examples.

1. Read [CONTRIBUTING.md](CONTRIBUTING.md) for the development workflow and the [Code of Conduct](CODE_OF_CONDUCT.md).
2. Fork the repo and create a feature branch.
3. Build the application and ensure the relevant unit and GUI tests pass with `ctest` (see [BUILDING.md](docs/development/BUILDING.md#tests)).
4. Follow existing style and naming, and update documentation for user-facing changes.
5. Open a PR against `dev`.

### Contributor License Agreement

First-time contributors must sign the project [CLA](CLA.md) before a pull request can be merged. The CLA grants the project a perpetual, royalty-free copyright and patent license to your contributions and preserves the project's ability to relicense in the future; **you retain full copyright ownership** of your work.

Sign by posting the following comment on your pull request, or by email as described in [CLA §9](CLA.md#9-how-to-sign):

> I have read the CLA Document and I hereby sign the CLA.

Once signed, the CLA covers future contributions to this project. Automated CLA signing is not yet enabled; see the CLA for current instructions.

Organizations contributing through their employees or designated contributors must also submit a [Corporate CLA (CCLA)](CCLA.md), as described in [CLA §6](CLA.md#6-corporate-contributors). The CCLA supplements the individual CLA. Complete Schedules A, B, and C and submit the agreement using the instructions in those documents.

## License

SWMMVis is distributed under the **GNU General Public License, version 3 or later**. See [LICENSE](LICENSE).

## Acknowledgments

SWMMVis builds on the [OpenSWMM engine](https://github.com/HydroCouple/openswmm.engine) and uses Qt and GDAL for its interface and GIS capabilities. See [AUTHORS.md](AUTHORS.md) for project contributors and acknowledgments.

## Disclaimer

This open-source project is provided on an "as is" basis and the user assumes responsibility for its use.
