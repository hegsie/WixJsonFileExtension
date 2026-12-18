namespace Hegsie.Wix.JsonExtension
{
	internal enum JsonFlags
	{
		DeleteValue = 1,
		SetValue = 2,
		ReplaceJsonValue = 4,
		CreateJsonPointerValue = 8,
		ReadValue = 16,
		AppendArray = 32,
		InsertArray = 64,
		RemoveArrayElement = 128,
		ValidateSchema = 256,
		DistinctValues = 512,
		OnlyIfExists = 1024,
		// Modifiers (not actions): back the file up before the first change in a transaction, and
		// put that backup back when the component is uninstalled.
		CreateBackup = 2048,
		RestoreOnUninstall = 4096,
		// Formatted="no": the custom action reads Value literally instead of MSI-formatting it.
		RawValue = 8192,
		// Sensitive="yes": mask Value and before/after snapshots in MSI and transform logs.
		Sensitive = 16384,
		// OnlyIfNotExists="yes": skip write operations when the target path already exists.
		OnlyIfNotExists = 32768,
		// Deep merge actions (RFC 7396 JSON Merge Patch)
		MergeJson = 65536,
		MergeFile = 131072,
		// AllowComments="yes": strip // and /* */ comments and trailing commas before parsing.
		AllowComments = 262144,
		// CreateFile="yes": initialize a missing target JSON file before applying write operations.
		CreateFile = 524288,
		// CreateIfMissing="yes": create missing intermediate objects on deterministic setValue JSONPath.
		CreateIfMissing = 1048576
	}
}
