# Security policy

## Supported versions

Only the newest preview on the `develop` branch gets fixes.

## Reporting a vulnerability

Please do not put details of a security problem in a public issue.

* If the repository's **Security** tab offers *Report a vulnerability*, use it (GitHub
  private vulnerability reporting).
* Otherwise open an issue that only says that you have a security report and asks for a
  private way to send it, without any details.

Include the version, the steps to reproduce, and what an attacker could do.

Relevant areas include: BISR.exe's handling of ROM files and settings, the download and
SHA-256 checking of build tools (`scripts/fetch_windows_tools.py`,
`scripts/windows_tools.json`), BISR.exe's download of the compiler (`fetch_devkit` in
`src/launcher/win32_main.cpp`: fixed URL, SHA-256 checked before the file is run), the
packaging script, and save-file handling in the runtime.

BISR is a hobby project; there is no guaranteed response time.

Do not include ROMs, BIOS dumps or save files in a report.
