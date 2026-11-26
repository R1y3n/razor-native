# Security policy

This is a personal compatibility project for a single-player game port. There is
no network service and no hosted infrastructure.

Please do **not** report security issues through public issues if they involve
your own machine being compromised. Instead, remove the binary, stop the
process, and contact the maintainer privately.

When reporting an issue, include:

- the exact command used to run the binary
- the distro, kernel, SDL2 version and GPU driver
- the relevant `RAZOR_SHIM_*` logs, with personal paths redacted
- whether DRI3 was enabled (it must remain enabled)

The game assets are not part of this repository. Do not attach them to reports.
