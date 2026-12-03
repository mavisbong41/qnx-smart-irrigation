# Team Git workflow

1. Clone, then work only on your branch: `feature/p1-sensor`, `feature/p2-control`,
   `feature/p3-ipc-security`. Keep it up to date with `git pull --rebase origin main`.
2. Commit small, real increments with your own Git identity. Use Conventional Commits:
   `feat(sensor): ...`, `fix(control): ...`, `test(broker): ...`, `docs(p2): ...`,
   `build: ...`, `chore: ...`.
3. Open a PR to `main`; at least one other member reviews; then merge.
4. Do not edit another owner's directory without their review. Public headers
   (`include/irrigation/`) and `config/experiment.conf` need all three owners.
5. Never commit keys, API tokens, VM images, binaries or raw multi-MB captures.
6. Replace your own placeholder file (`*_placeholder.c` or the placeholder `*_main.c`)
   when your real module lands; do not leave both.
7. Test results: update `docs/TEST_MATRIX.md` only with actual observed outcomes and
   evidence paths.
