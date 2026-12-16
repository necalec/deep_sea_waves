# Deep Sea Waves

Deep Sea Waves is a desktop application for simulating long ocean waves on a spherical Earth. It combines global bathymetry, an icosahedral mesh, a GPU-based finite-volume solver, and an interactive 3D globe.

## Features

- Mesh refinement levels 8–11
- Procedural terrain and global bathymetry imported from NetCDF
- Linear shallow-water equations and the nonlinear Saint-Venant model
- Optional Coriolis force
- A test pulse or up to 32 vertically moving source blocks
- Tide gauges with wave height time series
- Simulation time limits and periodic field snapshots
- Maps of current surface displacement and peak absolute displacement
- File storage for terrain, tide gauges, source blocks, and results
- English and Russian interfaces

## Physical and mathematical model

### Domain and notation

The computational domain is a sphere of radius

$$
R = 6\,371\,000\ \text{m}.
$$

| Symbol | Definition | Unit |
|---|---|---|
| $H(\boldsymbol{x})$ | Water depth at rest | m |
| $\eta(\boldsymbol{x},t)$ | Free-surface displacement from the resting level | m |
| $h=H+\eta$ | Total water depth | m |
| $\boldsymbol{u}$ | Depth-averaged tangential velocity | m/s |
| $\boldsymbol{q}$ | Discharge per unit width, $H\boldsymbol{u}$ in the linear model and $h\boldsymbol{u}$ in the nonlinear model | m²/s |
| $\nabla_s$ | Surface gradient on the sphere | — |

Bathymetry determines which cells are land and which are water before the simulation starts. The discharge vector $\boldsymbol{q}$ lies in the tangent plane of the sphere.

### Shallow-water equations

Both models share the same mass conservation equation

$$
\frac{\partial\eta}{\partial t}
+\nabla_s\cdot\boldsymbol{q}=S,
$$

where $S$ represents the contribution from wave sources.

The linear momentum equation is

$$
\frac{\partial\boldsymbol{q}}{\partial t}
+gH\nabla_s\eta
+f\,\boldsymbol{k}\times\boldsymbol{q}=0.
$$

The nonlinear Saint-Venant momentum equation is

$$
\frac{\partial\boldsymbol{q}}{\partial t}
+\nabla_s\cdot\left(\boldsymbol{q}\otimes\boldsymbol{u}\right)
+gh\nabla_s\eta
+f\,\boldsymbol{k}\times\boldsymbol{q}=0.
$$

Here $g=9.80665\ \text{m}/\text{s}^2$ and $\boldsymbol{k}$ is the outward unit normal to the sphere. The linear approximation applies when $|\eta|\ll H$. The nonlinear model accounts for changes in total depth and the advection of momentum.

The nonlinear model imposes a minimum water depth of

$$
h\geq h_{\min}=0.05\ \text{m}.
$$

### Coriolis force

At latitude $\varphi$, the Coriolis parameter is

$$
f=2\Omega\sin\varphi,
\qquad
\Omega=7.2921159\cdot10^{-5}\ \text{s}^{-1}.
$$

Two half-step rotations of the discharge vector bracket each shallow-water step. Coriolis rotation alone preserves the magnitude of the discharge vector.

### Initial and boundary conditions

The test pulse is a cosine bell of height $A=1\ \text{m}$ and angular radius $r=0.04$ rad.

$$
\eta(\theta,0)=
\begin{cases}
\dfrac{A}{2}\left(1+\cos\dfrac{\pi\theta}{r}\right), & \theta<r,\\[6pt]
0, & \theta\geq r,
\end{cases}
\qquad
\boldsymbol{q}(\theta,0)=0,
$$

Here $\theta$ is the angular distance from the center of the selected water cell.

Each source block is a spherical quadrilateral with a schedule of nonoverlapping intervals of vertical motion. The total uplift or subsidence $\Delta b$ is uniform over each interval. For a time step $[t_n,t_{n+1}]$ and a motion interval $[t_a,t_b]$, the change in surface displacement is

$$
\Delta\eta=
\Delta b\,
\frac{\max\left(0,\min(t_{n+1},t_b)-\max(t_n,t_a)\right)}{t_b-t_a},
\qquad t_b>t_a.
$$

An instantaneous displacement ($t_a=t_b$) takes effect once, during the step that contains the event. Block motion produces an equivalent free-surface disturbance while the bathymetry stays fixed.

The shoreline has a reflecting boundary condition

$$
\boldsymbol{q}\cdot\boldsymbol{n}=0,
$$

where $\boldsymbol{n}$ is the outward normal to the shoreline edge in the local tangent plane.

### Spatial discretization

Each spherical triangle stores the cell average $U_i=(\eta_i,\boldsymbol{q}_i)$ at its center. The finite-volume approximation to the negative surface divergence is

$$
\mathcal{L}_i(U)
=-\frac{1}{A_i}
\sum_{e\subset\partial i}\ell_eF_e^*,
$$

where $A_i$ is the area of the spherical triangle, $\ell_e$ is the edge length, and $F_e^*$ is the numerical flux. Parallel transport maps vectors from neighboring cells into the current cell’s tangent plane.

The Rusanov flux is

$$
F^*(U_L,U_R)
=\frac{F(U_L)+F(U_R)}{2}
-\frac{a}{2}(U_R-U_L).
$$

For the linear model, the signal speed is

$$
a=\sqrt{g\max(H_L,H_R)}.
$$

For the nonlinear model, the signal speed is

$$
a=\max\left(
|\boldsymbol{u}_L\cdot\boldsymbol{n}|+\sqrt{gh_L},
|\boldsymbol{u}_R\cdot\boldsymbol{n}|+\sqrt{gh_R}
\right).
$$

The pressure gradient depends on the free-surface difference $\eta_R-\eta_L$. This formulation exactly preserves a state of rest with $\eta=\mathrm{const}$ over variable bathymetry.

### Time integration

The solver uses the two-stage SSPRK2 scheme.

$$
U^{(1)}=U^n+\Delta t\,\mathcal{L}(U^n),
$$

$$
U^{n+1}=\frac{1}{2}
\left(U^n+U^{(1)}+\Delta t\,\mathcal{L}(U^{(1)})\right).
$$

The CFL condition sets the nominal time step.

$$
\lambda_i=
\sum_{e\subset\partial i}
\frac{\ell_e}{A_i}\sqrt{g\max(H_i,H_j)},
\qquad
\Delta t=
\operatorname{clamp}\left(
\frac{C_{\mathrm{CFL}}}{\max_i\lambda_i},
0.01,
1.00
\right)\ \text{s}.
$$

The linear model uses $C_{\mathrm{CFL}}=0.35$ and the nonlinear model uses $C_{\mathrm{CFL}}=0.25$. The nonlinear solver keeps the nominal step fixed as flow velocity changes. The lower CFL coefficient and the one-second cap provide a margin of stability. A shorter step can align the simulation with a snapshot time or the end of the run.

### Assumptions and limitations

- Fixed spherical geometry with no ellipsoidal correction or seabed deformation
- Hydrostatic pressure and depth-averaged velocity
- No dispersion, stratification, wind forcing, atmospheric pressure forcing, or bottom friction
- Fixed set of water cells with no wetting or drying
- Unsigned peak displacement $\max_t|\eta|$, with no distinction between crests and troughs

## File formats

| Format | Contents |
|---|---|
| `.nc`, `.nc4` | Global NetCDF bathymetry with a two-dimensional elevation layer indexed by `latitude, longitude` and full planetary coverage |
| `.dswterrain` | Preprocessed integer elevations in meters, mesh level, topology version, and data source description |
| `.dswsensors` | Tide gauge names and geographic coordinates |
| `.dswblocks` | Coordinates of the four corners of each source block and its vertical motion schedule |
| `.dswend` | Peak absolute displacement $\max_t\lvert\eta\rvert$, simulation time, tide gauge readings, sparse snapshots, and a mesh and bathymetry identifier |

Supported NetCDF attributes include `_FillValue`, `missing_value`, `scale_factor`, and `add_offset`. A `.dswterrain` file supports its original mesh level and coarser levels. Opening a `.dswend` file requires compatible mesh geometry and bathymetry. Saved results are read-only.

## System requirements

Mesh level has the largest effect on memory use. Other factors include ocean coverage, NetCDF file size, snapshot count, and the number of results held in memory at once. The figures below are planning estimates for the current monolithic solver. Actual memory use may be higher.

| Level | Cells | RAM | VRAM | Minimum supported Vulkan 2D texture dimension |
|---:|---:|---:|---:|---:|
| 8 | 1,310,720 | 8 GB or more | 2 GB or more | 2,048 |
| 9 | 5,242,880 | 8 GB or more | 4 GB or more | 4,096 |
| 10 | 20,971,520 | 16 GB or more | 8 GB or more | 8,192 |
| 11 | 83,886,080 | 32 GB or more | 12 GB or more | 16,384 |

Level 11 is experimental. The recommended configuration is 64 GB of RAM and 16 GB of VRAM. If memory runs out, the application falls back to level 10 with procedural terrain.

Additional requirements

- 64-bit Windows 10 or Windows 11
- A modern quad-core CPU, preferably eight cores with high single-thread performance for levels 10–11
- An up-to-date Vulkan driver with support for compute shaders and `R32F` storage images
- Display resolution of at least 960 × 650
- An SSD with at least 10 GB of free space in addition to storage for input maps and results

## Building from source

### Development environment

- Qt 6.8.x with the 64-bit MinGW kit
- `qmake`, `mingw32-make`, and `windeployqt` from the same Qt kit on `PATH`
- vcpkg with the `x64-mingw-dynamic` triplet
- The same Qt patch version at build time and runtime due to the `gui-private` dependency

### Dependencies

From the repository root, install the dependencies with vcpkg.

```powershell
vcpkg install --triplet x64-mingw-dynamic
```

The expected installation directory is `vcpkg_installed/x64-mingw-dynamic`. The [vcpkg manifest](vcpkg.json) specifies NetCDF-C, HDF5, and zlib support.

### Release build

```powershell
New-Item -ItemType Directory -Force build/release
Push-Location build/release
qmake ../.. CONFIG+=release
mingw32-make -j4
Pop-Location
```

### Running the application

```powershell
.\build\release\release\deep_sea_waves.exe
```

### Portable deployment

```powershell
Push-Location build/release
windeployqt --release --qmldir ../.. release/deep_sea_waves.exe
Pop-Location
```

When the local `vcpkg_installed` directory contains the NetCDF runtime, the build copies the NetCDF and HDF5 DLLs after linking. The standard build uses the precompiled `.qsb` files in `shaders/`.

## Architecture

[ARCHITECTURE.md](ARCHITECTURE.md) covers the technology stack, threading model, module boundaries, and how to add a numerical model.

## Author

**Nikita Zhukov** · [necalec@gmail.com](mailto:necalec@gmail.com)

## License

Deep Sea Waves is licensed under the [MIT License](LICENSE). Third-party dependencies retain their respective licenses.
