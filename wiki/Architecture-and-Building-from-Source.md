# Architecture and Building from Source

This page documents the repository layout, the `WixJsonFile` MSI table schema and bitflag layout, how the multi-version WiX NuGet package is built, and how to run the C++, C#, and end-to-end MSI test suites locally.

---

## Repository Layout

| Path | Language / Target | Responsibility |
|---|---|---|
| `src/ca/` | C++20 (`jsonca.dll`, x86 / x64 / ARM64) | Native Windows Installer custom actions (`SchedJsonFile`, `SchedJsonFileUninstall`, `ExecJsonFile`, `ExecJsonFileRollback`, `ReadValueJsonFile`) and JSON transform engine powered by `jsoncons`. |
| `src/cli/` | C++20 (`jsoncli.exe`, x64) | Standalone CLI harness compiling the same transform sources for local/CI preview and `.wxs` simulation (`--wxs`, `--apply`, `--prop`). |
| `src/wixlib/` | WiX (`Hegsie.Wix.JsonExtension.Data.json.wixlib`) | Embeds signed x86, x64, and ARM64 `jsonca.dll` binaries, custom action scheduling (`Library.wxs`), and localized MSI error strings (`en-us.wxl` with `ExtensionDefaultCulture="yes"`). |
| `src/wixext/` | C# (`netstandard2.0`, WiX 6) | Canonical compiler (`JsonCompiler.cs`), binder (`JsonWindowsInstallerBackendBinderExtension.cs`), table definitions (`Table/JsonFileTableDefinitions.cs`), XSD (`json.xsd`), and NuGet pack project (`WixJsonFileExtension.csproj`). |
| `src/wixext4/`, `src/wixext5/`, `src/wixext7/` | C# (`netstandard2.0`) | Thin project wrappers compiling the exact same `src/wixext/*.cs` sources against `WixToolset.Extensibility` 4.x, 5.x, and 7.x; packed into `wixext4/`, `wixext5/`, `wixext6/`, and `wixext7/` inside the single `.nupkg`. |
| `test/jsonca.tests/` | C++20 (`jsonca.tests.exe`) | Native unit tests exercising `UpdateJsonFile`, JSONPath/JSON Pointer, RFC 7396 merge, JSONC, encoding/BOM, long paths, schema validation, batching, and masking. |
| `test/WixJsonFileExtension.Tests/` | C# (.NET 8, xUnit) | Managed unit tests for `JsonCompiler`, `JsonTransaction` inheritance, composite lowering, warnings `7000`–`7009`, and binder secret checks. |
| `test/smoke/Smoke.wxs` | WiX | Cross-version consumer smoke installer built against WiX 4.0.6, 5.0.2, 6.0.1, and 7.0.0 in CI. |
| `TestJsonConfigInstaller/` | WiX (`TestJsonConfigInstaller.msi`) | Full end-to-end MSI installed, upgraded, repaired, rolled back, and uninstalled by `.github/workflows/regression-tests.yml`. |
| `wiki/` | Markdown | Source of truth for this GitHub Wiki, synced to `*.wiki.git` by `.github/workflows/sync-wiki.yml`. |

---

## Execution Pipeline

1. **Compile & Bind (`src/wixext/`)**: `JsonCompiler` parses `<Json:JsonFile>`, `<Json:JsonTransaction>`, `<Json:AppSettings>`, `<Json:ConnectionString>`, `<Json:LoggingLevel>`, and `<Json:PreserveSettings>` into `WixJsonFile` table rows and custom action references. `JsonWindowsInstallerBackendBinderExtension` checks for unhidden MSI properties referenced by `Sensitive="yes"` rows (`WIX7008`).
2. **Immediate Read (`WixPropertyJsonFile` → `ReadValueJsonFile`)**: Scheduled before `InstallFiles` so `Action="readValue"` and `<Json:PreserveSettings>` capture existing values from disk into MSI properties before new files overwrite them.
3. **Immediate Scheduling (`WixSchedJsonFile` / `WixSchedJsonFileUninstall`)**: Evaluates component install/uninstall state and per-row `Condition`, captures original file bytes for rollback (or marks newly created files for delete-on-rollback), propagates file-level `FLAG_FILESENSITIVE` using canonical `NormalizePathKey` comparison, and serializes CustomActionData for the deferred and rollback actions.
4. **Deferred Execution (`WixExecJsonFile` → `ExecJsonFile`)**: Runs elevated with `HideTarget="yes"`. Batches consecutive operations targeting the same file in memory (`ScopedJsonFileBatch`), validates each unique `SchemaFile` once against the final document, and commits atomically via temp file + `ReplaceFileW` with transient lock retry.
5. **Rollback (`WixExecJsonFileRollback` → `ExecJsonFileRollback`)**: Restores captured original bytes (including 0-byte files) or deletes newly created files if the MSI transaction rolls back.

---

## `WixJsonFile` MSI Table Schema

| Column | Type | Notes |
|---|---|---|
| `JsonConfig` | `String(72)` PK | Primary key (`PreserveSettings` bounds `_Read`/`_Restore` IDs to 72 chars with FNV-1a suffix). |
| `File` | `Formatted` | Target JSON file path (e.g. `[#AppSettings]`). |
| `ElementPath` | `Formatted` | JSONPath or JSON Pointer expression. |
| `Value` | `Formatted` | Value or JSON patch (taken literally when `FLAG_RAWVALUE` is set). |
| `DefaultValue` | `Formatted` | Fallback for `readValue` when path/file is missing. |
| `Flags` | `Number` | Bitmask of action and modifier flags (see below). |
| `Component_` | `Identifier` FK | Foreign key to `Component.Component`. |
| `Sequence` | `Number` | Execution order (default `1`). |
| `Property` | `Identifier` | Destination MSI property for `readValue` (modularized in merge modules). |
| `Index` | `Number` | Array index for `insertArray` (`-1` appends). |
| `SchemaFile` | `Formatted` | Optional JSON Schema file path. |
| `On` | `Number` | `1` = install (or null), `2` = uninstall, `3` = both. |
| `BackupSuffix` | `Formatted` | Backup suffix when `CreateBackup` is set (default `.wixbak`). |
| `ValueType` | `Number` | `0` = auto, `1` = string, `2` = number, `3` = boolean, `4` = null, `5` = json, `6` = date. |
| `Culture` | `Formatted` | Culture name for number/date parsing (e.g. `de-DE`). |
| `Condition` | `Condition(255)` | Optional MSI condition evaluated per row. |

### `Flags` Bitmask (`JsonFlags.cs` / `JsonFile.h`)

| Bit | Value | Constant | Role |
|---|---|---|---|
| 0 | `1` | `DeleteValue` | Action: `deleteValue` |
| 1 | `2` | `SetValue` | Action: `setValue` |
| 2 | `4` | `ReplaceJsonValue` | Action: `replaceJsonValue` |
| 3 | `8` | `CreateJsonPointerValue` | Action: `createJsonPointerValue` |
| 4 | `16` | `ReadValue` | Action: `readValue` |
| 5 | `32` | `AppendArray` | Action: `appendArray` |
| 6 | `64` | `InsertArray` | Action: `insertArray` |
| 7 | `128` | `RemoveArrayElement` | Action: `removeArrayElement` |
| 8 | `256` | `ValidateSchema` | Modifier: `SchemaFile` present |
| 9 | `512` | `DistinctValues` | Action: `distinctValues` |
| 10 | `1024` | `OnlyIfExists` | Modifier: `OnlyIfExists="yes"` |
| 11 | `2048` | `CreateBackup` | Modifier: `CreateBackup="yes"` |
| 12 | `4096` | `RestoreOnUninstall` | Modifier: `RestoreOnUninstall="yes"` (alone = synthesized restore record) |
| 13 | `8192` | `RawValue` | Modifier: `Formatted="no"` |
| 14 | `16384` | `Sensitive` | Modifier: `Sensitive="yes"` |
| 15 | `32768` | `OnlyIfNotExists` | Modifier: `OnlyIfNotExists="yes"` |
| 16 | `65536` | `MergeJson` | Action: `mergeJson` |
| 17 | `131072` | `MergeFile` | Action: `mergeFile` |
| 18 | `262144` | `AllowComments` | Modifier: `AllowComments="yes"` |
| 19 | `524288` | `CreateFile` | Modifier: `CreateFile="yes"` |
| 20 | `1048576` | `CreateIfMissing` | Modifier: `CreateIfMissing="yes"` |
| 21 | `2097152` | `FLAG_FILESENSITIVE` *(internal)* | Deferred-only flag propagated when any row on the same canonical file path is sensitive |

---

## Building Locally

Prerequisites: Visual Studio 2022+ with **Desktop development with C++** (x86/x64, plus ARM64 for full multi-arch builds) and **.NET 8 SDK**.

```powershell
# 1. Restore NuGet packages (WcaUtil / DUtil for native projects)
nuget restore WixJsonFileExtension.sln

# 2. Build native custom action DLLs and jsoncli
msbuild src\ca\jsonca.vcxproj /p:Configuration=Release /p:Platform=Win32
msbuild src\ca\jsonca.vcxproj /p:Configuration=Release /p:Platform=x64
msbuild src\cli\jsoncli.vcxproj /p:Configuration=Release /p:Platform=x64

# 3. Build embedded wixlib and all 4 managed WiX extension flavours (AnyCPU!)
msbuild src\wixlib\JsonExtension.wixproj /p:Configuration=Release /p:Platform=x64 /p:SolutionDir="$PWD\"
msbuild src\wixext4\WixJsonFileExtension.Wix4.csproj /p:Configuration=Release /p:SolutionDir="$PWD\"
msbuild src\wixext5\WixJsonFileExtension.Wix5.csproj /p:Configuration=Release /p:SolutionDir="$PWD\"
msbuild src\wixext7\WixJsonFileExtension.Wix7.csproj /p:Configuration=Release /p:SolutionDir="$PWD\"
msbuild src\wixext\WixJsonFileExtension.csproj /p:Configuration=Release /p:SolutionDir="$PWD\"

# 4. Pack the unified NuGet package
dotnet pack src\wixext\WixJsonFileExtension.csproj --no-build -c Release /p:Version=8.0.0-local
```

> **Note:** Build the managed `.csproj` extension projects as **AnyCPU** (do not pass `/p:Platform=x64`), otherwise `wix.exe` can fail to load the extension with `WIX0144`.

---

## Running Tests

```powershell
# C++ native unit tests
msbuild test\jsonca.tests\jsonca.tests.vcxproj /p:Configuration=Release /p:Platform=x64
.\test\jsonca.tests\x64\Release\jsonca.tests.exe

# C# compiler & binder unit tests
dotnet test test\WixJsonFileExtension.Tests\WixJsonFileExtension.Tests.csproj -c Release -p:SolutionDir="$PWD\"

# End-to-end sample MSI build
msbuild TestJsonConfigInstaller\TestJsonConfigInstaller.wixproj /p:Configuration=Release /p:Platform=x64 /p:SolutionDir="$PWD\"
```

---

## CI & Release Workflows

- **`.github/workflows/msbuild.yml`**: Builds x86, x64, and ARM64 `jsonca.dll`, `jsoncli.exe`, all 4 WiX extension assemblies, runs C++ and C# unit tests, smoke-tests `jsoncli`, packs the `.nupkg`, verifies its `wixext4..7/` layout, and builds `test/smoke/Smoke.wxs` against WiX `4.0.6`, `5.0.2`, `6.0.1`, and `7.0.0`.
- **`.github/workflows/regression-tests.yml`**: Builds `TestJsonConfigInstaller.msi` and runs full `msiexec` install, upgrade, repair, rollback, backup/restore, and uninstall assertions.
- **`.github/workflows/release.yml`**: Triggered on `v*.*.*` tags; builds and SignPath-signs all three native `jsonca.dll` architectures *before* building the `wixlib`, packs and publishes to NuGet.org and GitHub Releases.
- **`.github/workflows/sync-wiki.yml`**: Automatically syncs `wiki/*.md` to the GitHub Wiki on pushes to `main`.
