using System.Collections.Generic;
using System.Diagnostics;
using System.Linq;
using System.Text.RegularExpressions;
using System.Xml;
using System.Xml.Linq;
using Hegsie.Wix.JsonExtension.Table;
using WixToolset.Data;
using WixToolset.Data.Symbols;
using WixToolset.Extensibility;
using WixToolset.Extensibility.Data;

namespace Hegsie.Wix.JsonExtension
{
	internal sealed class JsonTransactionDefaults
	{
		public string File { get; set; }
		public string SchemaFile { get; set; }
		public bool? CreateBackup { get; set; }
		public string BackupSuffix { get; set; }
		public bool? RestoreOnUninstall { get; set; }
		public JsonTiming? On { get; set; }
		public bool? Sensitive { get; set; }
		public bool? OnlyIfExists { get; set; }
		public bool? OnlyIfNotExists { get; set; }
		public bool? AllowComments { get; set; }
		public bool? CreateFile { get; set; }
		public bool? CreateIfMissing { get; set; }
		public string Condition { get; set; }
	}

	public sealed class JsonCompiler : BaseCompilerExtension
	{
		// Compiled regex patterns for performance
		private static readonly Regex NumericIndexPattern = new Regex(@"^\d+$", RegexOptions.Compiled);
		private static readonly Regex PropertyReferencePattern = new Regex(@"\[([^\]]+)\]", RegexOptions.Compiled);

		// Elements without an explicit Sequence get an increasing default so operations on the
		// same file execute in authoring order instead of tying at Sequence=1 (which leaves the
		// execution order undefined - the custom action sorts by File, Sequence).
		private int _nextDefaultSequence = 1;

		/// <summary>
		/// Resolves the sequence for an element: the authored value wins, then a transaction
		/// override, then the next default. Future defaults always start above any sequence
		/// handed out here so unsequenced elements never tie with earlier ones.
		/// </summary>
		private int ResolveSequence(int? authoredSequence, int? sequenceOverride = null)
		{
			int sequence = authoredSequence ?? sequenceOverride ?? _nextDefaultSequence;
			if (sequence >= _nextDefaultSequence)
			{
				_nextDefaultSequence = sequence + 1;
			}
			return sequence;
		}

		public override XNamespace Namespace => "http://schemas.hegsie.com/wix/JsonExtension";

		/// <summary>
		/// Processes an element for the Compiler.
		/// </summary>
		/// <param name="sourceLineNumbers">Source line number for the parent element.</param>
		/// <param name="parentElement">Parent element of element to process.</param>
		/// <param name="element">Element to process.</param>
		/// <param name="contextValues">Extra information about the context in which this element is being parsed.</param>
		public override void ParseElement(Intermediate intermediate, IntermediateSection section, XElement parentElement,
			XElement element, IDictionary<string, string> context)
		{
			switch (parentElement.Name.LocalName)
			{
				case "Component":
					string componentId = context["ComponentId"];
					string directoryId = context["DirectoryId"];

					switch (element.Name.LocalName)
					{
						case "JsonFile":
							ParseJsonFileElement(intermediate, element, componentId, directoryId, section);
							break;
						case "JsonTransaction":
							ParseJsonTransactionElement(intermediate, element, componentId, directoryId, section);
							break;
						case "AppSettings":
							ParseAppSettingsElement(element, componentId, directoryId, section);
							break;
						case "ConnectionString":
							ParseConnectionStringElement(element, componentId, directoryId, section);
							break;
						case "LoggingLevel":
							ParseLoggingLevelElement(element, componentId, directoryId, section);
							break;
						case "PreserveSettings":
							ParsePreserveSettingsElement(element, componentId, directoryId, section);
							break;
						default:
							ParseHelper.UnexpectedElement(parentElement, element);
							break;
					}
					break;
				default:
					ParseHelper.UnexpectedElement(parentElement, element);
					break;
			}
		}

		/// <summary>
		/// Parses a WixJsonFile element.
		/// </summary>
		/// <param name="intermediate">Parent intermediate, needed to hand foreign-namespace
		/// attributes and elements to the extension that owns them.</param>
		/// <param name="node">Element to parse.</param>
		/// <param name="componentId">Identifier of parent component.</param>
		/// <param name="parentDirectory">Identifier of parent component's directory.</param>
		/// <param name="section"></param>
		private void ParseJsonFileElement(Intermediate intermediate, XElement node, string componentId, string parentDirectory,
			IntermediateSection section, JsonTransactionDefaults transactionDefaults = null, int? sequenceOverride = null)
		{
			var sourceLineNumbers = ParseHelper.GetSourceLineNumbers(node);
			Identifier id = null;
			string file = null;
			string elementPath = null;
			string value = null;
			string defaultValue = null;
			string property = null;
			string schemaFile = null;
			int flags = 0;
			int action = CompilerConstants.IntegerNotSet;
			int? sequence = null;
			int? index = null;
			JsonTiming? on = null;
			string backupSuffix = null;
			bool? createBackup = null;
			bool? restoreOnUninstall = null;
			bool? onlyIfExists = null;
			bool? onlyIfNotExists = null;
			bool? allowComments = null;
			bool? createFile = null;
			bool? createIfMissing = null;
			string condition = null;
			bool? sensitive = null;
			JsonValueType valueType = JsonValueType.Auto;
			string culture = null;
			bool formatted = true;

			if (node.Attributes().Any())
			{
				foreach (var attribute in node.Attributes())
				{
					if (string.IsNullOrEmpty(attribute.Name.NamespaceName) || Namespace == attribute.Name.Namespace)
					{
						switch (attribute.Name.LocalName)
						{
							case "Id":
								// Identifier for json file modification
								id = ParseHelper.GetAttributeIdentifier(sourceLineNumbers, attribute);
								break;
							case "File":
								// Path of the .json file to modify.
								file = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
								break;
							case "ElementPath":
								// The path to the element to be modified. The syntax (JSON Path or JSON Pointer) is implied by the Action:
								// createJsonPointerValue consumes a JSON Pointer, every other action consumes a JSON Path. Note that this is a
								// formatted field and therefore square brackets in the path must be escaped. In addition, JSON Path and Pointer
								// allow backslashes to escape characters, so literal backslashes must be doubled. The string is formatted by MSI
								// first, and the result is consumed as the JSON Path or Pointer.
								elementPath = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
								break;
							case "Value":
								// The value to set. May be one of the simple JSON types, or a JSON-formatted object. See the
								// <html:a href="http://msdn.microsoft.com/library/aa368609(VS.85).aspx" target="_blank">Formatted topic</html:a> for information how to escape square brackets in the value.
								value = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
								break;
							case "DefaultValue":
								// The value to set. May be one of the simple JSON types, or a JSON-formatted object. See the
								// <html:a href="http://msdn.microsoft.com/library/aa368609(VS.85).aspx" target="_blank">Formatted topic</html:a> for information how to escape square brackets in the value.
								defaultValue = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
								break;
							case "Action":
								// The type of modification to be made to the JSON file.
								action = ValidateAction(node, sourceLineNumbers, attribute, ref flags);
								break;
							case "On":
								// When the modification runs: while the component is being installed (default), while it
								// is being uninstalled, or both. The same Action and Value apply at each time; a revert is
								// authored as a separate JsonFile element with On="uninstall".
								string onValue = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
								if (TryParseOn(onValue, out JsonTiming parsedOn))
								{
									on = parsedOn;
								}
								else
								{
									Messaging.Write(ErrorMessages.IllegalAttributeValue(sourceLineNumbers, node.Name.ToString(),
										"On", onValue, OnInstall, OnUninstall, OnBoth));
								}
								break;
							case "Property":
								// The Windows Installer property that receives the value read from the JSON file. Used with the readValue action.
								property = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
								break;
							case "Sequence":
								// Specifies the order in which the modification is to be attempted on the JSON file.  It is important to ensure that new elements are created before you attempt to modify them.
								sequence = ToNullableInt(ParseHelper.GetAttributeValue(sourceLineNumbers, attribute));
								break;
							case "Index":
								// For array operations, specifies the index at which to insert or remove an element. For insertArray, -1 means append to the end.
								index = ToNullableInt(ParseHelper.GetAttributeValue(sourceLineNumbers, attribute));
								break;
							case "SchemaFile":
								// Optional path to a JSON schema file for validation. The JSON file will be validated against this schema after modifications.
								schemaFile = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
								break;
							case "Formatted":
								// Whether Value goes through MSI's Formatted processing (property and environment
								// variable expansion, [\[] escapes). "no" takes it literally, which is the only way
								// to author a value containing square brackets, such as a JSON array.
								formatted = !ParseYesNo(node, sourceLineNumbers, attribute, "Formatted", defaultYes: true) ? false : true;
								break;
							case "ValueType":
								// How Value is converted to JSON: auto (default), string, number, boolean, null, json, date.
								string valueTypeText = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
								if (!TryParseValueType(valueTypeText, out valueType))
								{
									Messaging.Write(ErrorMessages.IllegalAttributeValue(sourceLineNumbers, node.Name.ToString(),
										"ValueType", valueTypeText, "auto", "string", "number", "boolean", "null", "json", "date"));
								}
								break;
							case "Culture":
								// Culture whose conventions ValueType="number" (decimal and grouping separators) and
								// ValueType="date" (date order, separators) are parsed with, e.g. "de-DE". Formatted,
								// so it may come from a property.
								culture = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
								break;
							case "CreateBackup":
								// Copy the file to <File><BackupSuffix> before the first modification in a transaction,
								// unless that backup already exists, so an administrator can always get the original back.
								createBackup = ParseYesNo(node, sourceLineNumbers, attribute, "CreateBackup");
								break;
							case "BackupSuffix":
								// Suffix of the backup file. Requires CreateBackup="yes"; defaults to ".wixbak".
								backupSuffix = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
								break;
							case "RestoreOnUninstall":
								// When the component is uninstalled, copy the backup back over the file (and remove the
								// backup) before any uninstall-time modifications run. Requires CreateBackup="yes".
								restoreOnUninstall = ParseYesNo(node, sourceLineNumbers, attribute, "RestoreOnUninstall");
								break;
							case "OnlyIfExists":
								// Optional attribute to only perform the action if the element path already exists
								onlyIfExists = ParseYesNo(node, sourceLineNumbers, attribute, "OnlyIfExists");
								break;
							case "OnlyIfNotExists":
								// Optional attribute to only perform the action if the element path does not already exist
								onlyIfNotExists = ParseYesNo(node, sourceLineNumbers, attribute, "OnlyIfNotExists");
								break;
							case "AllowComments":
								// Accept // and /* */ comments and trailing commas when parsing JSONC configuration files
								allowComments = ParseYesNo(node, sourceLineNumbers, attribute, "AllowComments");
								break;
							case "CreateFile":
								// Initialize a missing target JSON file with {} (or [] for root array actions) before applying
								createFile = ParseYesNo(node, sourceLineNumbers, attribute, "CreateFile");
								break;
							case "CreateIfMissing":
								// Create missing intermediate objects on deterministic setValue JSONPath expressions
								createIfMissing = ParseYesNo(node, sourceLineNumbers, attribute, "CreateIfMissing");
								break;
							case "Condition":
								// Optional row-level MSI condition evaluated via MsiEvaluateConditionW
								condition = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
								break;
							case "Sensitive":
								// Mask the value and before/after snapshots in MSI and transform logs while
								// still writing the original, unmasked value to the JSON file.
								sensitive = ParseYesNo(node, sourceLineNumbers, attribute, "Sensitive");
								break;
							default:
								ParseHelper.UnexpectedAttribute(node, attribute);
								break;
						}
					}
					else
					{
						// Attribute from another extension's namespace: let that extension parse it.
						// The core reports the "unhandled extension attribute" error when no loaded
						// extension owns the namespace.
						ParseHelper.ParseExtensionAttribute(Context.Extensions, intermediate, section, node, attribute);
					}
				}
			}

			if (CompilerConstants.IntegerNotSet == action)
			{
				// default is set value
				action = (int)JsonAction.SetValue;
				flags |= (int)JsonFlags.SetValue;
			}

			string rawValueBeforeEscape = value;
			if (!formatted)
			{
				// The Value column is validated by ICE03 as a Formatted string, so a literal value is
				// stored with MSI's bracket escapes ([\[] and [\]]), which is valid Formatted syntax. The
				// custom action reads raw values without formatting and undoes exactly this escaping.
				flags |= (int)JsonFlags.RawValue;
				value = EscapeBracketsForRawValue(value);
			}

			if (!string.IsNullOrEmpty(culture) && valueType != JsonValueType.Number && valueType != JsonValueType.Date)
			{
				Messaging.Write(ErrorMessages.IllegalAttributeWithoutOtherAttributes(sourceLineNumbers, node.Name.ToString(), "Culture", "ValueType"));
			}

			if (valueType != JsonValueType.Auto)
			{
				bool takesValue = action == (int)JsonAction.SetValue || action == (int)JsonAction.CreateJsonPointerValue ||
				                  action == (int)JsonAction.AppendArray || action == (int)JsonAction.InsertArray ||
				                  action == (int)JsonAction.RemoveArrayElement;
				if (!takesValue)
				{
					Messaging.Write(ErrorMessages.IllegalAttributeWithOtherAttribute(sourceLineNumbers, node.Name.ToString(), "ValueType", "Action"));
				}
			}

			// Apply values inherited from a parent JsonTransaction (child attributes always win).
			if (transactionDefaults != null)
			{
				if (string.IsNullOrEmpty(file) && !string.IsNullOrEmpty(transactionDefaults.File))
				{
					file = transactionDefaults.File;
				}
				if (string.IsNullOrEmpty(schemaFile) && !string.IsNullOrEmpty(transactionDefaults.SchemaFile))
				{
					schemaFile = transactionDefaults.SchemaFile;
				}
				if (!createBackup.HasValue && transactionDefaults.CreateBackup.HasValue)
				{
					createBackup = transactionDefaults.CreateBackup.Value;
				}
				if (!on.HasValue && transactionDefaults.On.HasValue)
				{
					on = transactionDefaults.On.Value;
				}
				if (!sensitive.HasValue && transactionDefaults.Sensitive.HasValue)
				{
					sensitive = transactionDefaults.Sensitive.Value;
				}
				if (!onlyIfExists.HasValue && transactionDefaults.OnlyIfExists.HasValue)
				{
					onlyIfExists = transactionDefaults.OnlyIfExists.Value;
				}
				if (!onlyIfNotExists.HasValue && transactionDefaults.OnlyIfNotExists.HasValue)
				{
					onlyIfNotExists = transactionDefaults.OnlyIfNotExists.Value;
				}
				if (!allowComments.HasValue && transactionDefaults.AllowComments.HasValue)
				{
					allowComments = transactionDefaults.AllowComments.Value;
				}
				if (!createFile.HasValue && transactionDefaults.CreateFile.HasValue)
				{
					createFile = transactionDefaults.CreateFile.Value;
				}
				if (!createIfMissing.HasValue && transactionDefaults.CreateIfMissing.HasValue &&
					action == (int)JsonAction.SetValue)
				{
					createIfMissing = transactionDefaults.CreateIfMissing.Value;
				}
				if (string.IsNullOrEmpty(condition) && !string.IsNullOrEmpty(transactionDefaults.Condition))
				{
					condition = transactionDefaults.Condition;
				}
			}

			JsonTiming resolvedOn = on ?? JsonTiming.Install;
			bool resolvedCreateBackup = createBackup ?? false;
			if (transactionDefaults != null && resolvedCreateBackup)
			{
				if (string.IsNullOrEmpty(backupSuffix) && !string.IsNullOrEmpty(transactionDefaults.BackupSuffix))
				{
					backupSuffix = transactionDefaults.BackupSuffix;
				}
				if (!restoreOnUninstall.HasValue && transactionDefaults.RestoreOnUninstall.HasValue)
				{
					restoreOnUninstall = transactionDefaults.RestoreOnUninstall.Value;
				}
			}
			bool resolvedRestoreOnUninstall = restoreOnUninstall ?? false;
			bool resolvedOnlyIfExists = onlyIfExists ?? false;
			bool resolvedOnlyIfNotExists = onlyIfNotExists ?? false;
			bool resolvedAllowComments = allowComments ?? false;
			bool resolvedCreateFile = createFile ?? false;
			bool resolvedCreateIfMissing = createIfMissing ?? false;
			bool resolvedSensitive = sensitive ?? false;

			if (!string.IsNullOrEmpty(schemaFile))
			{
				flags |= (int)JsonFlags.ValidateSchema;
			}
			if (resolvedOnlyIfExists)
			{
				flags |= (int)JsonFlags.OnlyIfExists;
			}
			if (resolvedOnlyIfNotExists)
			{
				flags |= (int)JsonFlags.OnlyIfNotExists;
			}
			if (resolvedAllowComments)
			{
				flags |= (int)JsonFlags.AllowComments;
			}
			if (resolvedCreateFile)
			{
				flags |= (int)JsonFlags.CreateFile;
			}
			if (resolvedCreateIfMissing)
			{
				flags |= (int)JsonFlags.CreateIfMissing;
			}
			if (resolvedSensitive)
			{
				flags |= (int)JsonFlags.Sensitive;
			}

			if (resolvedOnlyIfExists && resolvedOnlyIfNotExists)
			{
				Messaging.Write(ErrorMessages.IllegalAttributeWithOtherAttribute(sourceLineNumbers, node.Name.ToString(), "OnlyIfNotExists", "OnlyIfExists"));
			}

			if (resolvedCreateFile && resolvedOnlyIfExists)
			{
				Messaging.Write(ErrorMessages.IllegalAttributeWithOtherAttribute(sourceLineNumbers, node.Name.ToString(), "CreateFile", "OnlyIfExists"));
			}

			if (resolvedOnlyIfNotExists && action == (int)JsonAction.ReadValue)
			{
				Messaging.Write(ErrorMessages.IllegalAttributeWithOtherAttribute(sourceLineNumbers, node.Name.ToString(), "OnlyIfNotExists", "Action"));
			}

			if (resolvedCreateFile && action == (int)JsonAction.ReadValue)
			{
				Messaging.Write(ErrorMessages.IllegalAttributeWithOtherAttribute(sourceLineNumbers, node.Name.ToString(), "CreateFile", "Action"));
			}

			if (resolvedCreateIfMissing && action != (int)JsonAction.SetValue)
			{
				Messaging.Write(ErrorMessages.IllegalAttributeWithOtherAttribute(sourceLineNumbers, node.Name.ToString(), "CreateIfMissing", "Action"));
			}

			if (resolvedCreateIfMissing && resolvedOnlyIfExists)
			{
				Messaging.Write(ErrorMessages.IllegalAttributeWithOtherAttribute(sourceLineNumbers, node.Name.ToString(), "CreateIfMissing", "OnlyIfExists"));
			}

			if (resolvedCreateBackup)
			{
				flags |= (int)JsonFlags.CreateBackup;
				if (string.IsNullOrEmpty(backupSuffix))
				{
					backupSuffix = ".wixbak";
				}
				if (resolvedRestoreOnUninstall)
				{
					flags |= (int)JsonFlags.RestoreOnUninstall;
				}
			}
			else
			{
				if (!string.IsNullOrEmpty(backupSuffix))
				{
					Messaging.Write(ErrorMessages.IllegalAttributeWithoutOtherAttributes(sourceLineNumbers, node.Name.ToString(), "BackupSuffix", "CreateBackup"));
				}
				if (resolvedRestoreOnUninstall)
				{
					Messaging.Write(ErrorMessages.IllegalAttributeWithoutOtherAttributes(sourceLineNumbers, node.Name.ToString(), "RestoreOnUninstall", "CreateBackup"));
				}
				backupSuffix = null;
			}

			sequence = ResolveSequence(sequence, sequenceOverride);

			foreach (var child in node.Elements())
			{
				if (XmlNodeType.Element != child.NodeType)
				{
					continue;
				}

				if (child.Name.Namespace == Namespace)
				{
					Messaging.Write(ErrorMessages.UnexpectedElement(sourceLineNumbers, node.Name.ToString(), child.Name.ToString()));
				}
				else
				{
					// Child element from another extension's namespace: let that extension parse it.
					ParseHelper.ParseExtensionElement(Context.Extensions, intermediate, section, node, child);
				}
			}

			if (Messaging.EncounteredError)
			{
				return;
			}

			// Validate required attributes and common issues
			ValidateJsonFileElement(node, sourceLineNumbers, action, file, elementPath, formatted ? value : rawValueBeforeEscape, property, formatted, resolvedSensitive, section);

			if (Messaging.EncounteredError)
			{
				return;
			}

			var symbol = section.AddSymbol(new JsonFileSymbol(sourceLineNumbers, id)
			{
				File = file,
				ElementPath = elementPath,
				Value = value,
				DefaultValue = defaultValue,
				Flags = flags,
				ComponentRef = componentId,
				Sequence = sequence,
				Property = property,
				Index = index,
				SchemaFile = schemaFile,
				On = (int)resolvedOn,
				BackupSuffix = backupSuffix,
				ValueType = valueType == JsonValueType.Auto ? (int?)null : (int)valueType,
				Culture = string.IsNullOrEmpty(culture) ? null : culture,
				Condition = string.IsNullOrEmpty(condition) ? null : condition
			});

			// Each timing has its own immediate scheduling action because the two phases sit at
			// different points of the InstallExecuteSequence: install-time work runs after
			// InstallFiles, uninstall-time work must run before RemoveFiles while the target file
			// still exists. readValue is a single immediate action (after CostFinalize) that runs in
			// both phases and gates on the timing itself.
			const CustomActionPlatforms allPlatforms = CustomActionPlatforms.X86 | CustomActionPlatforms.X64 | CustomActionPlatforms.ARM64;
			if (action == (int)JsonAction.ReadValue)
			{
				ParseHelper.CreateCustomActionReference(sourceLineNumbers, section, "WixPropertyJsonFile", Context.Platform, allPlatforms);
			}
			else
			{
				if (resolvedOn.HasFlag(JsonTiming.Install))
				{
					ParseHelper.CreateCustomActionReference(sourceLineNumbers, section, "WixSchedJsonFile", Context.Platform, allPlatforms);
				}
				// The restore is itself an uninstall-time operation, whatever the row's own timing.
				if (resolvedOn.HasFlag(JsonTiming.Uninstall) || resolvedRestoreOnUninstall)
				{
					ParseHelper.CreateCustomActionReference(sourceLineNumbers, section, "WixSchedJsonFileUninstall", Context.Platform, allPlatforms);
				}
			}
		}

		/// <summary>
		/// Parses a yes/no attribute (accepting yes/no/true/false per wxs:YesNoTypeUnion),
		/// reporting anything else as an illegal value (which reads as the default).
		/// </summary>
		private bool ParseYesNo(XElement node, SourceLineNumber sourceLineNumbers, XAttribute attribute, string attributeName, bool defaultYes = false)
		{
			switch (ParseHelper.GetAttributeYesNoValue(sourceLineNumbers, attribute))
			{
				case YesNoType.Yes:
					return true;
				case YesNoType.No:
					return false;
				default:
					return defaultYes;
			}
		}

		/// <summary>
		/// Escapes square brackets the way Windows Installer's Formatted syntax does, so a literal
		/// value passes ICE03. Reversed by the custom action for Formatted="no" values.
		/// </summary>
		internal static string EscapeBracketsForRawValue(string value)
		{
			if (string.IsNullOrEmpty(value))
			{
				return value;
			}
			var sb = new System.Text.StringBuilder(value.Length + 8);
			foreach (char c in value)
			{
				if (c == '[') sb.Append("[\\[]");
				else if (c == ']') sb.Append("[\\]]");
				else sb.Append(c);
			}
			return sb.ToString();
		}

		/// <summary>
		/// Parses the ValueType attribute value. An empty value means auto.
		/// </summary>
		internal static bool TryParseValueType(string value, out JsonValueType valueType)
		{
			switch (value)
			{
				case null:
				case "":
				case "auto": valueType = JsonValueType.Auto; return true;
				case "string": valueType = JsonValueType.String; return true;
				case "number": valueType = JsonValueType.Number; return true;
				case "boolean": valueType = JsonValueType.Boolean; return true;
				case "null": valueType = JsonValueType.Null; return true;
				case "json": valueType = JsonValueType.Json; return true;
				case "date": valueType = JsonValueType.Date; return true;
				default: valueType = JsonValueType.Auto; return false;
			}
		}

		private const string OnInstall = "install";
		private const string OnUninstall = "uninstall";
		private const string OnBoth = "both";

		/// <summary>
		/// Parses the On attribute value. An empty value means the default (install).
		/// </summary>
		internal static bool TryParseOn(string value, out JsonTiming timing)
		{
			switch (value)
			{
				case null:
				case "":
				case OnInstall:
					timing = JsonTiming.Install;
					return true;
				case OnUninstall:
					timing = JsonTiming.Uninstall;
					return true;
				case OnBoth:
					timing = JsonTiming.Both;
					return true;
				default:
					timing = JsonTiming.Install;
					return false;
			}
		}

		private int ValidateAction(XElement node, SourceLineNumber sourceLineNumbers, XAttribute attribute,
			ref int flags)
		{
			const string ActionDeleteValue = "deleteValue";
			const string ActionSetValue = "setValue";
			const string ActionCreateValue = "createJsonPointerValue";
			const string ActionReplaceJsonValue = "replaceJsonValue";
			const string ActionReadValue = "readValue";
			const string ActionAppendArray = "appendArray";
			const string ActionInsertArray = "insertArray";
			const string ActionRemoveArrayElement = "removeArrayElement";
			const string ActionDistinctValues = "distinctValues";
			const string ActionMergeJson = "mergeJson";
			const string ActionMergeFile = "mergeFile";

			int action;
			string actionValue = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
			if (actionValue.Length == 0)
			{
				action = CompilerConstants.IllegalInteger;
			}
			else
			{
				switch (actionValue)
				{
					case ActionDeleteValue:
						flags |= (int)JsonFlags.DeleteValue;
						action = (int)JsonAction.DeleteValue;
						break;
					case ActionSetValue:
						flags |= (int)JsonFlags.SetValue;
						action = (int)JsonAction.SetValue;
						break;
					case ActionReplaceJsonValue:
						flags |= (int)JsonFlags.ReplaceJsonValue;
						action = (int)JsonAction.ReplaceJsonValue;
						break;
					case ActionCreateValue:
						flags |= (int)JsonFlags.CreateJsonPointerValue;
						action = (int)JsonAction.CreateJsonPointerValue;
						break;
					case ActionReadValue:
						flags |= (int)JsonFlags.ReadValue;
						action = (int)JsonAction.ReadValue;
						break;
					case ActionAppendArray:
						flags |= (int)JsonFlags.AppendArray;
						action = (int)JsonAction.AppendArray;
						break;
					case ActionInsertArray:
						flags |= (int)JsonFlags.InsertArray;
						action = (int)JsonAction.InsertArray;
						break;
					case ActionRemoveArrayElement:
						flags |= (int)JsonFlags.RemoveArrayElement;
						action = (int)JsonAction.RemoveArrayElement;
						break;
					case ActionDistinctValues:
						flags |= (int)JsonFlags.DistinctValues;
						action = (int)JsonAction.DistinctValues;
						break;
					case ActionMergeJson:
						flags |= (int)JsonFlags.MergeJson;
						action = (int)JsonAction.MergeJson;
						break;
					case ActionMergeFile:
						flags |= (int)JsonFlags.MergeFile;
						action = (int)JsonAction.MergeFile;
						break;
					default:
						Messaging.Write(ErrorMessages.IllegalAttributeValue(sourceLineNumbers, node.Name.ToString(),
							"Action", actionValue, ActionDeleteValue, ActionSetValue, ActionReplaceJsonValue, 
							ActionCreateValue, ActionReadValue, ActionAppendArray, ActionInsertArray, ActionRemoveArrayElement,
							ActionDistinctValues, ActionMergeJson, ActionMergeFile));
						action = CompilerConstants.IllegalInteger;
						break;
				}
			}

			return action;
		}

		public int? ToNullableInt(string s)
		{
			if (string.IsNullOrEmpty(s))
			{
				return null;
			}
			if (int.TryParse(s, out int i))
			{
				return i;
			}
			return null;
		}

		/// <summary>
		/// Validates the JsonFile element for common issues and required attributes.
		/// </summary>
		private void ValidateJsonFileElement(XElement node, SourceLineNumber sourceLineNumbers, int action, 
			string file, string elementPath, string value, string property,
			bool formatted, bool sensitive, IntermediateSection section)
		{
			// Validate required attributes based on action
			if (action == (int)JsonAction.ReadValue)
			{
				// readValue requires Property attribute
				if (string.IsNullOrEmpty(property))
				{
					Messaging.Write(ErrorMessages.ExpectedAttribute(sourceLineNumbers, node.Name.ToString(), "Property", "Action", "readValue"));
				}
				// Validate property name format (should be uppercase)
				else if (!string.IsNullOrEmpty(property))
				{
					if (property != property.ToUpperInvariant())
					{
						Messaging.Write(WarningMessages.PropertyNameShouldBeUppercase(sourceLineNumbers, node.Name.ToString(), property));
					}
				}
			}
			else if ((action == (int)JsonAction.SetValue || action == (int)JsonAction.ReplaceJsonValue || 
			         action == (int)JsonAction.CreateJsonPointerValue || action == (int)JsonAction.MergeJson ||
			         action == (int)JsonAction.MergeFile) && string.IsNullOrEmpty(value))
			{
				// These actions require Value attribute
				string actionName = action == (int)JsonAction.SetValue ? "setValue" :
				                   action == (int)JsonAction.ReplaceJsonValue ? "replaceJsonValue" :
				                   action == (int)JsonAction.CreateJsonPointerValue ? "createJsonPointerValue" :
				                   action == (int)JsonAction.MergeJson ? "mergeJson" : "mergeFile";
				Messaging.Write(ErrorMessages.ExpectedAttribute(sourceLineNumbers, node.Name.ToString(), "Value", "Action", actionName));
			}

			// Validate File attribute is present
			if (string.IsNullOrEmpty(file))
			{
				Messaging.Write(ErrorMessages.ExpectedAttribute(sourceLineNumbers, node.Name.ToString(), "File"));
			}

			// Validate ElementPath is present
			if (string.IsNullOrEmpty(elementPath))
			{
				Messaging.Write(ErrorMessages.ExpectedAttribute(sourceLineNumbers, node.Name.ToString(), "ElementPath"));
			}
			else
			{
				// Check for common JSONPath issues
				ValidateElementPath(node, sourceLineNumbers, elementPath, action);
			}

			// Validate property references in Value attribute
			if (!string.IsNullOrEmpty(value))
			{
				if (formatted)
				{
					ValidatePropertyReferences(node, sourceLineNumbers, value, "Value");
				}
				else
				{
					ValidateUnformattedPropertyReferences(node, sourceLineNumbers, value);
				}
			}

			// Validate property references in File attribute
			if (!string.IsNullOrEmpty(file))
			{
				ValidatePropertyReferences(node, sourceLineNumbers, file, "File");
			}
		}

		/// <summary>
		/// Validates the ElementPath for common issues.
		/// </summary>
		private void ValidateElementPath(XElement node, SourceLineNumber sourceLineNumbers, string elementPath, int action)
		{
			// Check if this is a JSONPointer path (starts with /) for createJsonPointerValue
			bool isJsonPointer = elementPath.StartsWith("/");

			if (action == (int)JsonAction.CreateJsonPointerValue)
			{
				// createJsonPointerValue should use JSONPointer syntax (starts with /)
				if (!isJsonPointer)
				{
					Messaging.Write(WarningMessages.ElementPathShouldStartWithSlash(sourceLineNumbers, node.Name.ToString(), "createJsonPointerValue"));
				}
			}
			else if (action == (int)JsonAction.MergeJson || action == (int)JsonAction.MergeFile)
			{
				// mergeJson and mergeFile accept either JSONPath ($) or JSON Pointer (/)
				if (!isJsonPointer && !elementPath.StartsWith("$"))
				{
					Messaging.Write(WarningMessages.ElementPathShouldStartWithDollar(sourceLineNumbers, node.Name.ToString()));
				}
				if (!isJsonPointer && ContainsUnescapedBrackets(elementPath))
				{
					Messaging.Write(WarningMessages.UnescapedBracketsInElementPath(sourceLineNumbers, node.Name.ToString(), elementPath));
				}
			}
			else
			{
				// Other actions should use JSONPath syntax (starts with $)
				if (isJsonPointer)
				{
					Messaging.Write(WarningMessages.ElementPathShouldStartWithDollar(sourceLineNumbers, node.Name.ToString()));
				}
				else if (!elementPath.StartsWith("$"))
				{
					Messaging.Write(WarningMessages.ElementPathShouldStartWithDollar(sourceLineNumbers, node.Name.ToString()));
				}

				// Check for unescaped square brackets (common mistake)
				if (ContainsUnescapedBrackets(elementPath))
				{
					Messaging.Write(WarningMessages.UnescapedBracketsInElementPath(sourceLineNumbers, node.Name.ToString(), elementPath));
				}
			}

			// Basic JSONPath syntax validation
			if (!isJsonPointer && elementPath.StartsWith("$"))
			{
				ValidateBasicJsonPathSyntax(node, sourceLineNumbers, elementPath);
			}
		}

		/// <summary>
		/// Checks if the path contains unescaped square brackets (MSI formatting issue).
		/// </summary>
		internal bool ContainsUnescapedBrackets(string path)
		{
			// Look for patterns like [0] or [*] that are not escaped as [\[]0[\]]
			// This is a simplified heuristic check that looks for likely JSONPath bracket expressions
			for (int i = 0; i < path.Length; i++)
			{
				if (path[i] == '[')
				{
					// Check if this is part of an escape sequence like [\[] or [\]]
					if (i + 3 < path.Length)
					{
						string sequence = path.Substring(i, 4);
						if (sequence == "[\\[]" || sequence == "[\\]]")
						{
							i += 3; // Skip the escape sequence
							continue;
						}
					}
					// Check if this is a property reference or JSONPath expression
					int closeIndex = path.IndexOf(']', i + 1);
					if (closeIndex > i)
					{
						string content = path.Substring(i + 1, closeIndex - i - 1);
						// JSONPath array indices are numeric, wildcards are *, or filter expressions start with ?
						// MSI properties are typically alphabetic or start with special chars like # ! $ %
						if (NumericIndexPattern.IsMatch(content) || content == "*" || 
						    (content.StartsWith("?") && content.Contains("@")))
						{
							return true; // Likely unescaped JSONPath bracket
						}
					}
				}
			}
			return false;
		}

		/// <summary>
		/// Performs basic JSONPath syntax validation.
		/// </summary>
		private void ValidateBasicJsonPathSyntax(XElement node, SourceLineNumber sourceLineNumbers, string jsonPath)
		{
			// Check for common syntax errors
			// This is not a complete JSONPath parser, just catches the most obvious mistakes

			// Check for invalid characters immediately after $
			if (jsonPath.StartsWith("$") && jsonPath.Length > 1 && jsonPath[1] != '.' && jsonPath[1] != '[')
			{
				Messaging.Write(WarningMessages.InvalidJsonPathSyntax(sourceLineNumbers, node.Name.ToString(), 
					jsonPath, "JSONPath should start with $ followed by . or ["));
			}

			// Check for unclosed brackets (even if escaped)
			int openBrackets = 0;
			bool inEscape = false;
			foreach (char c in jsonPath)
			{
				if (c == '\\')
				{
					inEscape = !inEscape;
					continue;
				}
				if (!inEscape)
				{
					if (c == '[') openBrackets++;
					if (c == ']') openBrackets--;
				}
				inEscape = false;
			}
			if (openBrackets != 0)
			{
				Messaging.Write(WarningMessages.UnmatchedBracketsInElementPath(sourceLineNumbers, node.Name.ToString()));
			}
		}

		/// <summary>
		/// Validates property references in attribute values.
		/// </summary>
		private void ValidatePropertyReferences(XElement node, SourceLineNumber sourceLineNumbers, string attributeValue, string attributeName)
		{
			// Find all property references [PROPERTY_NAME]
			var matches = PropertyReferencePattern.Matches(attributeValue);

			foreach (Match match in matches)
			{
				string propertyRef = match.Groups[1].Value;
				
				// Skip special references like [#FileId], [!ComponentId], [$DirectoryId], etc.
				if (propertyRef.StartsWith("#") || propertyRef.StartsWith("!") || 
				    propertyRef.StartsWith("$") || propertyRef.StartsWith("%"))
				{
					continue;
				}

				// Skip escaped brackets [\[] and [\]]
				if (propertyRef == "\\[" || propertyRef == "\\]")
				{
					continue;
				}

				// Check if property name is uppercase (MSI convention)
				if (propertyRef != propertyRef.ToUpperInvariant())
				{
					Messaging.Write(WarningMessages.PropertyReferenceShouldBeUppercase(sourceLineNumbers, 
						node.Name.ToString(), attributeName, propertyRef));
				}
			}
		}

		/// <summary>
		/// Warns when Formatted="no" is paired with an MSI-property-like token such as [DB_HOST].
		/// </summary>
		internal void ValidateUnformattedPropertyReferences(XElement node, SourceLineNumber sourceLineNumbers, string rawValue)
		{
			if (string.IsNullOrEmpty(rawValue))
			{
				return;
			}

			var matches = PropertyReferencePattern.Matches(rawValue);
			foreach (Match match in matches)
			{
				string token = match.Groups[1].Value;
				if (!string.IsNullOrEmpty(token) && (char.IsLetter(token[0]) || token[0] == '_') && IsValidPropertyName(token))
				{
					Messaging.Write(WarningMessages.UnformattedPropertyReference(sourceLineNumbers, node.Name.ToString(), token));
				}
			}
		}

		/// <summary>
		/// Validates that a string only contains valid property name characters (alphanumeric, underscore, dot).
		/// </summary>
		internal bool IsValidPropertyName(string name)
		{
			if (string.IsNullOrEmpty(name))
			{
				return false;
			}

			// Check if the name contains only alphanumeric characters, dots, and underscores
			foreach (char c in name)
			{
				if (!char.IsLetterOrDigit(c) && c != '.' && c != '_')
				{
					return false;
				}
			}

			return true;
		}

		/// <summary>
		/// Parses a JsonTransaction element that groups multiple JSON operations and provides inheritable defaults.
		/// </summary>
		private void ParseJsonTransactionElement(Intermediate intermediate, XElement node, string componentId, string parentDirectory,
			IntermediateSection section)
		{
			var sourceLineNumbers = ParseHelper.GetSourceLineNumbers(node);
			string id = null;
			var defaults = new JsonTransactionDefaults();
			int? baseSequence = 1;

			// Parse attributes
			foreach (var attribute in node.Attributes())
			{
				if (string.IsNullOrEmpty(attribute.Name.NamespaceName) || Namespace == attribute.Name.Namespace)
				{
					switch (attribute.Name.LocalName)
					{
						case "Id":
							id = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
							break;
						case "File":
							defaults.File = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
							break;
						case "BaseSequence":
							baseSequence = ToNullableInt(ParseHelper.GetAttributeValue(sourceLineNumbers, attribute));
							break;
						case "SchemaFile":
							defaults.SchemaFile = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
							break;
						case "CreateBackup":
							defaults.CreateBackup = ParseYesNo(node, sourceLineNumbers, attribute, "CreateBackup");
							break;
						case "BackupSuffix":
							defaults.BackupSuffix = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
							break;
						case "RestoreOnUninstall":
							defaults.RestoreOnUninstall = ParseYesNo(node, sourceLineNumbers, attribute, "RestoreOnUninstall");
							break;
						case "On":
							string onValue = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
							if (TryParseOn(onValue, out JsonTiming parsedOn))
							{
								defaults.On = parsedOn;
							}
							else
							{
								Messaging.Write(ErrorMessages.IllegalAttributeValue(sourceLineNumbers, node.Name.ToString(),
									"On", onValue, OnInstall, OnUninstall, OnBoth));
							}
							break;
						case "Sensitive":
							defaults.Sensitive = ParseYesNo(node, sourceLineNumbers, attribute, "Sensitive");
							break;
						case "OnlyIfExists":
							defaults.OnlyIfExists = ParseYesNo(node, sourceLineNumbers, attribute, "OnlyIfExists");
							break;
						case "OnlyIfNotExists":
							defaults.OnlyIfNotExists = ParseYesNo(node, sourceLineNumbers, attribute, "OnlyIfNotExists");
							break;
						case "AllowComments":
							defaults.AllowComments = ParseYesNo(node, sourceLineNumbers, attribute, "AllowComments");
							break;
						case "CreateFile":
							defaults.CreateFile = ParseYesNo(node, sourceLineNumbers, attribute, "CreateFile");
							break;
						case "CreateIfMissing":
							defaults.CreateIfMissing = ParseYesNo(node, sourceLineNumbers, attribute, "CreateIfMissing");
							break;
						case "Condition":
							defaults.Condition = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
							break;
						default:
							ParseHelper.UnexpectedAttribute(node, attribute);
							break;
					}
				}
			}

			// Validate required attributes
			if (string.IsNullOrEmpty(id))
			{
				Messaging.Write(ErrorMessages.ExpectedAttribute(sourceLineNumbers, node.Name.ToString(), "Id"));
			}
			if (defaults.OnlyIfExists == true && defaults.OnlyIfNotExists == true)
			{
				Messaging.Write(ErrorMessages.IllegalAttributeWithOtherAttribute(sourceLineNumbers, node.Name.ToString(), "OnlyIfNotExists", "OnlyIfExists"));
			}

			if (defaults.CreateFile == true && defaults.OnlyIfExists == true)
			{
				Messaging.Write(ErrorMessages.IllegalAttributeWithOtherAttribute(sourceLineNumbers, node.Name.ToString(), "CreateFile", "OnlyIfExists"));
			}

			if (defaults.CreateIfMissing == true && defaults.OnlyIfExists == true)
			{
				Messaging.Write(ErrorMessages.IllegalAttributeWithOtherAttribute(sourceLineNumbers, node.Name.ToString(), "CreateIfMissing", "OnlyIfExists"));
			}

			if (Messaging.EncounteredError)
			{
				return;
			}

			// Parse child elements. Defaults from the transaction are passed as overrides instead
			// of mutating the source XML; the child's own attributes always win.
			int sequenceOffset = 0;
			int childCount = 0;
			foreach (var child in node.Elements())
			{
				if (child.Name.Namespace == Namespace)
				{
					int? childSequence = baseSequence.HasValue ? baseSequence.Value + sequenceOffset : (int?)null;
					switch (child.Name.LocalName)
					{
						case "JsonFile":
							childCount++;
							sequenceOffset++;
							ParseJsonFileElement(intermediate, child, componentId, parentDirectory, section, defaults, childSequence);
							break;
						case "AppSettings":
							childCount++;
							sequenceOffset++;
							ParseAppSettingsElement(child, componentId, parentDirectory, section, defaults, childSequence);
							break;
						case "ConnectionString":
							childCount++;
							sequenceOffset++;
							ParseConnectionStringElement(child, componentId, parentDirectory, section, defaults, childSequence);
							break;
						case "LoggingLevel":
							childCount++;
							sequenceOffset++;
							ParseLoggingLevelElement(child, componentId, parentDirectory, section, defaults, childSequence);
							break;
						case "PreserveSettings":
							childCount++;
							sequenceOffset++;
							ParsePreserveSettingsElement(child, componentId, parentDirectory, section, defaults, childSequence);
							break;
						default:
							ParseHelper.UnexpectedElement(node, child);
							break;
					}
				}
			}

			// Validate that at least one child element exists
			if (childCount == 0)
			{
				Messaging.Write(ErrorMessages.ExpectedElement(sourceLineNumbers, node.Name.ToString(), "JsonFile"));
			}
		}

		/// <summary>
		/// Applies inherited JsonTransaction defaults to a composite element symbol and registers scheduling custom actions.
		/// </summary>
		private void FinalizeCompositeSymbol(
			XElement node,
			SourceLineNumber sourceLineNumbers,
			Identifier id,
			string file,
			string elementPath,
			string value,
			int flags,
			string componentId,
			int? sequence,
			int? sequenceOverride,
			bool? explicitSensitive,
			bool allowInheritedExistenceGuard,
			JsonTransactionDefaults transactionDefaults,
			IntermediateSection section)
		{
			string schemaFile = null;
			string backupSuffix = null;
			string condition = null;
			bool createBackup = false;
			bool restoreOnUninstall = false;
			JsonTiming on = JsonTiming.Install;
			bool sensitive = explicitSensitive ?? false;

			if (transactionDefaults != null)
			{
				schemaFile = transactionDefaults.SchemaFile;
				createBackup = transactionDefaults.CreateBackup ?? false;
				backupSuffix = transactionDefaults.BackupSuffix;
				restoreOnUninstall = transactionDefaults.RestoreOnUninstall ?? false;
				on = transactionDefaults.On ?? JsonTiming.Install;
				condition = transactionDefaults.Condition;
				if (!explicitSensitive.HasValue && transactionDefaults.Sensitive.HasValue)
				{
					sensitive = transactionDefaults.Sensitive.Value;
				}
				if (allowInheritedExistenceGuard)
				{
					if (transactionDefaults.OnlyIfExists == true)
					{
						flags |= (int)JsonFlags.OnlyIfExists;
					}
					if (transactionDefaults.OnlyIfNotExists == true)
					{
						flags |= (int)JsonFlags.OnlyIfNotExists;
					}
				}
				if (transactionDefaults.AllowComments == true)
				{
					flags |= (int)JsonFlags.AllowComments;
				}
				if (allowInheritedExistenceGuard)
				{
					if (transactionDefaults.CreateFile == true)
					{
						flags |= (int)JsonFlags.CreateFile;
					}
					if (transactionDefaults.CreateIfMissing == true && (flags & (int)JsonFlags.SetValue) != 0)
					{
						flags |= (int)JsonFlags.CreateIfMissing;
					}
				}
			}

			if (!string.IsNullOrEmpty(schemaFile))
			{
				flags |= (int)JsonFlags.ValidateSchema;
			}
			if (sensitive)
			{
				flags |= (int)JsonFlags.Sensitive;
			}
			if (createBackup)
			{
				flags |= (int)JsonFlags.CreateBackup;
				if (string.IsNullOrEmpty(backupSuffix))
				{
					backupSuffix = ".wixbak";
				}
				if (restoreOnUninstall)
				{
					flags |= (int)JsonFlags.RestoreOnUninstall;
				}
			}
			else
			{
				if (!string.IsNullOrEmpty(backupSuffix))
				{
					Messaging.Write(ErrorMessages.IllegalAttributeWithoutOtherAttributes(sourceLineNumbers, node.Name.ToString(), "BackupSuffix", "CreateBackup"));
				}
				if (restoreOnUninstall)
				{
					Messaging.Write(ErrorMessages.IllegalAttributeWithoutOtherAttributes(sourceLineNumbers, node.Name.ToString(), "RestoreOnUninstall", "CreateBackup"));
				}
				backupSuffix = null;
			}

			int resolvedSequence = ResolveSequence(sequence, sequenceOverride);

			section.AddSymbol(new JsonFileSymbol(sourceLineNumbers, id)
			{
				File = file,
				ElementPath = elementPath,
				Value = value,
				Flags = flags,
				ComponentRef = componentId,
				Sequence = resolvedSequence,
				SchemaFile = schemaFile,
				On = (int)on,
				BackupSuffix = backupSuffix,
				Condition = string.IsNullOrEmpty(condition) ? null : condition
			});

			const CustomActionPlatforms allPlatforms = CustomActionPlatforms.X86 | CustomActionPlatforms.X64 | CustomActionPlatforms.ARM64;
			if (on.HasFlag(JsonTiming.Install))
			{
				ParseHelper.CreateCustomActionReference(sourceLineNumbers, section, "WixSchedJsonFile", Context.Platform, allPlatforms);
			}
			if (on.HasFlag(JsonTiming.Uninstall) || (createBackup && restoreOnUninstall))
			{
				ParseHelper.CreateCustomActionReference(sourceLineNumbers, section, "WixSchedJsonFileUninstall", Context.Platform, allPlatforms);
			}
		}

		/// <summary>
		/// Parses an AppSettings composite element for .NET application settings.
		/// </summary>
		private void ParseAppSettingsElement(XElement node, string componentId, string parentDirectory,
			IntermediateSection section, JsonTransactionDefaults transactionDefaults = null, int? sequenceOverride = null)
		{
			var sourceLineNumbers = ParseHelper.GetSourceLineNumbers(node);
			Identifier id = null;
			string file = null;
			string key = null;
			string value = null;
			int? sequence = null;
			bool createIfMissing = true;
			bool? sensitive = null;

			// Parse attributes
			foreach (var attribute in node.Attributes())
			{
				if (string.IsNullOrEmpty(attribute.Name.NamespaceName) || Namespace == attribute.Name.Namespace)
				{
					switch (attribute.Name.LocalName)
					{
						case "Id":
							id = ParseHelper.GetAttributeIdentifier(sourceLineNumbers, attribute);
							break;
						case "File":
							file = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
							break;
						case "Key":
							key = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
							break;
						case "Value":
							value = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
							break;
						case "Sequence":
							sequence = ToNullableInt(ParseHelper.GetAttributeValue(sourceLineNumbers, attribute));
							break;
						case "CreateIfMissing":
							createIfMissing = ParseYesNo(node, sourceLineNumbers, attribute, "CreateIfMissing");
							break;
						case "Sensitive":
							sensitive = ParseYesNo(node, sourceLineNumbers, attribute, "Sensitive");
							break;
						default:
							ParseHelper.UnexpectedAttribute(node, attribute);
							break;
					}
				}
			}

			if (string.IsNullOrEmpty(file) && !string.IsNullOrEmpty(transactionDefaults?.File))
			{
				file = transactionDefaults.File;
			}

			// Validate required attributes
			if (null == id)
			{
				Messaging.Write(ErrorMessages.ExpectedAttribute(sourceLineNumbers, node.Name.ToString(), "Id"));
			}
			if (string.IsNullOrEmpty(file))
			{
				Messaging.Write(ErrorMessages.ExpectedAttribute(sourceLineNumbers, node.Name.ToString(), "File"));
			}
			if (string.IsNullOrEmpty(key))
			{
				Messaging.Write(ErrorMessages.ExpectedAttribute(sourceLineNumbers, node.Name.ToString(), "Key"));
			}
			if (string.IsNullOrEmpty(value))
			{
				Messaging.Write(ErrorMessages.ExpectedAttribute(sourceLineNumbers, node.Name.ToString(), "Value"));
			}

			if (Messaging.EncounteredError)
			{
				return;
			}

			// Validate key format - warn if it contains special JSONPath characters
			if (!string.IsNullOrEmpty(key) && !IsValidPropertyName(key))
			{
				Messaging.Write(WarningMessages.InvalidPropertyNameCharacters(sourceLineNumbers, node.Name.ToString(), "Key", key));
			}

			// CreateIfMissing=yes (the default) must create the key when it is absent, which the
			// setValue action cannot do (it fails on missing paths). Map it to the
			// createJsonPointerValue action, which sets the value and creates intermediate
			// objects as needed. The dot-notation key converts to a JSON Pointer,
			// e.g. "ApplicationSettings.Environment" -> "/ApplicationSettings/Environment".
			// CreateIfMissing=no keeps setValue (JSONPath) with OnlyIfExists so a missing key
			// is skipped rather than failing the install.
			string elementPath;
			int flags;
			if (createIfMissing)
			{
				elementPath = "/" + key.Replace(".", "/");
				flags = (int)JsonFlags.CreateJsonPointerValue;
			}
			else
			{
				elementPath = "$." + key;
				flags = (int)JsonFlags.SetValue | (int)JsonFlags.OnlyIfExists;
			}

			FinalizeCompositeSymbol(node, sourceLineNumbers, id, file, elementPath, value, flags,
				componentId, sequence, sequenceOverride, sensitive, createIfMissing, transactionDefaults, section);
		}

		/// <summary>
		/// Parses a ConnectionString composite element for .NET connection strings.
		/// </summary>
		private void ParseConnectionStringElement(XElement node, string componentId, string parentDirectory,
			IntermediateSection section, JsonTransactionDefaults transactionDefaults = null, int? sequenceOverride = null)
		{
			var sourceLineNumbers = ParseHelper.GetSourceLineNumbers(node);
			Identifier id = null;
			string file = null;
			string name = null;
			string value = null;
			int? sequence = null;
			bool? sensitive = null;

			// Parse attributes
			foreach (var attribute in node.Attributes())
			{
				if (string.IsNullOrEmpty(attribute.Name.NamespaceName) || Namespace == attribute.Name.Namespace)
				{
					switch (attribute.Name.LocalName)
					{
						case "Id":
							id = ParseHelper.GetAttributeIdentifier(sourceLineNumbers, attribute);
							break;
						case "File":
							file = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
							break;
						case "Name":
							name = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
							break;
						case "Value":
							value = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
							break;
						case "Sequence":
							sequence = ToNullableInt(ParseHelper.GetAttributeValue(sourceLineNumbers, attribute));
							break;
						case "Sensitive":
							sensitive = ParseYesNo(node, sourceLineNumbers, attribute, "Sensitive");
							break;
						default:
							ParseHelper.UnexpectedAttribute(node, attribute);
							break;
					}
				}
			}

			if (string.IsNullOrEmpty(file) && !string.IsNullOrEmpty(transactionDefaults?.File))
			{
				file = transactionDefaults.File;
			}

			// Validate required attributes
			if (null == id)
			{
				Messaging.Write(ErrorMessages.ExpectedAttribute(sourceLineNumbers, node.Name.ToString(), "Id"));
			}
			if (string.IsNullOrEmpty(file))
			{
				Messaging.Write(ErrorMessages.ExpectedAttribute(sourceLineNumbers, node.Name.ToString(), "File"));
			}
			if (string.IsNullOrEmpty(name))
			{
				Messaging.Write(ErrorMessages.ExpectedAttribute(sourceLineNumbers, node.Name.ToString(), "Name"));
			}
			if (string.IsNullOrEmpty(value))
			{
				Messaging.Write(ErrorMessages.ExpectedAttribute(sourceLineNumbers, node.Name.ToString(), "Value"));
			}

			if (Messaging.EncounteredError)
			{
				return;
			}

			// Create JSONPath for ConnectionStrings section
			// Validate name format - warn if it contains special JSONPath characters
			if (!string.IsNullOrEmpty(name) && !IsValidPropertyName(name))
			{
				Messaging.Write(WarningMessages.InvalidPropertyNameCharacters(sourceLineNumbers, node.Name.ToString(), "Name", name));
			}

			string elementPath = $"$.ConnectionStrings.{name}";
			int flags = (int)JsonFlags.SetValue;

			FinalizeCompositeSymbol(node, sourceLineNumbers, id, file, elementPath, value, flags,
				componentId, sequence, sequenceOverride, sensitive, true, transactionDefaults, section);
		}

		/// <summary>
		/// Parses a LoggingLevel composite element for .NET logging configuration.
		/// </summary>
		private void ParseLoggingLevelElement(XElement node, string componentId, string parentDirectory,
			IntermediateSection section, JsonTransactionDefaults transactionDefaults = null, int? sequenceOverride = null)
		{
			var sourceLineNumbers = ParseHelper.GetSourceLineNumbers(node);
			Identifier id = null;
			string file = null;
			string category = "Default";
			string level = null;
			int? sequence = null;

			// Parse attributes
			foreach (var attribute in node.Attributes())
			{
				if (string.IsNullOrEmpty(attribute.Name.NamespaceName) || Namespace == attribute.Name.Namespace)
				{
					switch (attribute.Name.LocalName)
					{
						case "Id":
							id = ParseHelper.GetAttributeIdentifier(sourceLineNumbers, attribute);
							break;
						case "File":
							file = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
							break;
						case "Category":
							category = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
							if (string.IsNullOrEmpty(category))
							{
								category = "Default";
							}
							break;
						case "Level":
							level = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
							break;
						case "Sequence":
							sequence = ToNullableInt(ParseHelper.GetAttributeValue(sourceLineNumbers, attribute));
							break;
						default:
							ParseHelper.UnexpectedAttribute(node, attribute);
							break;
					}
				}
			}

			if (string.IsNullOrEmpty(file) && !string.IsNullOrEmpty(transactionDefaults?.File))
			{
				file = transactionDefaults.File;
			}

			// Validate required attributes
			if (null == id)
			{
				Messaging.Write(ErrorMessages.ExpectedAttribute(sourceLineNumbers, node.Name.ToString(), "Id"));
			}
			if (string.IsNullOrEmpty(file))
			{
				Messaging.Write(ErrorMessages.ExpectedAttribute(sourceLineNumbers, node.Name.ToString(), "File"));
			}
			if (string.IsNullOrEmpty(level))
			{
				Messaging.Write(ErrorMessages.ExpectedAttribute(sourceLineNumbers, node.Name.ToString(), "Level"));
			}

			if (Messaging.EncounteredError)
			{
				return;
			}

			// Create JSONPath for Logging.LogLevel section
			// Validate category format - warn if it contains special JSONPath characters
			if (!string.IsNullOrEmpty(category) && !IsValidPropertyName(category))
			{
				Messaging.Write(WarningMessages.InvalidPropertyNameCharacters(sourceLineNumbers, node.Name.ToString(), "Category", category));
			}

			string elementPath;
			if (category.IndexOf('.') >= 0)
			{
				string escapedCategory = category.Replace("\\", "\\\\").Replace("'", "\\'");
				elementPath = $"$.Logging.LogLevel[\\[]'{escapedCategory}'[\\]]";
			}
			else
			{
				elementPath = $"$.Logging.LogLevel.{category}";
			}
			int flags = (int)JsonFlags.SetValue;

			FinalizeCompositeSymbol(node, sourceLineNumbers, id, file, elementPath, level, flags,
				componentId, sequence, sequenceOverride, null, true, transactionDefaults, section);
		}

		/// <summary>
		/// Parses a PreserveSettings composite element that reads an existing JSON subtree into an MSI
		/// property before InstallFiles and merges it back over the newly installed file when present.
		/// </summary>
		private void ParsePreserveSettingsElement(XElement node, string componentId, string parentDirectory,
			IntermediateSection section, JsonTransactionDefaults transactionDefaults = null, int? sequenceOverride = null)
		{
			var sourceLineNumbers = ParseHelper.GetSourceLineNumbers(node);
			Identifier id = null;
			string file = null;
			string elementPath = null;
			string property = null;
			string condition = null;
			int? sequence = null;
			bool? sensitive = null;

			foreach (var attribute in node.Attributes())
			{
				if (string.IsNullOrEmpty(attribute.Name.NamespaceName) || Namespace == attribute.Name.Namespace)
				{
					switch (attribute.Name.LocalName)
					{
						case "Id":
							id = ParseHelper.GetAttributeIdentifier(sourceLineNumbers, attribute);
							break;
						case "File":
							file = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
							break;
						case "ElementPath":
							elementPath = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
							break;
						case "Property":
							property = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
							break;
						case "Condition":
							condition = ParseHelper.GetAttributeValue(sourceLineNumbers, attribute);
							break;
						case "Sequence":
							sequence = ToNullableInt(ParseHelper.GetAttributeValue(sourceLineNumbers, attribute));
							break;
						case "Sensitive":
							sensitive = ParseYesNo(node, sourceLineNumbers, attribute, "Sensitive");
							break;
						default:
							ParseHelper.UnexpectedAttribute(node, attribute);
							break;
					}
				}
			}

			if (string.IsNullOrEmpty(file) && !string.IsNullOrEmpty(transactionDefaults?.File))
			{
				file = transactionDefaults.File;
			}

			if (null == id)
			{
				Messaging.Write(ErrorMessages.ExpectedAttribute(sourceLineNumbers, node.Name.ToString(), "Id"));
			}
			if (string.IsNullOrEmpty(file))
			{
				Messaging.Write(ErrorMessages.ExpectedAttribute(sourceLineNumbers, node.Name.ToString(), "File"));
			}
			if (string.IsNullOrEmpty(elementPath))
			{
				Messaging.Write(ErrorMessages.ExpectedAttribute(sourceLineNumbers, node.Name.ToString(), "ElementPath"));
			}
			if (transactionDefaults?.OnlyIfNotExists == true)
			{
				Messaging.Write(ErrorMessages.IllegalAttributeValue(sourceLineNumbers, node.Name.ToString(), "OnlyIfNotExists", "yes", "no"));
			}
			if (transactionDefaults?.On.HasValue == true && transactionDefaults.On.Value != JsonTiming.Install)
			{
				string onText = transactionDefaults.On.Value == JsonTiming.Uninstall ? OnUninstall : OnBoth;
				Messaging.Write(ErrorMessages.IllegalAttributeValue(sourceLineNumbers, node.Name.ToString(), "On", onText, OnInstall));
			}

			if (Messaging.EncounteredError)
			{
				return;
			}

			ValidateElementPath(node, sourceLineNumbers, elementPath, (int)JsonAction.ReadValue);

			bool autoGeneratedProperty = string.IsNullOrEmpty(property);
			if (autoGeneratedProperty)
			{
				string sanitized = Regex.Replace(id.Id.ToUpperInvariant(), @"[^A-Z0-9_]", "_");
				bool needsDisambiguatingHash = !string.Equals(id.Id, sanitized, System.StringComparison.Ordinal);
				if (needsDisambiguatingHash)
				{
					uint hash = 2166136261u;
					foreach (char c in id.Id)
					{
						hash ^= c;
						hash *= 16777619u;
					}
					property = $"WIXJSON_PRESERVE_{sanitized}_{hash:X8}";
				}
				else
				{
					property = "WIXJSON_PRESERVE_" + sanitized;
				}
			}
			else if (property != property.ToUpperInvariant())
			{
				Messaging.Write(WarningMessages.PropertyNameShouldBeUppercase(sourceLineNumbers, node.Name.ToString(), property));
			}

			string effectiveCondition = !string.IsNullOrEmpty(condition)
				? condition
				: transactionDefaults?.Condition;
			string resolvedCondition = !string.IsNullOrEmpty(effectiveCondition)
				? $"({effectiveCondition}) AND {property}"
				: property;

			bool resolvedSensitive = sensitive ?? transactionDefaults?.Sensitive ?? false;
			if (resolvedSensitive && autoGeneratedProperty)
			{
				bool alreadyDeclared = section.Symbols.OfType<WixPropertySymbol>()
					.Any(s => string.Equals(s.PropertyRef, property, System.StringComparison.Ordinal));
				if (!alreadyDeclared)
				{
					section.AddSymbol(new WixPropertySymbol(sourceLineNumbers, new Identifier(AccessModifier.Section, property))
					{
						PropertyRef = property,
						Hidden = true
					});
				}
			}
			int resolvedSequence = ResolveSequence(sequence, sequenceOverride);

			int readFlags = (int)JsonFlags.ReadValue | (int)JsonFlags.OnlyIfExists;
			if (transactionDefaults?.AllowComments == true)
			{
				readFlags |= (int)JsonFlags.AllowComments;
			}
			if (resolvedSensitive)
			{
				readFlags |= (int)JsonFlags.Sensitive;
			}

			var readId = new Identifier(AccessModifier.Section, BuildBoundedRowId(id.Id, "_Read"));
			section.AddSymbol(new JsonFileSymbol(sourceLineNumbers, readId)
			{
				File = file,
				ElementPath = elementPath,
				Property = property,
				Flags = readFlags,
				ComponentRef = componentId,
				Sequence = resolvedSequence,
				On = (int)JsonTiming.Install
			});

			const CustomActionPlatforms allPlatforms = CustomActionPlatforms.X86 | CustomActionPlatforms.X64 | CustomActionPlatforms.ARM64;
			ParseHelper.CreateCustomActionReference(sourceLineNumbers, section, "WixPropertyJsonFile", Context.Platform, allPlatforms);

			var restoreDefaults = transactionDefaults == null
				? new JsonTransactionDefaults { Condition = resolvedCondition }
				: new JsonTransactionDefaults
				{
					File = transactionDefaults.File,
					SchemaFile = transactionDefaults.SchemaFile,
					CreateBackup = transactionDefaults.CreateBackup,
					BackupSuffix = transactionDefaults.BackupSuffix,
					RestoreOnUninstall = transactionDefaults.RestoreOnUninstall,
					On = transactionDefaults.On,
					Sensitive = transactionDefaults.Sensitive,
					OnlyIfExists = transactionDefaults.OnlyIfExists,
					OnlyIfNotExists = transactionDefaults.OnlyIfNotExists,
					AllowComments = transactionDefaults.AllowComments,
					CreateFile = transactionDefaults.CreateFile,
					CreateIfMissing = transactionDefaults.CreateIfMissing,
					Condition = resolvedCondition
				};

			var restoreId = new Identifier(AccessModifier.Section, BuildBoundedRowId(id.Id, "_Restore"));
			FinalizeCompositeSymbol(node, sourceLineNumbers, restoreId, file, elementPath, "[" + property + "]",
				(int)JsonFlags.MergeJson, componentId, resolvedSequence, null, sensitive, true, restoreDefaults, section);
		}

		private static string BuildBoundedRowId(string baseId, string suffix)
		{
			const int maxPrimaryKeyLength = 72;
			if (baseId.Length + suffix.Length <= maxPrimaryKeyLength)
			{
				return baseId + suffix;
			}

			uint hash = 2166136261u;
			foreach (char c in baseId)
			{
				hash ^= c;
				hash *= 16777619u;
			}

			// Reserve 9 chars for "_" + 8-char uppercase hex FNV-1a hash, plus the suffix.
			int prefixLen = maxPrimaryKeyLength - 9 - suffix.Length;
			return $"{baseId.Substring(0, prefixLen)}_{hash:X8}{suffix}";
		}
	}

}
