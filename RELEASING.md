# Releasing

One GitHub release per version, carrying one **merged** package per module: each `.lgx` holds the
`linux-amd64`, `linux-arm64` and `darwin-arm64` variants, and Basecamp picks the one it runs on.

1. Bump `version` in `core/metadata.json` and/or `ui/metadata.json` (the installed version is read
   from the plugin's embedded metadata, not the `.lgx` name). If the view calls a new core method,
   bump both and repin `ui/flake.nix`'s `drand_core` input to the core commit that adds it.
2. Commit, push, and run CI: `gh workflow run build.yml` (or push a tag `v<version>`).
   Every runner must build from the same `flake.lock`s, or `lgx merge` refuses (contracts differ).
3. The `package` job merges the three builds (`scripts/lgx-merge-platforms.sh`, x86_64 as the base). Pushing the
   tag `v<core version>` also puts the merged packages and `SHA256SUMS` on a GitHub **pre-release**. A run by
   hand leaves them in the artifact `merged`. A released version is never rebuilt: bump it.
4. Test them in Basecamp, then edit the pre-release's notes to say which platforms were actually run.
5. Basecamp package repos (LAN, apps.vpavlin.xyz) are published by the publisher agent, not by hand.
   Send it the pre-release files with their sha256; it signs them, puts them on the LAN repo, and asks
   Václav for an approval code before anything public.
