# Actions Reference

`<Json:JsonFile>` is the core element of WixJsonFileExtension. It can be authored directly inside a `<Component>` or inside a `<Json:JsonTransaction>` (where it inherits shared defaults).

## All 11 Actions

| Action | Path Syntax | Requires `Value` | Description |
|---|---|---|---|
| `setValue` *(default)* | JSONPath (`$...`) | Yes | Updates value(s) matched by `ElementPath`. Supports `CreateIfMissing="yes"` to create missing intermediate objects on deterministic paths. |
| `createJsonPointerValue` | JSON Pointer (`/...`) | Yes | Sets a value using RFC 6901 JSON Pointer, automatically creating missing intermediate objects and overwriting existing values. |
| `replaceJsonValue` | JSONPath (`$...`) | Yes (valid JSON) | Replaces the matched JSON object, array, or value with parsed JSON content from `Value`. |
| `deleteValue` | JSONPath (`$...`) | No | Deletes the key(s) or element(s) matched by `ElementPath`. |
| `readValue` | JSONPath (`$...`) | No (`Property` required) | Immediate custom action (runs after `CostFinalize`). Reads the first matched value into an MSI `Property`, falling back to `DefaultValue` if the file or path is absent. |
| `appendArray` | JSONPath (`$...`) | Yes | Appends a value to the target array. |
| `insertArray` | JSONPath (`$...`) | Yes | Inserts a value into the target array at zero-based `Index` (`-1` or omitted appends to the end). |
| `removeArrayElement` | JSONPath (`$...`) | Optional | If `Value` is provided, removes all matching elements from the target array. If `Value` is omitted, removes elements matched directly by `ElementPath`. |
| `distinctValues` | JSONPath (`$...`) | No | Deduplicates the target array, comparing elements by their serialized JSON representation while preserving first-seen order. |
| `mergeJson` | JSONPath (`$...`) or JSON Pointer (`/...`) | Yes (JSON object) | Deep-merges the JSON patch in `Value` into the target object using RFC 7396 JSON Merge Patch semantics (`null` deletes keys; untouched sibling keys are preserved). |
| `mergeFile` | JSONPath (`$...`) or JSON Pointer (`/...`) | Yes (file path) | Deep-merges an overlay JSON file (path given in `Value`) into the target object using RFC 7396 JSON Merge Patch semantics. |

## Complete Attribute Matrix

| Attribute | Type / Values | Default | Notes |
|---|---|---|---|
| `Id` | `xs:string` | *(required)* | Unique identifier for the modification row. |
| `File` | Formatted string | *(required unless inherited)* | Target JSON file path (e.g., `[#AppSettings]` or `[INSTALLFOLDER]config.json`). |
| `ElementPath` | Formatted string | *(required)* | JSONPath (`$...`) or JSON Pointer (`/...`). Escape literal brackets as `[\[]` / `[\]]`. |
| `Action` | See table above | `setValue` | Operation to execute. |
| `Value` | String | — | Value, JSON text, or overlay file path (for `mergeFile`). Formatted unless `Formatted="no"`. |
| `DefaultValue` | Formatted string | — | Fallback value for `Action="readValue"` when the file or path does not exist. |
| `Property` | `xs:string` | — | Target MSI property name for `Action="readValue"` (uppercase recommended; warning `7000` otherwise). |
| `Sequence` | Integer | Auto-incrementing | Execution order on the same file. Omitted elements receive increasing sequence numbers in authoring order. |
| `Index` | Integer | `-1` | Zero-based insert index for `insertArray` (`-1` appends). |
| `ValueType` | `auto`, `string`, `number`, `boolean`, `null`, `json`, `date` | `auto` | Strict JSON type conversion. Allowed only on `setValue`, `createJsonPointerValue`, `appendArray`, `insertArray`, `removeArrayElement`. |
| `Culture` | Formatted string | Invariant | Culture name (e.g., `de-DE`, `en-GB`) for parsing `ValueType="number"` or `ValueType="date"`. Requires `ValueType` to be `number` or `date`. |
| `Formatted` | `yes` / `no` | `yes` | When `no`, `Value` is taken literally (no `[PROPERTY]` expansion, no bracket escaping needed). Warning `7009` fires if `Value` contains property-like `[TOKEN]` syntax. |
| `SchemaFile` | Formatted string | — | Path to a JSON Schema file validated after the modification (or once per unique schema at the end of a file batch). |
| `On` | `install`, `uninstall`, `both` | `install` | `install` runs after `InstallFiles` (install/repair); `uninstall` runs before `RemoveFiles`. |
| `Condition` | MSI condition | — | Evaluated per row via `MsiEvaluateConditionW`. Row is skipped when false. |
| `OnlyIfExists` | `yes` / `no` | `no` | Skips the write without error if the target file or `ElementPath` does not exist. Mutually exclusive with `OnlyIfNotExists`, `CreateFile`, and `CreateIfMissing`. |
| `OnlyIfNotExists` | `yes` / `no` | `no` | Skips the write without error if `ElementPath` already exists. Mutually exclusive with `OnlyIfExists`; not allowed on `readValue`. |
| `CreateIfMissing` | `yes` / `no` | `no` | On `Action="setValue"` only: creates missing intermediate objects for deterministic JSONPath expressions (e.g., `$.a.b.c` or `$[\[]'a'[\]][\[]'b'[\]]`). Mutually exclusive with `OnlyIfExists`. |
| `CreateFile` | `yes` / `no` | `no` | Initializes a missing target file (and missing parent directories) with `{}` (or `[]` for root array actions) before applying. Deletes the file on MSI rollback. Not allowed on `readValue` or with `OnlyIfExists="yes"`. |
| `AllowComments` | `yes` / `no` | `no` | Strips `//` line comments, `/* */` block comments, and trailing commas (JSONC) on parse (including the overlay file in `mergeFile`). Comments are not preserved on write. |
| `CreateBackup` | `yes` / `no` | `no` | Copies the file to `<File><BackupSuffix>` before the first modification unless that backup already exists. |
| `BackupSuffix` | Formatted string | `.wixbak` | Backup file suffix. Requires `CreateBackup="yes"`. |
| `RestoreOnUninstall` | `yes` / `no` | `no` | Restores the backup over the file (and removes the backup) during uninstall before `RemoveFiles` and before any `On="uninstall"` rows. Requires `CreateBackup="yes"`. |
| `Sensitive` | `yes` / `no` | `no` | Masks `Value` and before/after snapshots as `******` in MSI and transform logs. See [Security and Secrets](Security-and-Secrets). |

## JSONPath vs. JSON Pointer

- **Use JSONPath (`$...`)** for `setValue`, `replaceJsonValue`, `deleteValue`, `readValue`, `appendArray`, `insertArray`, `removeArrayElement`, `distinctValues`, and optionally `mergeJson` / `mergeFile`.
  - Supports wildcards (`$.Services[\[]*[\]].Enabled`), recursive descent (`$..Timeout`), and filter predicates (`$.Endpoints[\[]?(@.Name == 'Primary')[\]].Url`).
  - Always escape square brackets as `[\[]` and `[\]]`.
- **Use JSON Pointer (`/...`)** for `createJsonPointerValue` (required) and optionally `mergeJson` / `mergeFile`.
  - Example: `/Features/DarkMode/Enabled`.
  - Per RFC 6901, escape literal `~` as `~0` and literal `/` in a key name as `~1`.

## `ValueType` and `Culture`

By default (`ValueType="auto"`), `Value` is parsed as JSON when valid (`true`, `42`, `null`, `{"a":1}`), while preserving an existing string property as a string (so overwriting `"123"` with `456` keeps `"456"` as a string).

Use explicit `ValueType` when you need deterministic typing:

| `ValueType` | Behavior |
|---|---|
| `auto` | Infers JSON type; preserves existing string type when replacing a string. |
| `string` | Always writes a JSON string (e.g., `"0042"`, `"true"`). |
| `number` | Strictly parses a JSON number using `Culture` (e.g., `"1.234,5"` with `Culture="de-DE"` → `1234.5`). Fails install on invalid input. |
| `boolean` | Strictly parses `true`/`false`, `yes`/`no`, `on`/`off`, `1`/`0` (case-insensitive). |
| `null` | Writes JSON `null`. |
| `json` | Requires valid JSON text and writes the parsed value/object/array. |
| `date` | Parses a date using `Culture` (or invariant culture) and writes an ISO 8601 string (`yyyy-MM-ddTHH:mm:ss`). |

```xml
<Json:JsonFile
  Id="SetZipCode"
  File="[#AppSettings]"
  ElementPath="$.Store.PostalCode"
  Value="01234"
  ValueType="string" />

<Json:JsonFile
  Id="SetMaxPrice"
  File="[#AppSettings]"
  ElementPath="$.Pricing.MaxAmount"
  Value="1.250,50"
  ValueType="number"
  Culture="de-DE" />
```

## Execution Timing and Sequencing

| Phase | Custom Action | Standard Sequence | Runs For |
|---|---|---|---|
| Immediate read | `WixPropertyJsonFile_<arch>` | `After="CostFinalize"` | `Action="readValue"` rows |
| Uninstall writes | `WixSchedJsonFileUninstall_<arch>` | `Before="RemoveFiles"` | Write rows with `On="uninstall"` or `On="both"`, plus `RestoreOnUninstall="yes"` |
| Install/repair writes | `WixSchedJsonFile_<arch>` | `After="InstallFiles"` | Write rows with `On="install"` or `On="both"` (before `StartServices`) |

When `Sequence` is omitted, the compiler assigns strictly increasing sequence numbers in authoring order so operations on the same file execute deterministically.
