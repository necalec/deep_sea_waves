# Deep Sea Waves architecture

This guide covers the application’s modules, thread ownership, and how to extend the numerical solver.

## Technology stack

| Technology | Role |
|---|---|
| C++17 and the STL | Icosphere storage, domain models, file formats, and simulation setup |
| Qt Quick / QML 6.8 | User interface, input handling, layout, and reactive property bindings |
| `QQuickRhiItem` and QRhi | Custom rendering and compute passes in the Qt Quick scene graph |
| Vulkan | Globe rendering and numerical simulation on the GPU |
| GLSL 4.40 and QShader Baker | Shader source code and portable `.qsb` packages |
| Qt Concurrent | Background mesh generation, data import, source preparation, and file operations |
| NetCDF-C, HDF5, and zlib | Global bathymetry import from NetCDF |
| Qt Linguist | Russian source strings and English interface translations |
| QSettings | User preferences |
| qmake and vcpkg | Project builds and native dependency management |

## Design principles

### Deterministic icosphere

Each refinement step divides every face into four children in a fixed order. Level $L$ contains $20\cdot4^L$ cells. Geometry, terrain, simulation results, and transitions between levels all share the same cell ordering.

Direct construction of the final level in compact `IcosphereCell` objects avoids a second full array of intermediate faces. A bounded queue transfers geometry to the render thread in batches of 524,288 cells.

### Compact computational domain

The solver stores only water cells and their land neighbors. Those neighbors serve as reflecting ghost cells along the shoreline. A separate mapping links global cell indices to compact indices.

Compute passes run only in the active region around the wavefront. Before each full SSPRK2 step, the region expands by two rings of neighboring cells, matching the reach of the two stages.

### Simulation and display resolutions

The solver runs at the selected mesh resolution. At levels 10 and 11, wave rendering and periodic snapshots use level 9. Each display cell corresponds to a contiguous group of full-resolution descendants.

The peak displacement field $\max_t|\eta|$ retains full resolution. Asynchronous GPU readback supplies tide gauge readings, the value under the pointer, statistics, and snapshots.

### Numerical model strategies

Each `WaveCalculationStrategy` defines a stable model identifier, physical parameters, a shader set, and ordered sequences of compute passes.

`WaveCalculationStrategyRegistry` is the single registry for built-in models. `WaveSimulationGpu` manages QRhi resources and executes the passes for every model without branching on model IDs.

### Revisions and ownership

The mesh, terrain, model, source blocks, tide gauges, and readback requests each have independent revision counters. The application accepts background results only if their revisions still match the current state.

Large immutable objects pass between threads via `std::shared_ptr<const T>`. The GUI thread owns QML state. The render thread owns QRhi resources.

### Level 11 fallback

Level 11 is the experimental upper limit of the monolithic solver. If mesh construction fails, system memory runs out, or QRhi resource allocation fails, the application falls back to level 10 with procedural terrain.

## Module boundaries

The [C++ sources](src/) implement the solver, rendering, and data management. The [QML components](qml/) define the interface. [Shaders](shaders/) contain the graphics and compute programs.

```mermaid
flowchart TD
    QML[QML interface] --> Item[IcosphereItem]
    Item --> Geometry[Icosphere and spatial queries]
    Item --> Formats[Data import and file formats]
    Item --> Preparation[Simulation setup]
    Preparation --> Registry[Strategy registry]
    Registry --> Strategy[Numerical strategy]
    Item --> Renderer[IcosphereItemRenderer]
    Renderer --> GPU[WaveSimulationGpu]
    GPU --> Strategy
    GPU --> Shaders[Graphics and compute shaders]
```

Dependencies run from the interface to the domain and computational layers. Geometry, file formats, and numerical models are independent of QML.

| Component | Responsibility |
|---|---|
| `src/main.cpp`, `qml/main.qml` | Application startup, Vulkan selection, QML type registration, and top-level layout |
| QML components | Presentation, input validation, and calls to the public `IcosphereItem` API |
| `languagemanager.*`, `backenderrortranslator.*` | Interface language selection and translation of backend errors at the UI boundary |
| `icosphere.*` | Deterministic topology, geographic coordinate conversions, terrain, and spatial queries |
| `terrainfile.*`, `sensorfile.*`, `blockfile.*`, `waveabsfile.*` | Versioned serialization, integrity checks, and compatibility checks |
| `netcdfimporter.*` | Global NetCDF grid import and interpolation onto the icosphere |
| `icosphereitem.*` | Application state, public QML API, background tasks, and revision tracking |
| `icosphereitemrenderer_p.h` | Private render thread state and synchronization with `IcosphereItem` |
| `wavesimulationstrategy.*` | Numerical model interface, parameters, and GPU pass sequences |
| `rk2shallowwaterstrategy.*` | Pass ordering and shaders shared by the SSPRK2 solvers |
| `linearshallowwaterstrategy.*`, `nonlinearshallowwaterstrategy.*` | Model identifiers, parameters, and stage shaders for the built-in models |
| `wavesimulationregistry.*` | Strategy registration, validation, and lookup by numeric or string ID |
| `wavesimulationpreparation.*` | Compact mesh construction and time step calculation outside the render thread |
| `wavesimulationlifecycle.*` | Pause state, elapsed wall time, and a single pending action |
| `wavesimulationgpu.*` | QRhi resource ownership, pass execution, GPU readback, and display field preparation |
| `shaders/*` | Globe rendering, source contributions, numerical integration, Coriolis rotation, gauge sampling, and result packing |

## Application workflow

### Startup

1. Vulkan selection before Qt Quick window creation.
2. Initialization of `QGuiApplication`, the application icon, and `LanguageManager`.
3. Registration of `IcosphereItem` under the QML type name `IcosphereView`.
4. Loading of `qml/main.qml` and binding of its components to the public `IcosphereItem` API.
5. Settings lookup and a request for the selected mesh level.

### Map preparation

1. A new revision and a background mesh construction task.
2. Deterministic icosphere topology.
3. Terrain from a compatible `.dswterrain` file or procedural generation.
4. Geometry batches in a bounded transfer queue.
5. Compact water mesh, coastal ghost cells, edge metrics, and nominal time step.
6. Revision check on the completed result.
7. Data synchronization with the renderer through Qt Quick.
8. Vulkan buffer allocation and incremental geometry uploads on the render thread.

### Simulation setup

1. Model lookup in `WaveCalculationStrategyRegistry`.
2. Validation of the water cell for the test pulse or the source blocks for a scheduled run.
3. Background preparation of source cell lists tagged with mesh and block revisions.
4. Allocation of QRhi resources for the solver.
5. Initial field with a test pulse or zero displacement for a source block simulation.
6. Running state or a single pending action in `WaveSimulationLifecycle`.

### Time step

1. Time step adjustment to reach the next snapshot or end time.
2. Expansion of the active region by two rings of cells.
3. First Coriolis half-step, if enabled.
4. Contributions from active source blocks.
5. Two SSPRK2 stages for the selected model.
6. Second Coriolis half-step, if enabled.
7. Peak field update and display field packing when needed.
8. Asynchronous readback of tide gauge readings, statistics, and snapshots.

### Completion and result playback

1. Termination at the simulation time limit or on user request.
2. Asynchronous readback of the full-resolution peak field.
3. Assembly of the field, simulation time, tide gauge readings, and snapshots.
4. Storage in a `.dswend` file with a topology version and bathymetry fingerprint.
5. Format and compatibility checks when opening the file.
6. Read-only visualization with no option to resume the simulation.

## Adding a numerical model

### Strategy interface

1. Check whether the model fits the existing SSPRK2 pipeline with `Initialize`, `ApplySources`, `ApplyCoriolisHalfStep`, `StageOne`, `StageTwo`, and `PackDisplay`.
2. Derive from `Rk2ShallowWaterStrategy` if only the two numerical stages differ.
3. Implement `WaveCalculationStrategy` directly for custom parameters, a different shader set, or a different order of existing passes.
4. Extend `WaveComputePass` and the shared executor only if the existing passes cannot express the algorithm.

### Model identifiers and parameters

1. Append an explicit value to `WaveCalculationStrategyId` without changing any published numeric IDs.
2. Create separate `.h` and `.cpp` files for the strategy in `src/`.
3. Implement `id()`, a unique `stableId()`, a translatable `displayName()`, and `physicalParameters()`.
4. Keep `stableId()` unchanged once it appears in saved settings or file formats.
5. Declare support for the Coriolis force where applicable and supply finite, positive physical parameters.

### Shaders

1. Write GLSL compute shaders for the required stages.
2. Preserve binding indices and structure alignment, or update the corresponding C++ resource definitions to match.
3. Compile each shader with `qsb` from the Qt version used to build the application.

```powershell
qsb -o shaders/wave_my_model_stage1.comp.qsb shaders/wave_my_model_stage1.comp
```

4. Add the compiled `.qsb` files to `resources.qrc` and the GLSL sources to `OTHER_FILES` in `deep_sea_waves.pro`.

### Registration and verification

1. Add the strategy source files to `src/wave_models.pri`.
2. Register the strategy with a single entry in the `WaveCalculationStrategyRegistry` constructor.
3. Add the English translation of the model name to `translations/deep_sea_waves_en.ts`.
4. Verify the model identifiers, parameters, shaders, and pass sequences.
5. Confirm that switching models recreates only solver resources and leaves the terrain intact.
6. Run the model with a test pulse and with source blocks. Check Coriolis rotation, tide gauge readings, snapshots, and early termination.
7. Keep QML, `IcosphereItem`, and `WaveSimulationGpu` free of branches on model IDs.

## Required invariants

- Stable published numeric and string identifiers for models and file formats
- Full file validation before any change to application state
- GUI thread ownership of QML and QObject state
- Render thread ownership of QRhi resources
- Revision checks for background operations and GPU readback
- No blocking work on the GUI thread
- At most one outstanding `PendingAction`
- Translation of technical errors only at the UI boundary
- Domain logic independent of QML and the interface language
