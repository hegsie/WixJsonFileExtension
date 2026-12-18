# WixJsonFileExtension v8.0 Wiki

**WixJsonFileExtension** brings declarative JSON configuration file editing to [WiX Toolset](https://wixtoolset.org/) MSI installers — like `util:XmlFile`, built for JSON and modern `.NET` `appsettings.json` files.

[![NuGet](https://img.shields.io/nuget/v/WixJsonFileExtension.svg)](https://www.nuget.org/packages/WixJsonFileExtension/)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](https://opensource.org/licenses/MIT)

## What's New in v8.0

- **RFC 7396 Deep Merge**: New `mergeJson` and `mergeFile` actions for deep-merging JSON objects and environment overlay files without clobbering sibling keys.
- **Upgrade Preservation**: `<Json:PreserveSettings>` composite element snapshots an existing JSON subtree before `InstallFiles` and merges it back over the newly installed file.
- **JSONC & File Creation**: `AllowComments="yes"` parses `//`, `/* */` comments and trailing commas; `CreateFile="yes"` initializes missing files with `{}` or `[]` (with delete-on-rollback); `CreateIfMissing="yes"` creates intermediate objects on deterministic `setValue` paths.
- **Row-Level Conditions & Guards**: `Condition="..."` evaluates MSI conditions per row without extra components; `OnlyIfNotExists="yes"` sets defaults without overwriting user values.
- **Expanded `<Json:JsonTransaction>` Inheritance**: Inherit `File`, `SchemaFile`, `CreateBackup`, `BackupSuffix`, `RestoreOnUninstall`, `On`, `Sensitive`, `OnlyIfExists`, `OnlyIfNotExists`, `AllowComments`, `CreateFile`, `CreateIfMissing`, and `Condition` across nested `JsonFile` and composite elements.
- **Security & Secret Protection**: `Sensitive="yes"` masks values and file-level snapshots (`******`) in MSI and transform logs, pairs with `HideTarget="yes"` on deferred/rollback custom actions, auto-marks generated `PreserveSettings` properties as `Hidden="yes"`, and warns at bind time (`WIX7008`) if referenced properties are not hidden.
- **Performance & Reliability**: Consecutive operations on the same file are batched into a single parse, single unique-schema validation pass, and single atomic write with key-order, formatting, BOM/encoding, long-path (`\\?\`), and transient lock-retry preservation.
- **Standalone CLI (`jsoncli.exe`)**: Preview or apply `.wxs` files (`--wxs`, `--apply`, `--prop`) or individual actions outside an MSI.

## Compatibility Matrix

| WiX Toolset | Package Folder | Status | MSI Platforms |
|---|---|---|---|
| **WiX 7.x** | `wixext7/` | Supported | x64, x86, ARM64 |
| **WiX 6.x** | `wixext6/` | Supported | x64, x86, ARM64 |
| **WiX 5.x** | `wixext5/` | Supported | x64, x86, ARM64 |
| **WiX 4.x** | `wixext4/` | Supported | x64, x86, ARM64 |
| WiX 3.x | — | Not supported | See [Migration and Compatibility](Migration-and-Compatibility) |

## Quick Start

Install the NuGet package in your `.wixproj`:

```xml
<PackageReference Include="WixJsonFileExtension" Version="8.0.0" />
```

Add the `Json` namespace and edit `appsettings.json` inside a `<Component>`:

```xml
<Wix xmlns="http://wixtoolset.org/schemas/v4/wxs"
     xmlns:Json="http://schemas.hegsie.com/wix/JsonExtension">
  <Fragment>
    <Component Id="AppConfig" Directory="INSTALLFOLDER">
      <File Id="AppSettings" Source="appsettings.json" />

      <Json:JsonTransaction Id="ConfigureApp" File="[#AppSettings]" CreateBackup="yes">
        <Json:ConnectionString Id="DbConn" Name="DefaultConnection" Value="[DB_CONN]" Sensitive="yes" />
        <Json:LoggingLevel Id="DefaultLog" Category="Default" Level="Information" />
        <Json:AppSettings Id="EnvName" Key="ApplicationSettings.Environment" Value="[ENVIRONMENT]" />
      </Json:JsonTransaction>
    </Component>
  </Fragment>
</Wix>
```

## Documentation Directory

### Core Guides
| Page | Description |
|---|---|
| [Getting Started](Getting-Started) | NuGet installation, WiX 4/5/6/7 setup, first edit, bracket escaping, and MSI log verification |
| [Actions Reference](Actions-Reference) | Complete reference for all 11 `<Json:JsonFile>` actions, attributes, `ValueType`, `Culture`, and modifiers |
| [Composite Elements and Transactions](Composite-Elements-and-Transactions) | `AppSettings`, `ConnectionString`, `LoggingLevel`, `PreserveSettings`, and `JsonTransaction` inheritance rules |
| [Real-World Use Cases and Cookbook](Real-World-Use-Cases-and-Cookbook) | Copy-pasteable recipes for ASP.NET Core, upgrades, overlays, JSONC, arrays, secrets, and uninstall cleanup |

### Advanced Topics
| Page | Description |
|---|---|
| [Schema Validation](Schema-Validation) | JSON Schema Draft 4/6/7/2019-09/2020-12 validation, batched validation, rollback, and sensitive masking |
| [Backup, Restore, and Rollback](Backup-Restore-and-Rollback) | Atomic file writes, per-file batching, MSI transactional rollback, `CreateBackup`, and `RestoreOnUninstall` |
| [Security and Secrets](Security-and-Secrets) | `Sensitive="yes"`, `Hidden="yes"`, file-level snapshot masking, bind-time `WIX7008`, and log redaction |

### Tooling, Operations & Migration
| Page | Description |
|---|---|
| [CLI Tool (jsoncli)](CLI-Tool-jsoncli) | Testing actions and `.wxs` files locally or in CI/CD with `jsoncli.exe` |
| [Diagnostics, Dry Run, and Troubleshooting](Diagnostics-DryRun-and-Troubleshooting) | `JSONEXT_DRYRUN`, `JSONEXT_LOGLEVEL`, `JSONEXT_TRANSFORMLOG`, error codes `25530`–`25534`, warnings `7000`–`7009` |
| [Migration and Compatibility](Migration-and-Compatibility) | WiX 4/5/6/7 & platform matrix, upgrading from v7.x to v8.0, and IDE XSD IntelliSense setup |
| [Architecture and Building from Source](Architecture-and-Building-from-Source) | Repository layout, `WixJsonFile` MSI table schema & bitflags, native/managed build steps, testing, and release packaging |
