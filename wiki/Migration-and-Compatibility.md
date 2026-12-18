# Migration and Compatibility

## WiX Toolset Compatibility Matrix

WixJsonFileExtension v8.0 ships four compiled extension assemblies inside a single NuGet package (`wixext4/`, `wixext5/`, `wixext6/`, `wixext7/`), all targeting `.NET Standard 2.0` and sharing the same multi-architecture `wixlib`. WiX automatically loads the folder matching your SDK major version.

| WiX Toolset | Package Folder | Status | Notes |
|---|---|---|---|
| **WiX 7.x** | `wixext7/` | Supported | Built against WiX 7.0.0. Requires accepting the WiX 7 OSMF EULA (`wix eula` or `-p:AcceptEula=wix7`). |
| **WiX 6.x** | `wixext6/` | Supported | Built against WiX 6.0.1. |
| **WiX 5.x** | `wixext5/` | Supported | Built against WiX 5.0.2. |
| **WiX 4.x** | `wixext4/` | Supported | Built against WiX 4.0.6. |
| WiX 3.x | — | Not supported | Legacy unmaintained v3.11 build is available at `hegsie/WixJsonExtension` v1.0. |

## Installer Architecture Support

The native custom action DLL (`jsonca.dll`) is packaged for all three Windows Installer architectures and automatically referenced based on your package's platform:

| Platform | Custom Action Suffix | Status |
|---|---|---|
| **x64** | `_X64` | Supported |
| **x86** | `_X86` | Supported |
| **ARM64** | `_A64` | Supported |

## Upgrading from v7.x to v8.0

Upgrading from v7.x to v8.0 is straightforward — existing `<Json:JsonFile>`, `<Json:JsonTransaction>`, `<Json:AppSettings>`, `<Json:ConnectionString>`, and `<Json:LoggingLevel>` authoring continues to work, with the following notable improvements and behavior checks:

1. **Bump the NuGet package version**:
   ```xml
   <PackageReference Include="WixJsonFileExtension" Version="8.0.0" />
   ```
2. **Check for new bind-time warning `WIX7008`**:
   - If you have any `Sensitive="yes"` element referencing a declared `<Property>` without `Hidden="yes"`, v8.0 now emits warning `WIX7008`. Add `Hidden="yes"` to those properties.
3. **Check for new compile-time warning `WIX7009`**:
   - If you have `Formatted="no"` with a property-like token `[TOKEN]` in `Value`, v8.0 warns that `[TOKEN]` will be written literally.
4. **Simplify existing upgrade preservation**:
   - Manual `readValue` + `setValue` pairs for object subtrees can be replaced with `<Json:PreserveSettings>`.
5. **Simplify repeated attributes**:
   - Move shared `SchemaFile`, `CreateBackup`, `BackupSuffix`, `RestoreOnUninstall`, `On`, `Sensitive`, `OnlyIfExists`, `OnlyIfNotExists`, `AllowComments`, `CreateFile`, `CreateIfMissing`, and `Condition` attributes up to `<Json:JsonTransaction>`.
6. **Leverage new v8.0 capabilities**:
   - `Action="mergeJson"` and `Action="mergeFile"` for RFC 7396 deep merging.
   - `AllowComments="yes"` for JSONC files.
   - `CreateFile="yes"` and `CreateIfMissing="yes"` for bootstrapping files and nested paths.
   - `OnlyIfNotExists="yes"` for non-destructive defaults.
   - `Condition="..."` for row-level conditional execution without extra `<Component>` blocks.
   - Automatic per-file batching and end-of-batch schema validation.

## XML / XSD IntelliSense Setup

The NuGet package includes `schemas/json.xsd` for full design-time validation and hover tooltips.

### Visual Studio
Visual Studio automatically discovers `json.xsd` from the NuGet package as soon as you declare the namespace in your `.wxs` file:

```xml
<Wix xmlns="http://wixtoolset.org/schemas/v4/wxs"
     xmlns:Json="http://schemas.hegsie.com/wix/JsonExtension">
```

### VS Code
1. Install the **Red Hat XML** extension (`redhat.vscode-xml`).
2. Create an XML catalog file (e.g., `.vscode/wix-catalog.xml`) pointing to the package's `schemas/json.xsd`:
   ```xml
   <?xml version="1.0" encoding="UTF-8"?>
   <catalog xmlns="urn:oasis:names:tc:entity:xmlns:xml:catalog">
     <uri
       name="http://schemas.hegsie.com/wix/JsonExtension"
       uri="~/.nuget/packages/wixjsonfileextension/8.0.0/schemas/json.xsd" />
   </catalog>
   ```
3. Register the catalog in `.vscode/settings.json`:
   ```json
   {
     "xml.catalogs": [
       ".vscode/wix-catalog.xml"
     ]
   }
   ```
