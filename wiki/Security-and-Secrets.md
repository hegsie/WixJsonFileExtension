# Security and Secrets

Installing configuration files frequently involves sensitive values such as database passwords, API keys, client secrets, or connection strings. WixJsonFileExtension provides layered protections to keep secrets out of Windows Installer logs and diagnostic outputs.

## 1. Mark Both the Property and the Element

To prevent a secret from appearing anywhere in an MSI log, **both** Windows Installer and WixJsonFileExtension must be told the value is sensitive:

```xml
<!-- 1. Tell Windows Installer not to log the property value (MsiHiddenProperties) -->
<Property Id="DB_PASSWORD" Hidden="yes" />

<Component Id="AppConfig" Directory="INSTALLFOLDER">
  <File Id="AppSettings" Source="appsettings.json" />

  <!-- 2. Tell WixJsonFileExtension to mask the value and snapshots -->
  <Json:JsonFile
    Id="SetDbPassword"
    File="[#AppSettings]"
    ElementPath="$.Database.Password"
    Value="[DB_PASSWORD]"
    Sensitive="yes" />
</Component>
```

The same applies to `<Json:ConnectionString Sensitive="yes" />`, `<Json:AppSettings Sensitive="yes" />`, `<Json:PreserveSettings Sensitive="yes" />`, or `<Json:JsonTransaction Sensitive="yes">`.

## 2. What `Sensitive="yes"` Masks

When `Sensitive="yes"` is set:
- **MSI log (`WixJsonFile:` messages)**: `Value` and before/after snapshots are logged as `******`.
- **Transform log (`JSONEXT_TRANSFORMLOG`)**: `value`, `before`, and `after` fields are written as `******`.
- **Deferred `CustomActionData` trace**: `ExecJsonFile` redacts `CustomActionData` as `<redacted>` whenever any scheduled record has `Sensitive="yes"`.
- **Deferred & Rollback `HideTarget="yes"`**: Both `WixExecJsonFile_<arch>` and `WixExecJsonFileRollback_<arch>` are authored with `HideTarget="yes"` in the extension's wixlib so Windows Installer never dumps their `CustomActionData` into verbose MSI logs.
- **Schema validation errors**: Violation instance paths and messages on a sensitive file are masked as `******`.

The actual unmasked value is still written to the JSON file on disk (or loaded into the target `Property` for `Action="readValue"`).

## 3. File-Level Snapshot Masking (`FLAG_FILESENSITIVE`)

Even if only **one** row touching `appsettings.json` has `Sensitive="yes"` (including a `readValue` row or a row in another phase), the scheduler marks the entire target file with `FLAG_FILESENSITIVE`.

Why this matters:
- Suppose row 1 writes `$.Auth.ClientSecret` with `Sensitive="yes"`.
- Suppose row 2 runs `mergeJson` or `restoreBackup` on `$` (the root object) without `Sensitive="yes"`.
- Because the file is marked file-sensitive, **all before/after snapshots for that file** (including root-level operations and schema violation details) are automatically masked as `******` so row 2 cannot accidentally echo row 1's secret into a verbose log.

## 4. Bind-Time Warning `WIX7008` (`SensitivePropertyShouldBeHidden`)

The extension's binder (`JsonWindowsInstallerBackendBinderExtension`) inspects every `JsonFileSymbol` with `Sensitive="yes"` at link/bind time and emits warning **7008** if:
- `Value` (when `Formatted="yes"`) references a declared `<Property>` that does **not** have `Hidden="yes"`.
- `DefaultValue` references a declared `<Property>` that does **not** have `Hidden="yes"`.
- `Action="readValue"` writes into a `Property` that is **not** declared with `Hidden="yes"`.

```text
warning WIX7008: The JsonFile element has Sensitive='yes' and references property '[DB_PASSWORD]',
which is not declared with Hidden='yes'. Mark the Property with Hidden='yes' so Windows Installer
does not log its value.
```

> **Tip**: Properties passed only on the `msiexec` command line should still be declared in your `.wxs` with `<Property Id="DB_PASSWORD" Hidden="yes" />` (without a `Value` attribute) so MSI adds them to `MsiHiddenProperties`.

## 5. `<Json:PreserveSettings Sensitive="yes">` Auto-Hidden Property

When `<Json:PreserveSettings>` has `Sensitive="yes"` (directly or inherited from `<Json:JsonTransaction>`):
- If `Property` is **omitted** (auto-generated `WIXJSON_PRESERVE_*`), the compiler **automatically declares `Hidden="yes"`** on the generated property and marks both `<Id>_Read` and `<Id>_Restore` as `Sensitive="yes"`.
- If you supply a **custom** `Property="MY_SNAPSHOT"`, declare `<Property Id="MY_SNAPSHOT" Hidden="yes" />` in your `.wxs` to avoid warning `7008` and prevent MSI from logging the captured JSON subtree.

## 6. Operational Best Practices

- Prefer **Windows Integrated Security / Managed Identities / external secret stores** (Azure Key Vault, AWS Secrets Manager, Windows Credential Manager) over storing plaintext secrets in `appsettings.json` whenever possible.
- Never hardcode production passwords in `.wxs` source files; pass them via `Hidden="yes"` properties at install time.
- Restrict filesystem ACLs on any JSON file containing secrets (`<util:PermissionEx>` or `<Permission>`).
- Remember that `JSONEXT_TRANSFORMLOG` is a diagnostic artifact written outside MSI rollback; while sensitive values are redacted as `******`, still delete transform logs after troubleshooting.
