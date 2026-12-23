# SWMMVis

SWMMVis is HydroCouple’s Qt desktop interface for stormwater modeling. [OpenSWMM Engine](https://github.com/HydroCouple/openswmm.engine) is developed by Caleb Buahin and HydroCouple Developers. It builds on EPA SWMM 5.

<p align="center">
  <img src="https://raw.githubusercontent.com/HydroCouple/openswmm.gui/swmm6_gui/resources/images/swmmvis-demo.gif" alt="SWMMVis animating 2D flood results over an aerial basemap" width="900">
</p>

*Animated 2D flood results in SWMMVis.*

[![Build and Package](https://github.com/HydroCouple/openswmm.gui/actions/workflows/build_and_test.yml/badge.svg?branch=swmm6_gui)](https://github.com/HydroCouple/openswmm.gui/actions/workflows/build_and_test.yml)
[![Documentation](https://github.com/HydroCouple/openswmm.gui/actions/workflows/documentation.yml/badge.svg?branch=swmm6_gui)](https://github.com/HydroCouple/openswmm.gui/actions/workflows/documentation.yml)
[![CodeQL](https://github.com/HydroCouple/openswmm.gui/actions/workflows/codeql.yml/badge.svg?branch=swmm6_gui)](https://github.com/HydroCouple/openswmm.gui/actions/workflows/codeql.yml)
[![OpenSSF Scorecard](https://api.securityscorecards.dev/projects/github.com/HydroCouple/openswmm.gui/badge)](https://securityscorecards.dev/viewer/?uri=github.com/HydroCouple/openswmm.gui)
[![Issues](https://img.shields.io/github/issues/HydroCouple/openswmm.gui)](https://github.com/HydroCouple/openswmm.gui/issues)
[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)

[GUI documentation](https://www.hydrocouple.org/openswmm.gui/) · [Engine documentation](https://hydrocouple.org/openswmm.engine) · [Engine source](https://github.com/HydroCouple/openswmm.engine)

---

## How to cite

Cite [SWMMVis (OpenSWMM GUI)](CITATION.cff) with its version or full commit. For simulations, also cite the [OpenSWMM Engine version used](https://github.com/HydroCouple/openswmm.engine#how-to-cite).

## Overview

A new GIS-based graphical user interface being developed for SWMM 6.0. The application is built with C++20 and the Qt 6 framework, providing tight integration with the next-generation OpenSWMM computational engine.

Key capabilities:

- Interactive map canvas with pan/zoom, CRS reprojection, and layer management (vector, raster, WMS/WMTS, XYZ tiles, SWMM model & results layers)
- SWMM model setup, editing, and validation
- Simulation control and results visualization
- Groundwater options, exterior head/flow and chemistry boundaries, bulk/SIGMA layer initial assignments, combined layered chemistry and porous soil heat, and per-species layer results with validation and undo (requires the matching development engine)
- GIS data import/export via GDAL

The matching development engine supports qualified standalone CPU RK2 groundwater, chemistry/age, soil heat, finite surface/soil contacts and accepted surface latent cooling. Surface boundaries, copied runtime sources and weather participate in the same accepted transaction. Owned water-only degree-day/UEB snow and independent water-only or qualified native LEGACY pollutant networks also support managed RK2 restart. Managed numerical, binary or mesh-HDF5 sessions preserve calendars, native weather and immutable hourly meteorology, pending batches and receipts. Further thermal and network/catchment combinations retain their documented restrictions; see the [qualified transport profiles](https://github.com/HydroCouple/openswmm.engine/blob/swmm6_rel/docs/design/groundwater-transport.md).

## Dependencies

| Dependency | Version | Notes |
|---|---|---|
| [Qt](https://www.qt.io/) | 6.5+ | Widgets, OpenGL, Network, Concurrent, Svg, Charts |
| [GDAL](https://gdal.org/) | 3.x | GIS/CRS support — installed via vcpkg |
| [openswmm.engine](https://github.com/HydroCouple/openswmm.engine) | branch `swmm6_rel` | Engine — expected at `../openswmm.engine` |
| [QPropertyModel](https://github.com/cbuahin/QPropertyModel) | branch `dev` | Property editor — expected at `../QPropertyModel` |
| [Data Sources](https://github.com/HydroCouple/hydrocouple.gui.data) | pinned CMake revision | Built and bundled automatically; a sibling `../openswmm.gui.data` checkout takes precedence |
| [OpenSWMM Mentor](https://github.com/HydroCouple/openswmm-mentor) | pinned CMake revision | Optional: built and bundled with `-DSWMMVIS_BUNDLE_MENTOR_PLUGIN=ON`; a sibling `../openswmm-mentor` checkout takes precedence |
| [vcpkg](https://github.com/microsoft/vcpkg) | `2025.03.19` | Package manager |
| CMake | 3.21+ | Build system |

## Building

### 1. Clone sibling repositories

Sibling checkouts provide a convenient local development layout. QPropertyModel
and Data Sources are fetched automatically when no local checkout is available:

```bash
# From the directory that will contain all repos:
git clone -b swmm6_gui  https://github.com/HydroCouple/openswmm.gui.git
git clone -b swmm6_rel  https://github.com/HydroCouple/openswmm.engine.git openswmm.engine
git clone -b dev        https://github.com/cbuahin/QPropertyModel.git QPropertyModel
git clone               https://github.com/microsoft/vcpkg.git

cd vcpkg
./bootstrap-vcpkg.sh   # Windows: bootstrap-vcpkg.bat
cd ..
```

### 2. Install Qt 6

Download and install Qt 6.5+ via the [Qt Online Installer](https://www.qt.io/download), then set the `QT_ROOT_DIR` environment variable to point to the kit directory:

```bash
# Linux example
export QT_ROOT_DIR=$HOME/Qt/6.7.0/gcc_64
# macOS example
export QT_ROOT_DIR=$HOME/Qt/6.7.0/macos
```

### 3. Configure and build

```bash
cd openswmm.gui

# macOS (Release)
cmake --preset=Darwin
cmake --build --preset=Darwin

# Linux (Release)
cmake --preset=Linux
cmake --build --preset=Linux

# Windows (Release) — from a Visual Studio Developer Prompt
cmake --preset=Windows
cmake --build --preset=Windows
```

Debug builds append `-debug` to the preset name (e.g., `Darwin-debug`).

The default build also compiles the Data Sources GUI plugin against the current
GUI SDK and bundles it in `plugins/gui` beside the executable. On macOS this is
`SWMMVis.app/Contents/MacOS/plugins/gui`; installed Windows/Linux packages use
`bin/plugins/gui`. The same module and license notices are included by CPack.
A Data-only rebuild refreshes application deployment and signing automatically.

Configure with `-DOPENSWMM_DATA_SOURCE_DIR=/path/to/openswmm.gui.data` to choose a
checkout, or `-DSWMMVIS_BUNDLE_DATA_PLUGIN=OFF` to omit the bundled plugin.
`OPENSWMM_DATA_GIT_REPOSITORY` and `OPENSWMM_DATA_GIT_TAG` override the fallback
source/revision. SDK-only builds do not fetch or build Data. Embedded Data tests
are off by default; enable `OPENSWMM_DATA_BUILD_TESTS` to build them with the GUI.

SWMMVis Automation, the Python plugin, is bundled the same way. It needs the
external-engine `openswmm` wheel of this build's engine. `-DSWMMVIS_OPENSWMM_WHEEL=<wheel>`
names one. Otherwise the configure builds it with openswmm.engine's
`python/scripts/build_external_engine_wheel.py`, from the engine checkout the install
came from: `OPENSWMMENGINE_SOURCE_DIR`, by default two folders above
`OPENSWMMENGINE_INSTALL_DIR`. It uses a Python of the runtime's version (3.13), given by
`SWMMVIS_OPENSWMM_WHEEL_PYTHON` or found as `python3.13` on `PATH`. The venv, the logs and
the wheel are in `<build>/openswmm-wheel`. The wheel is reused until the engine install, the
engine's committed `python/` folder or the script changes. To rebuild it after uncommitted
changes to the bindings, delete that folder.

`SWMMVIS_BUNDLE_PYTHON_PLUGIN` controls bundling:
- `AUTO`, the default, bundles the plugin when it has the wheel or can build it, and when
  this build's Qt is a version the plugin's PySide6 is pinned for. Otherwise it says why
  in the configure output.
- `ON` requires the plugin; the CI packages are built with it.
- `OFF` omits the plugin.

The plugin module goes in `plugins/gui`, and its own CPython runtime (`swmmvis_python/`) goes
beside it. On macOS the runtime goes in `SWMMVis.app/Contents/Resources/swmmvis_python`, and
each of its Mach-O files is signed before the bundle. The runtime's `licenses/` folder (license
texts and `THIRD_PARTY_NOTICES.txt`) also goes to `licenses/openswmm.gui.python`, beside the Data
plugin's.

`SWMMVIS_AUTOMATION_SOURCE_DIR` chooses a checkout; otherwise a sibling
`openswmm.gui.python` is used, else `SWMMVIS_AUTOMATION_GIT_REPOSITORY` at
`SWMMVIS_AUTOMATION_GIT_TAG`. The plugin downloads its pinned runtime and wheels into
`SWMMVIS_PYTHON_DOWNLOAD_DIR` and checks each against its SHA-256.

### 4. Run tests

```bash
cmake --preset=Darwin -DSWMMVIS_BUILD_TESTS=ON
cmake --build --preset=Darwin
ctest --test-dir build/darwin -C Release --output-on-failure
```

## API Documentation

Generated with Doxygen and published to GitHub Pages on every push to `main`/`swmm6_gui`:

```bash
cd docs
doxygen Doxyfile   # output → docs/html/ from the repository root
```

The GUI documentation includes the user manual, the **GUI Extensions** author
guide, and references for the public SDK and private extension implementation.
The SDK and extension host belong to this repository; individual plugins can
be developed in separate repositories against the installed SDK.

## Contributing

Contributions are welcome — bug reports, fixes, new features, docs, tests, and examples.

1. Read [CONTRIBUTING.md](CONTRIBUTING.md) for the development workflow and the [Code of Conduct](CODE_OF_CONDUCT.md).
2. Fork the repo and create a feature branch.
3. Build the application and ensure the relevant unit and GUI tests pass with `ctest` (see [Building](#building)).
4. Follow existing style and naming, and update documentation for user-facing changes.
5. Open a PR against `dev`.

### Contributor License Agreement

First-time contributors must sign the project [CLA](CLA.md) before a pull request can be merged. The CLA grants the project a perpetual, royalty-free copyright and patent license to your contributions and preserves the project's ability to relicense in the future; **you retain full copyright ownership** of your work.

Sign by posting the following comment on your pull request, or by email as described in [CLA §9](CLA.md#9-how-to-sign):

> I have read the CLA Document and I hereby sign the CLA.

Once signed, the CLA covers future contributions to this project. Automated CLA signing is not yet enabled; see the CLA for current instructions.

### Corporate Contributor License Agreement

Organizations contributing through their employees or designated contributors must also submit a [Corporate CLA (CCLA)](CCLA.md), as described in [CLA §6](CLA.md#6-corporate-contributors). The CCLA supplements the individual CLA. Complete Schedules A, B, and C and submit the agreement using the instructions in those documents.

## License

SWMMVis is distributed under the **GNU General Public License, version 3 or later** — see [LICENSE](LICENSE).

## Acknowledgments

SWMMVis builds on the [OpenSWMM engine](https://github.com/HydroCouple/openswmm.engine) and uses Qt and GDAL for its interface and GIS capabilities. See [AUTHORS.md](AUTHORS.md) for project contributors and acknowledgments.

## Disclaimer

This open-source project is provided on an "as is" basis and the user assumes responsibility for its use.
