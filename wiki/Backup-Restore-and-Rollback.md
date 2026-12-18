# Backup, Restore, and Rollback

WixJsonFileExtension is designed so a failed installation, power loss, or transient antivirus lock never leaves a configuration file half-written or corrupted.

## Formatting, Key Order, and Encoding Preservation

Every file rewrite preserves the original file's conventions:
- **Key order**: Uses `jsoncons::ojson` (order-preserving JSON) so object keys stay in their original order instead of being alphabetically re-sorted.
- **Formatting**: Auto-detects indentation unit (tabs, 2 spaces, 4 spaces, etc.), line endings (`CRLF` vs `LF`), and trailing newline.
- **Encoding & BOM**: Detects and preserves `UTF-8`, `UTF-8 with BOM`, `UTF-16LE`, and `UTF-16BE`.
- **Long paths**: Automatically applies Windows extended-length prefixes (`\\?\` / `\\?\UNC\`) for paths approaching or exceeding `MAX_PATH`.
- **Transient lock retries**: Retries file reads/writes up to 5 times with exponential backoff (starting at 25 ms) on `ERROR_SHARING_VIOLATION`, `ERROR_LOCK_VIOLATION`, and `ERROR_ACCESS_DENIED`.

## Atomic File Writes & Per-File Batching

1. **Per-file batching**: Consecutive deferred operations targeting the same file are grouped in a `ScopedJsonFileBatch`. The file is parsed once into memory, all transforms execute in sequence, unique schemas are validated once, and the final result is written once.
2. **Atomic replacement**: Output is written to a temporary file next to the target and swapped in atomically (`ReplaceFileW` for existing files, or move for newly created files), preventing partial writes.

## MSI Transactional Rollback (`WixExecJsonFileRollback`)

Before scheduling deferred edits, `SchedJsonFile` (and `SchedJsonFileUninstall`) captures each unique target file once into `WixExecJsonFileRollback_<arch>` `CustomActionData`:

| Pre-Transaction State | Rollback Action | Behavior if Install Fails or Cancels |
|---|---|---|
| Existing non-empty file | `JSON_ROLLBACK_RESTORE` | Restores the exact original byte stream and preserves the file's modified timestamp. |
| Existing 0-byte file | `JSON_ROLLBACK_RESTORE_EMPTY` | Recreates an empty 0-byte file. |
| Missing file + `CreateFile="yes"` | `JSON_ROLLBACK_DELETE` | Deletes the newly created file. |

> During `JSONEXT_DRYRUN=1`, no files are modified and no rollback data is scheduled.

## Persistent Backups (`CreateBackup` / `BackupSuffix` / `RestoreOnUninstall`)

MSI rollback only protects the active installation transaction. If you want a persistent backup of the original file on disk (for administrators or clean uninstall of a shared file), use `CreateBackup="yes"`:

```xml
<Json:JsonTransaction
  Id="SharedConfigEdits"
  File="[CommonAppDataFolder]SharedHost\config.json"
  CreateBackup="yes"
  BackupSuffix=".myproduct.bak"
  RestoreOnUninstall="yes">

  <Json:JsonFile Id="EnablePlugin" ElementPath="$.Plugin.Enabled" Value="true" ValueType="boolean" />
  <Json:JsonFile Id="SetEndpoint" ElementPath="$.Plugin.Url" Value="[PLUGIN_URL]" />
</Json:JsonTransaction>
```

### Lifecycle Across Install, Repair, Upgrade, and Uninstall

| Event | Behavior |
|---|---|
| **First Install** | Before the first modification to `<File>`, copies `<File>` to `<File><BackupSuffix>` (default `.wixbak`). |
| **Repair / Reinstall** | If `<File><BackupSuffix>` already exists, it is **not overwritten**, preserving the true pre-extension original. |
| **Major Upgrade** | With default `afterInstallValidate` scheduling, the old package's uninstall runs first. If `RestoreOnUninstall="yes"` was authored, the old package restores the backup (and removes it), and the new package then creates a fresh backup before applying its edits. |
| **Uninstall (`RestoreOnUninstall="no"`)** | The backup file is left in place on disk for administrators. |
| **Uninstall (`RestoreOnUninstall="yes"`)** | Before `RemoveFiles` and before any `On="uninstall"` rows for that file, copies `<File><BackupSuffix>` back over `<File>` and deletes `<File><BackupSuffix>`. If no backup exists, the restore is skipped cleanly. |

> **Note**: `BackupSuffix` and `RestoreOnUninstall` require `CreateBackup="yes"` (either on the element or inherited from `<Json:JsonTransaction>`), otherwise the compiler reports an error. `RestoreOnUninstall="yes"` is only meaningful for files that outlive the component (such as shared or permanent config files); files owned by the uninstalling component are deleted during `RemoveFiles`.
