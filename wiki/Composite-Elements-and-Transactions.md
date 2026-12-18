# Composite Elements and Transactions

WixJsonFileExtension v8.0 provides four high-level composite elements for common `.NET` and upgrade scenarios, plus `<Json:JsonTransaction>` for grouping related operations with shared defaults. All composite elements compile down to standard `WixJsonFile` table rows at build time.

## `.NET` Composite Elements

### `<Json:AppSettings>`

Configures a root-relative dot-notation key in `appsettings.json` (or any JSON file).

| Attribute | Required | Default | Description |
|---|---|---|---|
| `Id` | Yes | — | Unique identifier. |
| `File` | Unless inherited | — | Target JSON file path. |
| `Key` | Yes | — | Root-relative dot-notation path (e.g., `ApplicationSettings.Environment` or `FeatureFlags.Beta`). |
| `Value` | Yes | — | Value or `[PROPERTY]` reference to set. |
| `CreateIfMissing` | No | `yes` | `yes` compiles to `createJsonPointerValue` at `/<Key with . replaced by />`, creating missing intermediate objects. `no` compiles to `setValue` at `$.<Key>` with `OnlyIfExists="yes"`, skipping if absent. |
| `Sensitive` | No | `no` | Masks value and snapshots in logs as `******`. |
| `Sequence` | No | Auto-incrementing | Execution order. |

```xml
<!-- Creates /ApplicationSettings/Environment if missing -->
<Json:AppSettings
  Id="SetEnv"
  File="[#AppSettings]"
  Key="ApplicationSettings.Environment"
  Value="[ENVIRONMENT]" />

<!-- Only updates $.Legacy.Mode if it already exists -->
<Json:AppSettings
  Id="UpdateLegacyMode"
  File="[#AppSettings]"
  Key="Legacy.Mode"
  Value="Compat"
  CreateIfMissing="no" />
```

### `<Json:ConnectionString>`

Sets `$.ConnectionStrings.<Name>` using `setValue`.

| Attribute | Required | Default | Description |
|---|---|---|---|
| `Id` | Yes | — | Unique identifier. |
| `File` | Unless inherited | — | Target JSON file path. |
| `Name` | Yes | — | Connection string key under `ConnectionStrings` (e.g., `DefaultConnection`). |
| `Value` | Yes | — | Connection string value or `[PROPERTY]` reference. |
| `Sensitive` | No | `no` | Masks value and snapshots in logs as `******`. Recommended when connection strings contain credentials. |
| `Sequence` | No | Auto-incrementing | Execution order. |

```xml
<Property Id="DB_CONNECTION" Hidden="yes" />

<Json:ConnectionString
  Id="SetDefaultConn"
  File="[#AppSettings]"
  Name="DefaultConnection"
  Value="[DB_CONNECTION]"
  Sensitive="yes" />
```

### `<Json:LoggingLevel>`

Sets `$.Logging.LogLevel.<Category>` using `setValue`.

| Attribute | Required | Default | Description |
|---|---|---|---|
| `Id` | Yes | — | Unique identifier. |
| `File` | Unless inherited | — | Target JSON file path. |
| `Category` | No | `Default` | Logging category (e.g., `Default`, `Microsoft`, `System`). |
| `Level` | Yes | — | Log level (`Trace`, `Debug`, `Information`, `Warning`, `Error`, `Critical`, `None`, or `[PROPERTY]`). |
| `Sequence` | No | Auto-incrementing | Execution order. |

```xml
<Json:LoggingLevel Id="LogDefault" File="[#AppSettings]" Category="Default" Level="Information" />
<Json:LoggingLevel Id="LogMicrosoft" File="[#AppSettings]" Category="Microsoft" Level="Warning" />
```

## `<Json:PreserveSettings>` (Upgrade Preservation)

Preserves an existing JSON object subtree across major upgrades, minor upgrades, and repairs without listing every leaf key.

| Attribute | Required | Default | Description |
|---|---|---|---|
| `Id` | Yes | — | Base identifier; generates `<Id>_Read` and `<Id>_Restore` rows. |
| `File` | Unless inherited | — | Target JSON file path. |
| `ElementPath` | Yes | — | JSONPath to the JSON object subtree to preserve (e.g., `$.CustomSettings` or `$`). |
| `Property` | No | Auto-generated | Custom uppercase MSI property name used to carry the snapshot between immediate read and deferred merge. |
| `Condition` | No | `<Property>` | Additional MSI condition combined as `(<Condition>) AND <Property>`. |
| `Sensitive` | No | `no` | Masks the subtree in MSI and transform logs on both `<Id>_Read` and `<Id>_Restore`. |
| `Sequence` | No | Auto-incrementing | Sequence number for the `<Id>_Restore` row. |

### How `<Json:PreserveSettings>` Expands

1. **`<Id>_Read`**: An immediate `Action="readValue"` row with `OnlyIfExists="yes"` running after `CostFinalize` (before `RemoveFiles` / `InstallFiles`). On a fresh install where the file does not exist yet, the property remains unset.
2. **`<Id>_Restore`**: A deferred `Action="mergeJson"` row conditioned on the property being non-empty (or `(<Condition>) AND <Property>`). After `InstallFiles` lays down the new version's JSON file, the captured JSON subtree is deep-merged back over `ElementPath`.

### Auto-Generated Property Naming & FNV-1a Disambiguation

When `Property` is omitted, the compiler generates the carrier property name from `Id`:
- If `Id` is already strictly uppercase alphanumeric/underscore (`A-Z`, `0-9`, `_`), the property is `WIXJSON_PRESERVE_<ID>` (e.g., `Id="CUSTOM_CFG"` → `WIXJSON_PRESERVE_CUSTOM_CFG`).
- If `Id` contains lowercase letters or non-alphanumeric characters (e.g., `Id="PreserveCustom"` or `Id="Preserve-Custom"`), the compiler sanitizes it to uppercase with `_` **and appends an 8-hex-digit FNV-1a hash of the original `Id`** (`WIXJSON_PRESERVE_<SANITIZED>_<HASH8>`) so distinct IDs like `MyConfig` and `My-Config` never collide.

### Sensitive Auto-Hidden Property

When `Sensitive="yes"` is set (directly or inherited from `<Json:JsonTransaction>`) and `Property` is auto-generated, the compiler automatically emits a `WixPropertySymbol` with `Hidden="yes"` for the generated property so Windows Installer does not log the captured JSON snapshot. If you specify a custom `Property="..."` with `Sensitive="yes"`, declare `<Property Id="..." Hidden="yes" />` yourself (otherwise binder warning `7008` is emitted).

### Restrictions Inside `<Json:JsonTransaction>`

- `<Json:PreserveSettings>` is **install-only**: placing it inside a `<Json:JsonTransaction>` with `On="uninstall"` or `On="both"` is a compile error.
- Placing it inside a `<Json:JsonTransaction>` with `OnlyIfNotExists="yes"` is a compile error.

```xml
<Component Id="AppConfig" Directory="INSTALLFOLDER">
  <File Id="AppSettings" Source="appsettings.json" />

  <Json:PreserveSettings
    Id="PreserveUserOverrides"
    File="[#AppSettings]"
    ElementPath="$.UserOverrides"
    Sensitive="yes"
    Sequence="10" />
</Component>
```

## `<Json:JsonTransaction>`

Groups related `<Json:JsonFile>`, `<Json:AppSettings>`, `<Json:ConnectionString>`, `<Json:LoggingLevel>`, and `<Json:PreserveSettings>` elements under shared defaults and sequential numbering. Child attributes always override transaction defaults.

### Supported Attributes & Inheritance Rules

| Attribute | Inherited By | Notes |
|---|---|---|
| `Id` *(required)* | — | Unique identifier for the transaction group. |
| `BaseSequence` *(default `1`)* | All children without explicit `Sequence` | Assigns `BaseSequence`, `BaseSequence + 1`, `BaseSequence + 2`, ... in authoring order. |
| `File` | All children | Default target JSON file. |
| `SchemaFile` | All write children (and `PreserveSettings` restore row) | Default JSON Schema file. |
| `CreateBackup`, `BackupSuffix`, `RestoreOnUninstall` | All write children (and `PreserveSettings` restore row) | `BackupSuffix` and `RestoreOnUninstall` require `CreateBackup="yes"` (either on child or inherited). |
| `On` | `JsonFile`, `AppSettings`, `ConnectionString`, `LoggingLevel` | Compile error if `uninstall` or `both` when a `PreserveSettings` child is present. |
| `Sensitive` | All children (both read & restore rows of `PreserveSettings`) | Child `Sensitive="no"` can explicitly opt out on `JsonFile`, `AppSettings`, `ConnectionString`, `PreserveSettings`. |
| `OnlyIfExists` | `JsonFile`, `AppSettings` (when `CreateIfMissing="yes"`), `ConnectionString`, `LoggingLevel`, `PreserveSettings` restore | Mutually exclusive with `OnlyIfNotExists`, `CreateFile`, and `CreateIfMissing`. |
| `OnlyIfNotExists` | `JsonFile` (except `readValue`), `AppSettings` (when `CreateIfMissing="yes"`), `ConnectionString`, `LoggingLevel` | Compile error if a `PreserveSettings` child is present. |
| `AllowComments` | All children (including `PreserveSettings` read & restore rows) | Enables JSONC parsing. |
| `CreateFile` | All write children (except `readValue` and `AppSettings` with `CreateIfMissing="no"`) | Initializes missing files with `{}` / `[]`. `AppSettings CreateIfMissing="no"` opts out of inherited `CreateFile`. |
| `CreateIfMissing` | **`JsonFile` with `Action="setValue"` and composite `setValue` rows (`ConnectionString`, `LoggingLevel`)** | Silently ignored for non-`setValue` actions (e.g., `deleteValue`, `mergeJson`, `appendArray`). `AppSettings CreateIfMissing="no"` opts out of inherited `CreateIfMissing`. |
| `Condition` | All children (`PreserveSettings` combines it as `(<Condition>) AND <Property>`) | Row-level MSI condition. |

```xml
<Json:JsonTransaction
  Id="AppSettingsTx"
  File="[#AppSettings]"
  BaseSequence="100"
  AllowComments="yes"
  CreateBackup="yes"
  SchemaFile="[#AppSettingsSchema]">

  <Json:PreserveSettings Id="PreserveCustom" ElementPath="$.CustomSettings" />
  <Json:ConnectionString Id="SetDb" Name="DefaultConnection" Value="[DB_CONN]" Sensitive="yes" />
  <Json:LoggingLevel Id="SetLog" Category="Default" Level="[LOG_LEVEL]" />
  <Json:AppSettings Id="SetEnv" Key="ApplicationSettings.Environment" Value="[APP_ENV]" />
  <Json:JsonFile Id="SetTimeout" ElementPath="$.Http.TimeoutSeconds" Value="30" ValueType="number" CreateIfMissing="yes" />
</Json:JsonTransaction>
```
