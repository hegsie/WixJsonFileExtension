using WixToolset.Data.WindowsInstaller;

namespace Hegsie.Wix.JsonExtension.Table
{
	public static class JsonFileTableDefinitions
	{
		public static readonly TableDefinition JsonFile = new TableDefinition(
			"WixJsonFile",
			JsonFileDefinitions.JsonFile,
			new[]
			{
				new ColumnDefinition("JsonConfig", ColumnType.String, 72, primaryKey: true, nullable: false, ColumnCategory.Identifier, description: "Primary key, non-localized token.", modularizeType: ColumnModularizeType.Column),
				new ColumnDefinition("File", ColumnType.String, 0, primaryKey: false, nullable: true, ColumnCategory.Formatted, description: "The .json file in which to write the information", modularizeType: ColumnModularizeType.Property),
				new ColumnDefinition("ElementPath", ColumnType.String, 0, primaryKey: false, nullable: false, ColumnCategory.Formatted, description: "ElementPath used as target for manipulating json file", modularizeType: ColumnModularizeType.Property),
				new ColumnDefinition("Value", ColumnType.String, 0, primaryKey: false, nullable: true, ColumnCategory.Formatted, description: "Value used to set into the specified json file", modularizeType: ColumnModularizeType.Property),
				new ColumnDefinition("DefaultValue", ColumnType.String, 0, primaryKey: false, nullable: true, ColumnCategory.Formatted, description: "Default Value used to load into a property in a readValue action when unable to locate json value", modularizeType: ColumnModularizeType.Property),
				new ColumnDefinition("Flags", ColumnType.Number, 4, primaryKey: false, nullable: false, ColumnCategory.Unknown, minValue: 0, maxValue: int.MaxValue,
				description: "Action flags: deleteValue=1, setValue=2, replaceJsonValue=4, createJsonPointerValue=8, " +
				            "readValue=16, appendArray=32, insertArray=64, removeArrayElement=128, validateSchema=256, " +
				            "distinctValues=512, onlyIfExists=1024, createBackup=2048, restoreOnUninstall=4096, rawValue=8192, " +
				            "sensitive=16384, onlyIfNotExists=32768, mergeJson=65536, mergeFile=131072, allowComments=262144, " +
				            "createFile=524288, createIfMissing=1048576"),
				new ColumnDefinition("Component_", ColumnType.String, 72, primaryKey: false, nullable: false, ColumnCategory.Identifier, keyTable: "Component", keyColumn: 1, description: "Foreign key, Component used to determine install state", modularizeType: ColumnModularizeType.Column),
				new ColumnDefinition("Sequence", ColumnType.Number, 2, primaryKey: false, nullable: true, ColumnCategory.Unknown, description: "Order to execute the JSON file modifications."),
				new ColumnDefinition("Property", ColumnType.String, 0, primaryKey: false, nullable: true, ColumnCategory.Identifier, description: "Property to load the json value into when executing a readValue action", modularizeType: ColumnModularizeType.Column),
				new ColumnDefinition("Index", ColumnType.Number, 4, primaryKey: false, nullable: true, ColumnCategory.Unknown, description: "Index for array insert operations. -1 or omitted means append to end."),
				new ColumnDefinition("SchemaFile", ColumnType.String, 0, primaryKey: false, nullable: true, ColumnCategory.Formatted, description: "Path to JSON schema file for validation", modularizeType: ColumnModularizeType.Property),
				new ColumnDefinition("On", ColumnType.Number, 2, primaryKey: false, nullable: true, ColumnCategory.Unknown, minValue: 1, maxValue: 3, description: "When the operation runs: install=1, uninstall=2, both=3. Null is treated as install."),
				new ColumnDefinition("BackupSuffix", ColumnType.String, 0, primaryKey: false, nullable: true, ColumnCategory.Formatted, description: "Suffix of the backup file taken before the first change when createBackup=2048 is set (default .wixbak).", modularizeType: ColumnModularizeType.Property),
				new ColumnDefinition("ValueType", ColumnType.Number, 2, primaryKey: false, nullable: true, ColumnCategory.Unknown, minValue: 0, maxValue: 6, description: "How Value is converted: auto=0 (null), string=1, number=2, boolean=3, null=4, json=5, date=6."),
				new ColumnDefinition("Culture", ColumnType.String, 0, primaryKey: false, nullable: true, ColumnCategory.Formatted, description: "Culture name (e.g. de-DE) used to parse number and date values.", modularizeType: ColumnModularizeType.Property),
				new ColumnDefinition("Condition", ColumnType.String, 255, primaryKey: false, nullable: true, ColumnCategory.Condition, description: "Optional MSI condition evaluated per row; false skips the row.", modularizeType: ColumnModularizeType.Condition),
			},
			symbolIdIsPrimaryKey: true
		);

		public static readonly TableDefinition[] All = new[]
		{
			JsonFile,
		};
	}
}
