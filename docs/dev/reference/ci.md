# CI

CI is GitHub Actions (`.github/workflows/`). No check needs the game: every one is game-free.

**Run the checks yourself:** `mise run test` runs every game-free check (`tests/run_all.py`, which takes its arguments),
`mise run lint` runs pre-commit. Tests that check a part ReLink does not take over as it is (its own DLSS, its own mesh
fallback, another forge's pipeline) are listed with the reason in `tests/relink_divergence.py`, and `run_all.py`
reports them as skipped.

## Windows

[`windows.yml`](../../../.github/workflows/windows.yml) runs on every push to `main`, on every pull request, on a
pushed `v*` tag, by hand, and when another workflow calls it with a tag. It builds what a Windows player downloads,
without game data:

| Job | What it does |
|---|---|
| ReLink package and setup (`package`, `windows-2022`) | `ReLink-Setup.exe` (`launcher/setup/setup.c`, built with llvm-mingw) and the ReLink package (the launcher from `dotnet publish`, and the sources and tools the game is built with on the player's PC), split into the parts the setup downloads by `scripts/make_setup_parts.py`. The Python and CPM parts and the play profile are the latest release's (`scripts/release_parts.py`), or the seed's (`scripts/make_seed.py`) |
| Vulkan back end (`vulkan`, `windows-2022`) | compiles the Vulkan back end with the same llvm-mingw. Players build it on their PC; this only checks that it builds |
| Release files (`release`, `ubuntu-24.04`) | only for a version tag: the new parts go to the `builder-parts` release, and the setup, its list (`relink-setup.txt`) and the whole package as one zip for RecompLauncher (`recomplauncher.json`) go to the tag's release, with their build provenance (`gh attestation verify <file> -R <this repository>`) |

Every run leaves a workflow artifact. A pull request's newer push cancels its older run.

## Not set up for ReLink

The builder and the checks taken into this tree were written for a CI that ReLink does not run (06/12/2026):

- **`.forgejo/workflows/tools-check.yml`** (the build tools' archives, each made twice from its pins and compared) is
  a Forgejo workflow; GitHub does not run it.
- **The checks' workflow** (`ci.yml` and its `changes`, `rust`, `host-windows`, `renderer`, `lint`, `tests` and website
  jobs, `scripts/ci_changes.py`), **its CI images and runners**, **the website's preview and deploy** and **the signed
  `relink-builder` releases** ([releases](releases.md)) have no workflow here.
- **`tools.lock`'s archives** are named on the GitHub release `build-tools` and the builder's release lookup
  (`release::forge`) asks GitHub's API; the archives are not uploaded there yet, and no workflow publishes
  `relink-builder` releases.

## Before you push

Run `mise run lint` and `mise run test` and say so in the pull request. CI's runs and logs are in the repository's
*Actions* tab.
