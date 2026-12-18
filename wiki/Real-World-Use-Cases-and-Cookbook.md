# Real-World Use Cases and Cookbook

Copy-pasteable, production-ready WiX v4/v5/v6/v7 recipes for common JSON configuration scenarios. All examples assume:

```xml
<Wix xmlns="http://wixtoolset.org/schemas/v4/wxs"
     xmlns:Json="http://schemas.hegsie.com/wix/JsonExtension">
```

---

## 1. ASP.NET Core / Worker Service `appsettings.json`

Configure connection strings, logging levels, Serilog sinks, and feature flags in one transaction:

```xml
<Property Id="DB_CONN" Hidden="yes" />
<Property Id="LOG_LEVEL" Value="Information" />
<Property Id="APP_ENV" Value="Production" />
<Property Id="ENABLE_TELEMETRY" Value="true" />

<Component Id="WebAppConfig" Directory="INSTALLFOLDER">
  <File Id="AppSettings" Source="appsettings.json" />

  <Json:JsonTransaction Id="WebAppTx" File="[#AppSettings]" BaseSequence="10" CreateBackup="yes">
    <Json:ConnectionString Id="DbConn" Name="DefaultConnection" Value="[DB_CONN]" Sensitive="yes" />
    <Json:LoggingLevel Id="LogDefault" Category="Default" Level="[LOG_LEVEL]" />
    <Json:LoggingLevel Id="LogMicrosoft" Category="Microsoft" Level="Warning" />
    <Json:AppSettings Id="AppEnv" Key="ApplicationSettings.Environment" Value="[APP_ENV]" />
    <Json:JsonFile
      Id="TelemetryFlag"
      ElementPath="$.FeatureFlags.Telemetry"
      Value="[ENABLE_TELEMETRY]"
      ValueType="boolean"
      CreateIfMissing="yes" />
    <Json:JsonFile
      Id="SerilogMinLevel"
      ElementPath="$.Serilog.MinimumLevel.Default"
      Value="[LOG_LEVEL]"
      OnlyIfExists="yes" />
  </Json:JsonTransaction>
</Component>
```

---

## 2. Preserving User Customizations Across Major Upgrades

### Option A: Preserve an entire JSON object subtree (`<Json:PreserveSettings>`)

```xml
<Component Id="AppConfig" Directory="INSTALLFOLDER">
  <File Id="AppSettings" Source="appsettings.json" />

  <Json:PreserveSettings
    Id="PreserveUserSection"
    File="[#AppSettings]"
    ElementPath="$.UserPreferences"
    Sequence="10" />
</Component>
```

On a fresh install, `$.UserPreferences` is not present on disk yet, so the restore row is skipped cleanly. On an upgrade or repair, the existing `$.UserPreferences` object is captured before `InstallFiles` and deep-merged back into the new `appsettings.json` afterward.

### Option B: Preserve individual leaf keys (`readValue` + `setValue`)

```xml
<Component Id="AppConfig" Directory="INSTALLFOLDER">
  <File Id="AppSettings" Source="appsettings.json" />

  <Json:JsonFile
    Id="ReadApiUrl"
    File="[INSTALLFOLDER]appsettings.json"
    ElementPath="$.Api.BaseUrl"
    Action="readValue"
    Property="EXISTING_API_URL"
    DefaultValue="https://localhost:5001" />

  <Json:JsonFile
    Id="RestoreApiUrl"
    File="[#AppSettings]"
    ElementPath="$.Api.BaseUrl"
    Value="[EXISTING_API_URL]"
    Action="setValue" />
</Component>
```

---

## 3. Deep-Merging Environment Overlay Files (`mergeFile` / `mergeJson`)

Apply an environment-specific overlay file using RFC 7396 JSON Merge Patch without overwriting unrelated keys:

```xml
<Property Id="TARGET_ENV" Value="Production" />

<Component Id="OverlayConfig" Directory="INSTALLFOLDER">
  <File Id="BaseSettings" Source="appsettings.json" />
  <File Id="ProdOverlay" Source="overlays\appsettings.Production.json" />

  <!-- Deep-merge an overlay file onto the root document ($) -->
  <Json:JsonFile
    Id="ApplyProdOverlay"
    File="[#BaseSettings]"
    ElementPath="$"
    Action="mergeFile"
    Value="[#ProdOverlay]"
    Condition="TARGET_ENV = &quot;Production&quot;" />

  <!-- Inline RFC 7396 patch (null removes DeprecatedKey) -->
  <Json:JsonFile
    Id="PatchCacheSection"
    File="[#BaseSettings]"
    ElementPath="$.Cache"
    Action="mergeJson"
    Formatted="no"
    Value='{"Enabled":true,"TtlSeconds":300,"DeprecatedKey":null}' />
</Component>
```

---

## 4. Editing JSONC Files with Comments & Trailing Commas

VS Code `settings.json`, `tsconfig.json`, and hand-edited `appsettings.json` files often contain `//` or `/* */` comments and trailing commas. Enable `AllowComments="yes"`:

```xml
<Json:JsonFile
  Id="UpdateVsCodeSetting"
  File="[INSTALLFOLDER]settings.json"
  ElementPath="$.editor.formatOnSave"
  Value="true"
  ValueType="boolean"
  AllowComments="yes"
  CreateIfMissing="yes" />
```

> **Note**: Comments are stripped when the file is written back to disk.

---

## 5. Creating a JSON Config File from Scratch

Use `CreateFile="yes"` to initialize a missing file (and any missing parent directories) with `{}` (or `[]` for root array actions). If the MSI rolls back, the newly created file is automatically deleted.

```xml
<Json:JsonTransaction
  Id="BootstrapConfig"
  File="[CommonAppDataFolder]Contoso\MyApp\runtime.json"
  CreateFile="yes"
  CreateIfMissing="yes">

  <Json:JsonFile Id="InitVersion" ElementPath="$.Version" Value="8.0" ValueType="string" />
  <Json:JsonFile Id="InitPort" ElementPath="$.Server.Port" Value="8443" ValueType="number" />
  <Json:JsonFile Id="InitEnabled" ElementPath="$.Server.TlsEnabled" Value="true" ValueType="boolean" />
</Json:JsonTransaction>
```

---

## 6. Managing Arrays (CORS Origins, Plugin Lists, IP Allowlists)

```xml
<Json:JsonTransaction Id="CorsAndPlugins" File="[#AppSettings]" BaseSequence="10">
  <!-- Append a new CORS origin -->
  <Json:JsonFile
    Id="AddOrigin"
    ElementPath="$.Cors.AllowedOrigins"
    Action="appendArray"
    Value="https://portal.example.com" />

  <!-- Deduplicate the origins array so repairs/upgrades don't create duplicates -->
  <Json:JsonFile
    Id="DedupOrigins"
    ElementPath="$.Cors.AllowedOrigins"
    Action="distinctValues" />

  <!-- Insert a high-priority plugin at index 0 -->
  <Json:JsonFile
    Id="PrependPlugin"
    ElementPath="$.Plugins"
    Action="insertArray"
    Index="0"
    Value="AuthPlugin" />

  <!-- Remove a retired IP from an allowlist by value -->
  <Json:JsonFile
    Id="RemoveLegacyIp"
    ElementPath="$.Security.IpAllowlist"
    Action="removeArrayElement"
    Value="10.0.0.5" />

  <!-- Remove elements matching a JSONPath filter (omit Value) -->
  <Json:JsonFile
    Id="RemoveDisabledPlugins"
    ElementPath="$.Plugins[\[]?(@.Enabled == false)[\]]"
    Action="removeArrayElement" />
</Json:JsonTransaction>
```

---

## 7. Conditional & Multi-Environment Installs

Use row-level `Condition`, `OnlyIfExists`, and `OnlyIfNotExists` to avoid splitting a file across multiple `<Component>` elements:

```xml
<Json:JsonTransaction Id="EnvRules" File="[#AppSettings]">
  <!-- Only set default if user hasn't already defined it -->
  <Json:JsonFile
    Id="DefaultRegion"
    ElementPath="$.Cloud.Region"
    Value="eastus"
    OnlyIfNotExists="yes"
    CreateIfMissing="yes" />

  <!-- Only update if the key already exists in the file -->
  <Json:JsonFile
    Id="UpdateEndpoint"
    ElementPath="$.Cloud.Endpoint"
    Value="[CLOUD_ENDPOINT]"
    OnlyIfExists="yes"
    Condition="CLOUD_ENDPOINT" />

  <!-- Only apply on production installs -->
  <Json:JsonFile
    Id="StrictTls"
    ElementPath="$.Security.RequireTls13"
    Value="true"
    ValueType="boolean"
    Condition="ENVIRONMENT = &quot;Production&quot;" />
</Json:JsonTransaction>
```

---

## 8. Uninstall Cleanup & Restoring Original Configs

### Option A: Remove entries added to a shared config file (`On="uninstall"`)

```xml
<Component Id="SharedPluginRegistration" Directory="INSTALLFOLDER">
  <Json:JsonFile
    Id="RegisterPlugin"
    File="[CommonAppDataFolder]HostApp\plugins.json"
    ElementPath="$.Plugins"
    Action="appendArray"
    Value="MyExtension"
    On="install" />

  <Json:JsonFile
    Id="UnregisterPlugin"
    File="[CommonAppDataFolder]HostApp\plugins.json"
    ElementPath="$.Plugins"
    Action="removeArrayElement"
    Value="MyExtension"
    On="uninstall"
    OnlyIfExists="yes" />
</Component>
```

### Option B: Snapshot original file and restore verbatim on uninstall

```xml
<Json:JsonFile
  Id="ConfigureSharedHost"
  File="[CommonAppDataFolder]HostApp\config.json"
  ElementPath="$.Integration.Enabled"
  Value="true"
  ValueType="boolean"
  CreateBackup="yes"
  BackupSuffix=".myapp.bak"
  RestoreOnUninstall="yes" />
```

---

## 9. Handling Secrets Safely

Always combine `Hidden="yes"` on the MSI `<Property>` with `Sensitive="yes"` on `<Json:JsonFile>` / composite elements:

```xml
<Property Id="API_SECRET" Hidden="yes" />

<Json:JsonFile
  Id="WriteApiSecret"
  File="[#AppSettings]"
  ElementPath="$.Auth.ApiSecret"
  Value="[API_SECRET]"
  Sensitive="yes" />
```

See [Security and Secrets](Security-and-Secrets) for full details on file-level snapshot masking and bind-time `WIX7008` checks.

---

## 10. Literal Brackets, Regexes, and JSON Arrays (`Formatted="no"`)

When writing values containing `[` and `]` (JSON arrays, regular expressions, bracketed tokens) that do not need MSI property expansion, use `Formatted="no"`:

```xml
<Json:JsonFile
  Id="SetRegexFilter"
  File="[#AppSettings]"
  ElementPath="$.Validation.CodePattern"
  Value="^[A-Z]{2}-[0-9]{4}$"
  ValueType="string"
  Formatted="no" />

<Json:JsonFile
  Id="SetDefaultScopes"
  File="[#AppSettings]"
  ElementPath="$.Auth.Scopes"
  Action="replaceJsonValue"
  Value='["openid","profile","api.read"]'
  Formatted="no" />
```
