# AeroTrace 1553 0.7.6 Lite

This Windows x64 review build includes the native capture and analysis workspace, simulator, manual ICD mapping, the DDC 3.6.15, 4.9.5 and 4.10.2 provider packs, and the 3.6.15 x86 helper. It leaves shared drivers, Card Manager, and existing operator data in place.

The embedded document runtime, PDF import, OCR and PDF Assistant are outside this release. Previously published native mapping profiles are still supported. The installer includes the HTML operator guide. The five-second minimum startup splash uses native drawing, actual startup stages and reduced-motion support.

The installer SHA-256 sidecar identifies the build. Its receipt records software and package verification and the status of install and physical acceptance. Provider pack checks use software fixtures. Physical hardware and driver readiness still require bench evidence.

## Software verification

The final installer is 16,170,784 bytes (15.42 MiB), SHA-256
4069EB86C7733C3A66497636AB0947C71F5049529DADBA7BD720058AAB83F52E.
The same staging produced 19,740,989 bytes with LZMA2 fast compression.
LZMA2 max met the 16,410,921-byte reference from 0.7.4.

The compiled installer was extracted for verification. Its 80 installed files
match the staging files and the bench notice. The 23 provider and helper
files match 0.7.5 byte for byte. No embedded Python, PDF files, OCR runtime,
document worker, or model files are present. Build-time tooling still uses
the host Python for the existing DDC pack and dependency audits.

The native suite passed 36/36 and packaged startup, manual mapping, RT monitor,
and recording workflow checks passed at 100% and 150% scale. The animated
splash handed off at 5,153 and 5,168 ms in those packaged tests. All three native
provider packs staged via Windows PowerShell without Python on PATH. Duplicate
packs and changed runtime fingerprints were rejected.

The first 75-second capture fixture reconciled 3,778,899 simulated records and
paired CSV contents. Its maximum GUI heartbeat gap was 375 ms against the
250 ms gate. Clean installation, upgrade, visual installer interaction, and
physical DDC acceptance are still unverified. This is a bench review build.

See the installer receipt and out/test-results/076-20261126-220547 for the
extracted-payload audit, compression comparison, and test details.

An isolated repeat using the packaged executable reconciled 3,778,121
simulated records and both CSVs. Its 264 ms maximum GUI heartbeat gap still
exceeded the 250 ms gate. See the packaged capture retry in the receipt.
