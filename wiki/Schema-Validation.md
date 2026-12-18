# Schema Validation

WixJsonFileExtension supports built-in JSON Schema validation via `jsoncons::jsonschema` to prevent malformed or out-of-range configuration values from reaching production.

## Supported JSON Schema Drafts & Keywords

The validator selects the draft from the schema's `$schema` URI and defaults to **Draft 2020-12** when `$schema` is omitted:

- **Draft 4**
- **Draft 6**
- **Draft 7**
- **Draft 2019-09**
- **Draft 2020-12** *(default)*

Supported keywords include:
- `type`, `properties`, `patternProperties`, `additionalProperties`, `required`
- `items`, `prefixItems`, `minItems`, `maxItems`, `uniqueItems`
- `enum`, `const`, `pattern`, `minLength`, `maxLength`, `format`
- `minimum`, `maximum`, `exclusiveMinimum`, `exclusiveMaximum`, `multipleOf`
- Local `$ref` within the schema document
- Combinators and conditionals: `allOf`, `anyOf`, `oneOf`, `not`, `if` / `then` / `else`

## Authoring Schema Validation

Set `SchemaFile` on an individual `<Json:JsonFile>` or once on a `<Json:JsonTransaction>` so all child writes inherit it:

```xml
<Component Id="AppConfig" Directory="INSTALLFOLDER">
  <File Id="AppSettings" Source="appsettings.json" />
  <File Id="AppSettingsSchema" Source="appsettings.schema.json" />

  <Json:JsonTransaction
    Id="ValidatedConfig"
    File="[#AppSettings]"
    SchemaFile="[#AppSettingsSchema]">

    <Json:JsonFile Id="SetPort" ElementPath="$.Server.Port" Value="[SERVER_PORT]" ValueType="number" />
    <Json:JsonFile Id="SetEnv" ElementPath="$.Environment" Value="[APP_ENV]" ValueType="string" />
  </Json:JsonTransaction>
</Component>
```

### Example Schema (`appsettings.schema.json`)

```json
{
  "$schema": "https://json-schema.org/draft/2020-12/schema",
  "type": "object",
  "required": ["Environment", "Server"],
  "properties": {
    "Environment": {
      "type": "string",
      "enum": ["Development", "Staging", "Production"]
    },
    "Server": {
      "type": "object",
      "required": ["Port"],
      "properties": {
        "Port": {
          "type": "integer",
          "minimum": 1,
          "maximum": 65535
        }
      }
    }
  }
}
```

## Batched End-of-File Validation

When multiple consecutive deferred write operations target the same JSON file, `ExecJsonFile` executes them in an in-memory batch (`ScopedJsonFileBatch`):

1. All consecutive transforms for that file run in memory first.
2. Each **unique** `SchemaFile` referenced by the batch is validated **once** against the final resulting document before committing.
3. This allows intermediate operations to temporarily leave the document in a transitional state (for example, adding two mutually required keys in separate rows) without causing false schema failures.
4. If validation fails, the batch is **not committed** to disk, MSI error **25534** (`msierrJsonFileSchemaFailed`) is raised, and Windows Installer rolls back the entire transaction.

## Failure Logging & Sensitive Masking

When validation fails, up to **25 violations** are written to the MSI log with their JSON Pointer instance location, schema keyword, and message (followed by a count of any remaining violations):

```text
Schema violation at '/Server/Port' (maximum): 99999 is greater than the maximum of 65535
JSON schema validation failed with 1 violation(s)
```

If the target file is touched by **any** `Sensitive="yes"` row, schema violation instance locations and messages are masked as `******` so secret values (such as enum/pattern/const failures on a secret field) are never leaked into the MSI log:

```text
Schema violation at '******' (minLength): ******
```

## Pre-Validating Schemas Outside MSI

You can validate a JSON file against a schema locally or in CI using `jsoncli.exe`:

```powershell
jsoncli.exe validateSchema appsettings.json appsettings.schema.json
```

See [CLI Tool (jsoncli)](CLI-Tool-jsoncli) for more options.
