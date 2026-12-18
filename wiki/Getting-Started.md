# Getting Started

This guide walks through installing **WixJsonFileExtension v8.0**, authoring your first `appsettings.json` modification, escaping MSI formatting characters, and verifying execution with an MSI log.

## 1. Install the NuGet Package

WixJsonFileExtension ships as a single NuGet package containing extension assemblies for **WiX 4, 5, 6, and 7** (`wixext4/`, `wixext5/`, `wixext6/`, `wixext7/`) and native custom action DLLs for **x64, x86, and ARM64**. WiX automatically selects the matching assembly and platform binary.

### .NET CLI
```powershell
dotnet add package WixJsonFileExtension
```

### `.wixproj` PackageReference
```xml
<Project Sdk="WixToolset.Sdk/6.0.1">
  <ItemGroup>
    <PackageReference Include="WixJsonFileExtension" Version="8.0.0" />
  </ItemGroup>
</Project>
```

> **WiX 7 note**: WiX v7 requires accepting the Open Source Maintenance Fee EULA once before building (`wix eula` or `dotnet build -p:AcceptEula=wix7`).

## 2. Declare the XML Namespace

Add `xmlns:Json="http://schemas.hegsie.com/wix/JsonExtension"` to your `<Wix>` root element:

```xml
<Wix xmlns="http://wixtoolset.org/schemas/v4/wxs"
     xmlns:Json="http://schemas.hegsie.com/wix/JsonExtension">
```

> The `http://wixtoolset.org/schemas/v4/wxs` WiX namespace is used across WiX v4, v5, v6, and v7 projects.

## 3. Author Your First `appsettings.json` Edit

Place `<Json:JsonFile>` (or composite elements such as `<Json:AppSettings>`) inside the `<Component>` that owns or configures the JSON file:

```xml
<Wix xmlns="http://wixtoolset.org/schemas/v4/wxs"
     xmlns:Json="http://schemas.hegsie.com/wix/JsonExtension">
  <Fragment>
    <Property Id="API_BASE_URL" Value="https://api.example.com" />

    <Component Id="AppConfigComponent" Directory="INSTALLFOLDER">
      <File Id="AppSettingsJson" Name="appsettings.json" Source="appsettings.json" />

      <Json:JsonFile
        Id="SetApiBaseUrl"
        File="[#AppSettingsJson]"
        ElementPath="$.Api.BaseUrl"
        Value="[API_BASE_URL]"
        Action="setValue" />
    </Component>
  </Fragment>
</Wix>
```

### Choosing `File` References
- Use `[#FileId]` (for example `[#AppSettingsJson]`) when the file is installed by the same MSI.
- Use a formatted directory path (for example `[INSTALLFOLDER]appsettings.json`) for existing external files, or for `Action="readValue"` when reading a previously installed file before `InstallFiles`.

## 4. Escaping Square Brackets (`[` and `]`)

Windows Installer treats `[...]` in formatted fields (`ElementPath`, `Value`, `DefaultValue`, `File`, `SchemaFile`, `Culture`, `BackupSuffix`) as property references.

### In `ElementPath`
Whenever a JSONPath expression contains square brackets (array indices, wildcards, filters, or bracketed property names), escape `[` as `[\[]` and `]` as `[\]]`:

```xml
<!-- Target JSONPath: $.Endpoints[0].Url -->
<Json:JsonFile
  Id="SetFirstEndpoint"
  File="[#AppSettingsJson]"
  ElementPath="$.Endpoints[\[]0[\]].Url"
  Value="https://primary.example.com" />

<!-- Target JSONPath: $.Logging.LogLevel['Microsoft.AspNetCore'] -->
<Json:JsonFile
  Id="SetAspNetLogLevel"
  File="[#AppSettingsJson]"
  ElementPath="$.Logging.LogLevel[\[]'Microsoft.AspNetCore'[\]]"
  Value="Warning" />
```

If you forget to escape JSONPath brackets, the compiler emits warning **7002** (`UnescapedBracketsInElementPath`).

### In `Value`
You have two options when `Value` contains literal brackets (such as a JSON array `["a","b"]` or a regex):

1. **Recommended**: Set `Formatted="no"` so `Value` is taken literally with no MSI property expansion and no bracket escaping required:
   ```xml
   <Json:JsonFile
     Id="SetOrigins"
     File="[#AppSettingsJson]"
     ElementPath="$.Cors.Origins"
     Action="replaceJsonValue"
     Formatted="no"
     Value='["https://app.example.com","https://admin.example.com"]' />
   ```
2. **When mixing MSI properties and literal brackets**: Keep `Formatted="yes"` (the default) and escape only the literal brackets:
   ```xml
   <Json:JsonFile
     Id="SetOriginsWithProp"
     File="[#AppSettingsJson]"
     ElementPath="$.Cors.Origins"
     Action="replaceJsonValue"
     Value='[\[]"https://[APP_HOST]"[\]]' />
   ```

## 5. Build and Verify with `msiexec`

Build your installer as usual (`dotnet build`), then test it with verbose MSI logging and optional extension diagnostics:

```powershell
# Dry run first — logs all planned edits without modifying any files
msiexec /i MyProduct.msi API_BASE_URL="https://prod.example.com" JSONEXT_DRYRUN=1 JSONEXT_LOGLEVEL=verbose /l*v dryrun.log

# Real install with verbose MSI log
msiexec /i MyProduct.msi API_BASE_URL="https://prod.example.com" /l*v install.log
```

Search `install.log` for `WixJsonFile:` to inspect every scheduled and executed operation, before/after snapshots, and rollback capture.

## Next Steps

- Explore all 11 actions and modifiers in the [Actions Reference](Actions-Reference).
- Simplify `.NET` configs and upgrades with [Composite Elements and Transactions](Composite-Elements-and-Transactions).
- Copy production patterns from the [Real-World Use Cases and Cookbook](Real-World-Use-Cases-and-Cookbook).
- Test transforms locally without building an MSI using the [CLI Tool (jsoncli)](CLI-Tool-jsoncli).
