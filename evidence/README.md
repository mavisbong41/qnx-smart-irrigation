# Evidence

Real QNX run output only. Layout per run (see `docs/spec/04_INTEGRATION_AND_TESTING.md`):

```
evidence/<run-id>/
  manifest.json  config.conf  events-edge.csv  events-broker.csv  events-telemetry.csv
  jobs.csv  summary.json  target-info.txt  trace.kev  profiler-notes.md
```

Raw run directories are git-ignored during development (they can be large). Curated
summaries go in `evidence/summary/`. All real traces and results must be included in the
final submission ZIP. Never put generated, edited or simulated data here as if it were a
QNX result. Never put keys or secrets here.
