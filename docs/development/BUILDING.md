# Building SWMMVis from source

This page holds the full build instructions. The [README](../../README.md) has the short form.

## Dependencies

| Dependency | Version | Notes |
|---|---|---|
| [Qt](https://www.qt.io/) | 6.9.3 | The version the packages are built with. Widgets, OpenGL, Network, Concurrent, Svg, Charts, Quick. |
| [vcpkg](https://github.com/microsoft/vcpkg) | `2026.07.29` | Installs GDAL, PROJ and the other libraries listed in `vcpkg.json` |
| [OpenSWMM Engine](https://github.com/HydroCouple/openswmm.engine) | branch `swmm6_rel` | Built and installed first; SWMMVis links the installed package |
| [QPropertyModel](https://github.com/cbuahin/QPropertyModel) | branch `dev` | Property editor. A sibling `../QPropertyModel` checkout is used when present; otherwise it is fetched. |
| [MeshKit](https://github.com/HydroCouple/MeshKit) | pinned release tag | Mesh generation. A sibling `../MeshKit` checkout is used when present; otherwise it is fetched. |
| [Data Sources](https://github.com/HydroCouple/hydrocouple.gui.data) | pinned revision | Only with `-DSWMMVIS_BUNDLE_DATA_PLUGIN=ON`; a sibling `../openswmm.gui.data` checkout takes precedence |
| [SWMMVis Automation](https://github.com/HydroCouple/hydrocouple.gui.python) | pinned revision | The Python plugin; see [below](#swmmvis-automation) |
| [QtKeychain](https://github.com/frankosterfeld/qtkeychain) | 0.14.3, pinned | Keeps AI provider keys in the system's password store. Fetched automatically; on Linux install `libsecret-1-dev` first. |
| CMake | 3.21+ | Build system |
| Ninja | any recent | The presets use the Ninja generator |

## 1. Clone the repositories

```bash
# From the directory that will contain all repos:
git clone -b swmm6_gui  https://github.com/HydroCouple/openswmm.gui.git
git clone -b swmm6_rel  https://github.com/HydroCouple/openswmm.engine.git
git clone               https://github.com/microsoft/vcpkg.git

cd vcpkg
git checkout 2026.07.29
./bootstrap-vcpkg.sh   # Windows: bootstrap-vcpkg.bat
cd ..
export VCPKG_ROOT=$PWD/vcpkg
```

## 2. Install Qt 6

Install Qt 6.9.3 with the [Qt Online Installer](https://www.qt.io/download), then set
`QT_ROOT_DIR` to the kit directory:

```bash
# Linux example
export QT_ROOT_DIR=$HOME/Qt/6.9.3/gcc_64
# macOS example
export QT_ROOT_DIR=$HOME/Qt/6.9.3/macos
```

## 3. Build and install the engine

SWMMVis links a prebuilt, installed engine through `find_package(OpenSWMMEngine)`. By default it
looks in `../openswmm.engine/install/<System>`, where `<System>` is `Darwin`, `Linux` or
`Windows`. Pass `-DOPENSWMMENGINE_INSTALL_DIR=<prefix>` to use another install.

```bash
cd openswmm.engine

# macOS; use the Linux or Windows preset and folder names on those systems
cmake --preset Darwin -DCMAKE_INSTALL_PREFIX=$PWD/install/Darwin
cmake --build   build/darwin
cmake --install build/darwin
cd ..
```

## 4. Configure and build SWMMVis

```bash
cd openswmm.gui

# macOS (Release)
cmake --preset=Darwin
cmake --build --preset=Darwin

# Linux (Release)
cmake --preset=Linux
cmake --build --preset=Linux

# Windows (Release), from a Visual Studio Developer Prompt
cmake --preset=Windows
cmake --build --preset=Windows
```

Debug builds append `-debug` to the preset name (for example `Darwin-debug`). The build presets
build the `package` target, so a build also produces the installer for the platform.

## Data Sources plugin

Users install the three Data Sources GUI plugins from the plugin catalogue, so the default
build leaves them out. A released plugin needs the same compiler as SWMMVis; to use the
plugins in a build of your own, configure with `-DSWMMVIS_BUNDLE_DATA_PLUGIN=ON`. This
compiles them against the current GUI SDK into `plugins/gui` beside the executable. On macOS
this is `SWMMVis.app/Contents/MacOS/plugins/gui`; installed Windows/Linux packages use
`bin/plugins/gui`. The same modules and license notices are included by CPack.
A Data-only rebuild refreshes application deployment and signing automatically.

Configure with `-DOPENSWMM_DATA_SOURCE_DIR=/path/to/openswmm.gui.data` to choose a
checkout. A build folder configured before the default changed keeps the plugins until it is
configured with `-DSWMMVIS_BUNDLE_DATA_PLUGIN=OFF`.
`OPENSWMM_DATA_GIT_REPOSITORY` and `OPENSWMM_DATA_GIT_TAG` override the fallback
source/revision. SDK-only builds do not fetch or build Data. Embedded Data tests
are off by default; enable `OPENSWMM_DATA_BUILD_TESTS` to build them with the GUI.

## SWMMVis Automation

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

## Tests

```bash
cmake --preset=Darwin -DSWMMVIS_BUILD_TESTS=ON
cmake --build --preset=Darwin
ctest --test-dir build/darwin -C Release --output-on-failure
```

## API documentation

Generated with Doxygen. The Documentation workflow builds it on each push to `dev` and
`swmm6_gui` and publishes it to GitHub Pages.

```bash
cd docs
doxygen Doxyfile   # output: docs/html/
```

The GUI documentation includes the user manual, the **GUI Extensions** author
guide, and references for the public SDK and private extension implementation.
The SDK and extension host belong to this repository; individual plugins can
be developed in separate repositories against the installed SDK.
