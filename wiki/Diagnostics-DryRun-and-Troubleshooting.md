# Diagnostics, Dry Run, and Troubleshooting

WixJsonFileExtension provides three public MSI properties for diagnostics, localized MSI error codes (`25530`–`25534`), and compile/bind-time warnings (`7000`–`7009`).

## Diagnostic MSI Properties

Pass these public properties on the `msiexec` command line:

| Property | Values | Effect |
|---|---|---|
| `JSONEXT_DRYRUN` | `1` | Logs every operation that would be performed, writes nothing to disk, and schedules no rollback data. |
| `JSONEXT_LOGLEVEL` | `verbose` | Logs before and after value snapshots for every operation (also automatically enabled when `msiexec` is run with `/l*v` or `MsiLogging` containing `v`). |
| `JSONEXT_TRANSFORMLOG` | `<file path>` | Appends one structured JSON record per operation to a JSON array file at the given path. |

### Examples

```powershell
# Preview all JSON edits without touching disk
msiexec /i MyProduct.msi JSONEXT_DRYRUN=1 JSONEXT_LOGLEVEL=verbose /l*v dryrun.log

# Real install with a machine-readable JSON transform audit log
msiexec /i MyProduct.msi JSONEXT_TRANSFORMLOG="C:\Logs\json-transforms.json" /l*v install.log
```

### Transform Log Format (`JSONEXT_TRANSFORMLOG`)

The transform log is a JSON array appended one record at a time (outside MSI rollback, so it remains intact even if the install aborts or rolls back). Write errors to the transform log are logged as warnings and never fail an installation.

Each entry contains:

```json
{
  "timestamp": "2026-01-15T14:22:09Z",
  "phase": "install",
  "file": "C:\\Program Files\\Contoso\\appsettings.json",
  "action": "setValue",
  "elementPath": "$.Logging.LogLevel.Default",
  "value": "Warning",
  "index": -1,
  "flags": 2,
  "valueType": "string",
  "outcome": "applied",
  "hresult": "0x00000000",
  "before": ["Information"],
  "after": ["Warning"]
}
```

- `outcome` is one of `"applied"`, `"skipped"`, `"dry-run"`, or `"failed"`.
- Optional fields (`valueType`, `culture`, `schemaFile`, `backup`, `after`) are included when applicable.
- For `Sensitive="yes"` rows (and files marked file-sensitive), `value`, `before`, and `after` are masked as `"******"`.

---

## MSI Error Codes (`25530`–`25534`) & Localization

When a custom action fails, it raises a localized Windows Installer error from the `Error` table (`src/wixlib/en-us.wxl`):

| Error ID | Localization String ID | Default Message (`en-us`) | Typical Cause |
|---|---|---|---|
| `25530` | `msierrJsonFileFailedRead` | Failed to read the WixJsonFile table. Check the installation log for details. | Corrupt or inaccessible `WixJsonFile` MSI table. |
| `25531` | `msierrJsonFileNotFound` | The target JSON file '[2]' could not be found. Check the installation log for details. | File does not exist on disk and neither `OnlyIfExists="yes"` nor `CreateFile="yes"` was set. |
| `25532` | `msierrJsonFileInvalidJson` | The file '[2]' does not contain valid JSON. Check the installation log for details. | Syntax error, comments/trailing commas without `AllowComments="yes"`, or invalid `Value`/`ValueType` conversion. |
| `25533` | `msierrJsonFilePathNotFound` | The JSON path '[3]' was not found in '[2]'. Check the installation log for details. | `ElementPath` matched nothing and neither `OnlyIfExists="yes"` nor `CreateIfMissing="yes"` (or `createJsonPointerValue`) was used. |
| `25534` | `msierrJsonFileSchemaFailed` | JSON schema validation failed for '[2]'. Check the installation log for details. | Document violated `SchemaFile` (check MSI log for per-violation details). |

### Overriding Error Messages in Your Own `.wxl`

All five localization strings are marked `Overridable="yes"`. To customize or translate them, add a `.wxl` file to your WiX project using the same `Id` values:

```xml
<WixLocalization Culture="de-de" xmlns="http://wixtoolset.org/schemas/v4/wxl">
  <String Id="msierrJsonFileNotFound" Value="Die JSON-Datei '[2]' wurde nicht gefunden." />
  <String Id="msierrJsonFileInvalidJson" Value="Die Datei '[2]' enthält kein gültiges JSON." />
  <String Id="msierrJsonFilePathNotFound" Value="Der JSON-Pfad '[3]' wurde in '[2]' nicht gefunden." />
  <String Id="msierrJsonFileSchemaFailed" Value="Die JSON-Schemavalidierung für '[2]' ist fehlgeschlagen." />
  <String Id="msierrJsonFileFailedRead" Value="Die Tabelle WixJsonFile konnte nicht gelesen werden." />
</WixLocalization>
```

---

## Compiler & Binder Warning Reference (`7000`–`7009`)

| Warning ID | Name | Meaning & Fix |
|---|---|---|
| `7000` | `PropertyNameShouldBeUppercase` | `Property` attribute on `readValue` or `PreserveSettings` is not uppercase. Use uppercase public MSI property names (e.g., `MY_PROP`). |
| `7001` | `PropertyReferenceShouldBeUppercase` | A `[prop]` reference in `Value` or `File` is not uppercase. Use `[PROP]`. |
| `7002` | `UnescapedBracketsInElementPath` | `ElementPath` appears to contain unescaped JSONPath brackets such as `[0]`, `[*]`, or `[?(@...)]`. Escape them as `[\[]` and `[\]]`. |
| `7003` | `ElementPathShouldStartWithDollar` | JSONPath action has an `ElementPath` not starting with `$`. |
| `7004` | `ElementPathShouldStartWithSlash` | `Action="createJsonPointerValue"` has an `ElementPath` not starting with `/`. |
| `7005` | `InvalidJsonPathSyntax` | Basic JSONPath syntax error (e.g., `$` not followed by `.` or `[`). |
| `7006` | `UnmatchedBracketsInElementPath` | Unbalanced `[` and `]` in `ElementPath`. |
| `7007` | `InvalidPropertyNameCharacters` | `Key` (`AppSettings`), `Name` (`ConnectionString`), or `Category` (`LoggingLevel`) contains characters outside alphanumeric, `.`, and `_`. |
| `7008` | `SensitivePropertyShouldBeHidden` | Bind-time warning: a `Sensitive="yes"` element references (in `Value` or `DefaultValue`) or reads into (via `readValue`) a property not declared with `Hidden="yes"`. |
| `7009` | `UnformattedPropertyReference` | `Formatted="no"` is set, but `Value` contains a property-like token `[TOKEN]` that will be written literally instead of expanded. |

---

## Common Pitfalls & Solutions

| Symptom | Cause | Solution |
|---|---|---|
| `Error 25533` on `$.Endpoints[0].Url` | MSI expanded `[0]` to empty string, turning path into `$.Endpoints.Url`. | Escape brackets: `$.Endpoints[\[]0[\]].Url`. |
| `Error 25533` on `setValue` for a new key | `setValue` does not create missing keys by default. | Add `CreateIfMissing="yes"`, or use `Action="createJsonPointerValue"` with `/path/to/key`, or use `<Json:AppSettings>`. |
| `Error 25532` on `appsettings.json` with comments | Standard JSON parser rejects `//`, `/* */`, and trailing commas. | Add `AllowComments="yes"`. |
| `Value='["a","b"]'` fails or writes empty string | MSI tries to expand `"a","b"` as a property name. | Add `Formatted="no"` (or escape as `[\[]"a","b"[\]]`). |
| `readValue` returns `DefaultValue` on upgrade | `File="[#AppSettings]"` resolves to a path that may differ or wasn't yet installed; or `Property` is lowercase (private) and wasn't passed to deferred phase. | Use `[INSTALLFOLDER]appsettings.json` for `readValue` when reading an existing file, and use UPPERCASE public property names. |
| Service starts with old config | Custom service start runs before `WixSchedJsonFile`. | Standard `StartServices` runs after `InstallFiles` and `WixSchedJsonFile`; if you have a custom action starting a service, schedule it after `WixExecJsonFile_X64` (or use WiX `<ServiceControl>`). |
