## Blood DSP {{version}}

### Install the suite

Choose the plugins and formats you want in the PKG, Windows setup or Linux menu. The default installs every plugin format and leaves **standalone apps unchecked**. No SDK or compiler is needed.

System | Selectable suite | Other downloads
--- | --- | ---
{{suites}}

- **macOS** includes Audio Units, CLAP, VST3 and LV2. The PKG and DMG in tagged releases are signed and notarized. Use the DMG for manual copying.
- **Windows** includes CLAP, VST3 and LV2. Use the ZIP for manual copying.
- **Linux** targets Ubuntu 24.04. Extract the suite tarball and run `./install.sh` as your user. The DEB installs all plugins system-wide without standalone apps.

The Windows setup EXE and plugins are unsigned. Windows may show a SmartScreen warning when you open the installer.

### Download one plugin

Extract the archive and copy the formats you want to your host's plugin folders. Standalone apps are included for manual use where available. Gain has no app. Pathogen FX and ARP share one bundle.

Plugin | macOS Apple silicon | Windows x64 | Linux x86-64 | Linux ARM64
--- | --- | --- | --- | ---
{{plugins}}

### Develop plugins

The separate `blood-dsp-sdk-*` archives contain the native CLI and SDK. Install [Blood 0.0.28](https://github.com/anomalyco/blood/releases/tag/v0.0.28) and the [platform tools](https://github.com/HelgeSverre/blood-dsp/blob/v{{version}}/docs/plugin-authoring-guide.md) first.

**macOS and Linux**

```sh
curl -fsSL https://raw.githubusercontent.com/HelgeSverre/blood-dsp/v{{version}}/scripts/install.sh | sh -s -- --version v{{version}}
blood-dsp doctor
```

**Windows PowerShell**

```powershell
$installer = irm https://raw.githubusercontent.com/HelgeSverre/blood-dsp/v{{version}}/scripts/install.ps1
& ([scriptblock]::Create($installer)) -Version v{{version}}
blood-dsp doctor
```

### Changes and verification

- Each platform ships an audio comparison report for native, WASM and packaged plugins. See the [test coverage and tolerances](https://github.com/HelgeSverre/blood-dsp/blob/v{{version}}/docs/framework-development.md#release-gates).
- The release includes the changes listed in the [changelog](https://github.com/HelgeSverre/blood-dsp/blob/v{{version}}/CHANGELOG.md).

Use `SHA256SUMS.txt` to check downloads. The SDK installers check their archive automatically.
