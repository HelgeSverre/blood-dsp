## Blood DSP 0.2.0

### Install the plugins

Choose one package for your machine. No compiler or SDK is required for these downloads.

| System | Installer | Manual install |
| --- | --- | --- |
| Windows x64 | Run the setup EXE | Extract the plugins ZIP |
| Linux x86-64 | Install the amd64 DEB | Extract the x86_64 plugins tarball |
| Linux ARM64 | Install the arm64 DEB | Extract the arm64 plugins tarball |
| macOS on Apple silicon | Run the PKG | Open the DMG |

All builds include 15 reference plugins in CLAP, VST3 and LV2, with 14 standalone apps. Gain is headless. macOS also includes Audio Units v2. The Linux packages target Ubuntu 24.04. macOS bundles use ad hoc signatures and the installer is unnotarized. Windows setup is unsigned. Your OS may warn when opening downloads.

### Develop plugins

The separate `blood-dsp-sdk-*` archives contain the native CLI and SDK. Install [Blood 0.0.28](https://github.com/anomalyco/blood/releases/tag/v0.0.28) and the [platform tools](https://github.com/HelgeSverre/blood-dsp/blob/v0.2.0/docs/plugin-authoring-guide.md) first.

**macOS and Linux**

```sh
curl -fsSL https://raw.githubusercontent.com/HelgeSverre/blood-dsp/v0.2.0/scripts/install.sh | sh -s -- --version v0.2.0
blood-dsp doctor
```

**Windows PowerShell**

```powershell
$installer = irm https://raw.githubusercontent.com/HelgeSverre/blood-dsp/v0.2.0/scripts/install.ps1
& ([scriptblock]::Create($installer)) -Version v0.2.0
blood-dsp doctor
```

### Changes and verification

- New projects pin their SDK dependencies to v0.2.0. Native installer support starts with this version.
- VST3 combines independent automation queues in sample order. AUv2 preserves scheduled immediate parameter offsets.
- Each platform ships an audio comparison report for native, WASM and packaged plugins. See the [test coverage and tolerances](https://github.com/HelgeSverre/blood-dsp/blob/v0.2.0/docs/framework-development.md#release-gates).
- The release includes the new reference effects, state tracking, UI and hardware MIDI work described in the [changelog](https://github.com/HelgeSverre/blood-dsp/blob/v0.2.0/CHANGELOG.md).

Use `SHA256SUMS.txt` to check downloads. The SDK installers check their archive automatically.
