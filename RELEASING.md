# Releasing

One GitHub release per version, carrying one **merged** package per module: each `.lgx` holds the
`linux-amd64`, `linux-arm64` and `darwin-arm64` variants, and Basecamp picks the one it runs on.

1. Bump `version` in `core/metadata.json` and/or `ui/metadata.json` (the installed version is read
   from the plugin's embedded metadata, not the `.lgx` name). If the view calls a new core method,
   bump both and repin `ui/flake.nix`'s `drand_core` input to the core commit that adds it.
2. Commit, push, and run CI: `gh workflow run build.yml` (or push a tag `v<version>`).
   Every runner must build from the same `flake.lock`s, or `lgx merge` refuses (contracts differ).
3. Download the three artifacts and merge each module, with the x86_64 build as the base:

   ```sh
   gh run download <run-id> -D dist
   nix build github:logos-co/logos-package -o ~/lgxtool     # the lgx tool
   for m in drand_core drand; do
     LGX=~/lgxtool/bin/lgx lgx-merge-platforms.sh -o release/$m-<version>.lgx \
       dist/lgx-ubuntu-24.04/$m.lgx dist/lgx-ubuntu-24.04-arm/$m.lgx dist/lgx-macos-15/$m.lgx
   done
   ```

   (`lgx-merge-platforms.sh` is in the `logos-multiplatform-modules` skill: it aligns
   `manifestVersion` and fails unless the base variant comes out byte-identical.)
4. `gh release create v<version> release/*.lgx` with notes saying which platforms were actually
   run (CI-built but untested ones say so).
5. Basecamp package repos (LAN, apps.vpavlin.xyz) are published by the publisher agent, not by hand.
