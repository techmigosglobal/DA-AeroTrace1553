# AeroTrace 1553 0.7.5 bench candidate

Version 0.7.5 is the local release build based on the GitHub `main` commit
`95dfdbca9fad31e6bbc582bf1556a0fe19414b77` (v0.7.4 UI refinements, CSV viewer
ATD/generic support, and header cleanup), with the application and installer
version resources advanced to 0.7.5.

The release helper runs the native desktop regression suite, the bounded
four-stream/chart capture fixture, provider and x86-helper contract fixtures,
packaged workflow checks at 100% and 150% scaling, and the offline Inno Setup
build. The generated receipt is the source of truth for the checks that pass on
the build machine.

Physical DDC capture, physical engineering conversion, clean installation or
upgrade behavior, and hardware timing qualification remain separate acceptance
gates unless fresh evidence is recorded in the receipt.

## Local build evidence — 26 November 2026

The review payload staged 1,997 files / 338,356,832 bytes and contains no
generative or embedding model assets. Native CTest built the 0.7.5 executable;
37 of 39 checks passed. The two failures are legacy UI assertions in
`gui_operator_workflow` and `gui_stable_subsystem_workspace` that still expect
pre-0.7.4 sidebar/icon/stepper behavior.

The deterministic four-stream fixture retained 3,776,538 records with exact
stream and CSV reconciliation, but reported `FAIL` because the maximum GUI
heartbeat gap was 339 ms against the 250 ms gate. All three software provider
pack checks, the x86 helper contract/integration checks, and the packaged
document-worker 19-test suite passed. The complete-bundle gate remains blocked
by missing physical/redistribution qualification receipts. Physical DDC and
clean install/upgrade acceptance remain NOT RUN.

The installer and complete receipt are in `dist/installers`.
