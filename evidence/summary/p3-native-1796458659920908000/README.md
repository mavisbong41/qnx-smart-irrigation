# Initial extended P3 native regression

Actual QNX 8.0/qnxuser execution: 10 PASS, 0 FAIL, 0 BLOCKED. The new case records
15 extended security/state checks, including wrong key, version/flags/length,
oversize/future time/role/invalid values and unchanged authenticated snapshot.
Three event-lifetime cycles verify no stale/duplicate/post-close deliveries.
Original T10/T13/T14/T15 cases also pass.

This initial collector did not yet list the new security implementation file in
its source-hash list. The collector was amended and the same suite rerun in
`p3-native-1796459770042326700`, which includes that file's hash. Original outputs
remain unchanged; neither run is full team integration/safety acceptance.
