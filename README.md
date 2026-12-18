# DEADBLOCK CO-OP — PS3 prototype

A first-person, local split-screen zombie-survival prototype for the PS3, built around the PSL1GHT C project structure you shared.

## The direction

- **Real 3D, not sprites:** the arena, rifle, survivors, and zombies are procedural 3D geometry rendered through Tiny3D/RSX.
- **Faceless block style:** chunky, low-poly shapes with face-shaded colors; zombie heads have no eyes or mouths.
- **Two-player local co-op:** two controllers, side-by-side split screen.
- **Wave survival:** zombies pursue players; each cleared wave adds more enemies and health, and later waves can spawn faster runners.
- **Shooter movement:** twin-stick look/move, sprint, jump, aim, automatic rifle, reload, and slide.
- **Co-op revive:** hold Triangle near your downed teammate.

The working name **DEADBLOCK COOP** is only a placeholder; it can be renamed later.

## Controls

| Action | DualShock 3 |
|---|---|
| Move | Left stick |
| Look / aim direction | Right stick |
| Sprint | Press L3 while moving |
| Aim down sights | Hold L2 |
| Fire rifle | Hold R2 |
| Reload | Square |
| Slide | Circle while moving |
| Jump | Cross |
| Revive teammate | Hold Triangle nearby |
| Start / retry | Start |

## Build

The project expects the same PS3DEV/PSL1GHT toolchain layout as your existing project. The Tiny3D core is included under `vendor/tiny3D/lib`; `make` builds that library and then the game.

```sh
export PS3DEV=/usr/local/ps3dev
export PSL1GHT=$PS3DEV
export PATH="$PATH:$PS3DEV/bin:$PS3DEV/ppu/bin:$PS3DEV/spu/bin"
make
make pkg
```

The GitHub Actions workflow is at `.github/workflows/build.yml`. It caches the PS3 SDK, attempts a source setup on a cold cache, then uploads `deadblock.pkg` as an Actions artifact. The first cold run may take a while.

## Current milestone / honest limits

This is a **first gameplay foundation**, not a finished Call of Duty-sized game. It includes the actual 3D split-screen renderer and core loop, but uses procedural geometry and a compact built-in HUD font rather than authored model/texture/audio assets. Performance, split-screen viewport behavior, controller feel, and package startup still need to be tested on RPCS3 or a PS3. This workspace does not have the PS3 cross-compiler, so I cannot truthfully claim a PS3 `.pkg` has been built or tested here.

The next polish pass should focus on validating the RSX split view, then adding more detailed zombie/rifle models, sound, damage feedback, pickups, and a richer map without losing frame rate.

## Third-party note

The included Tiny3D library comes from [wargio/tiny3D](https://github.com/wargio/tiny3D), commit `f4ff639`. Its upstream README describes the library's licensing and credits; see `vendor/tiny3D/README-upstream.md`.
