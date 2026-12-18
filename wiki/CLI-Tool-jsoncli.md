# CLI Tool (`jsoncli.exe`)

`jsoncli.exe` is a standalone command-line harness compiled against the exact same C++ transform engine used by the MSI custom action (`jsonca.dll`). Use it to test JSONPath/JSON Pointer expressions, preview `.wxs` changes against sample config files, validate schemas, or reproduce a failing operation from an install log — without building or running an MSI.

## Command Modes

```text
jsoncli <action> <jsonFile> <elementPath> [value] [options]
jsoncli readValue <jsonFile> <elementPath> [--default <value>] [--allow-comments] [--quiet]
jsoncli validateSchema <jsonFile> <schemaFile>
jsoncli --wxs <file.wxs> [--file <override.json>] [--prop NAME=VALUE ...] [--apply | --dry-run] [--quiet]
```

**Exit codes**:
- `0` — Success
- `1` — Operation failed (or one or more operations failed in `--wxs` mode)
- `2` — Usage / argument error

## Single-Action Mode

Run any `<Json:JsonFile>` action directly against a JSON file on disk.

> **Important**: In single-action mode, arguments are taken **literally** — nothing is MSI-formatted. Pass already-expanded values and **unescaped** JSONPath brackets (write `$.Endpoints[0].Url`, not `$.Endpoints[\[]0[\]].Url`).

### Supported Actions
`setValue`, `createJsonPointerValue`, `replaceJsonValue`, `deleteValue`, `appendArray`, `insertArray`, `removeArrayElement`, `distinctValues`, `mergeJson`, `mergeFile`, `readValue`, `validateSchema`.

### Options

| Flag | Description |
|---|---|
| `--type <t>` | `ValueType`: `auto` *(default)*, `string`, `number`, `boolean`, `null`, `json`, `date` |
| `--culture <name>` | Culture for `--type number` / `--type date`, e.g., `de-DE` (default: invariant) |
| `--index <n>` | Zero-based position for `insertArray` (`-1` appends) |
| `--schema <file>` | Validate the JSON file against this JSON Schema after the operation |
| `--default <value>` | Fallback value for `readValue` when the file or path is missing |
| `--only-if-exists` | Equivalent to `OnlyIfExists="yes"` |
| `--only-if-not-exists` | Equivalent to `OnlyIfNotExists="yes"` (cannot be combined with `--only-if-exists`) |
| `--allow-comments` | Equivalent to `AllowComments="yes"` (JSONC `//`, `/* */`, trailing commas) |
| `--create-file` | Equivalent to `CreateFile="yes"` |
| `--create-if-missing` | Equivalent to `CreateIfMissing="yes"` on `setValue` |
| `--sensitive` | Equivalent to `Sensitive="yes"` (masks before/after snapshots as `******`; not supported with `readValue`) |
| `--dry-run` | Report what would be done without modifying the file |
| `--quiet` | Suppress normal output; print errors only and rely on exit code |

### Examples

```powershell
# Preview a setValue edit without modifying the file
jsoncli.exe setValue appsettings.json "$.Api.BaseUrl" "https://prod.example.com" --dry-run

# Create a nested key with explicit number type and German culture
jsoncli.exe setValue appsettings.json "$.Pricing.MaxAmount" "1.250,50" --type number --culture de-DE --create-if-missing

# Deep-merge an overlay file and validate against a schema
jsoncli.exe mergeFile appsettings.json "$" overlays\appsettings.Production.json --schema appsettings.schema.json

# Read a value with a fallback default
jsoncli.exe readValue appsettings.json "$.Logging.LogLevel.Default" --default Information

# Validate a JSON file against a JSON Schema
jsoncli.exe validateSchema appsettings.json appsettings.schema.json
```

## Previewing & Applying `.wxs` Files (`--wxs`)

`--wxs` parses `<Json:JsonTransaction>`, `<Json:JsonFile>`, `<Json:AppSettings>`, `<Json:ConnectionString>`, `<Json:LoggingLevel>`, and `<Json:PreserveSettings>` directly from a WiX source file, expands MSI `[PROPERTY]` references and `[\[]` / `[\]]` escapes using `--prop`, sorts by `Sequence`, and executes install-phase operations.

**Default behavior is dry-run** (no files are written unless `--apply` is passed).

### `--wxs` Options

| Flag | Description |
|---|---|
| `--wxs <file.wxs>` | Path to the `.wxs` source file to parse |
| `--file <override.json>` | Override the `File` attribute of every parsed operation with a local test file |
| `--prop NAME=VALUE` | Supply an MSI property value (repeatable) |
| `--apply` | Write changes to disk (default is `--dry-run`) |
| `--dry-run` | Preview only without writing (default) |
| `--quiet` | Print errors only |

### Example: CI/CD Dry-Run & Verification

```powershell
# Dry-run preview of a .wxs fragment against a sample appsettings.json
jsoncli.exe --wxs Product.wxs `
  --file .\test\sample-appsettings.json `
  --prop ENVIRONMENT=Production `
  --prop LOG_LEVEL=Warning `
  --prop DB_CONN="Server=sql01;Database=AppDb;Integrated Security=true;"

# Apply to a scratch copy in CI, then inspect or diff the output
Copy-Item .\test\sample-appsettings.json .\test\out-appsettings.json
jsoncli.exe --wxs Product.wxs `
  --file .\test\out-appsettings.json `
  --prop ENVIRONMENT=Production `
  --prop LOG_LEVEL=Warning `
  --apply
git diff --no-index .\test\sample-appsettings.json .\test\out-appsettings.json
```

## Limitations of `--wxs` Mode

- **`<Json:PreserveSettings>`**: Skipped during preview with a notice (`preview skipped: requires MSI install-time snapshot`) because upgrade preservation depends on reading a pre-existing file before `InstallFiles` and merging after `InstallFiles`.
- **`Action="readValue"`**: Logged as a preview line without mutating subsequent `--prop` values; pass the expected property value explicitly via `--prop` if downstream rows reference it.
- **`On="uninstall"`**: Skipped during `--wxs` install-phase preview.
- **`Condition`**: MSI condition evaluation (`MsiEvaluateConditionW`) is not performed in `--wxs` mode.
- **WiX preprocessor variables (`$(var.Name)`)**: Not evaluated by `jsoncli.exe`; test against literal values or pass `--file` / `--prop`.
