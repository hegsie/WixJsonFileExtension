using System;
using System.Collections.Generic;
using System.Linq;
using System.Text.RegularExpressions;
using Hegsie.Wix.JsonExtension.Table;
using WixToolset.Data;
using WixToolset.Data.Symbols;
using WixToolset.Data.WindowsInstaller;
using WixToolset.Extensibility;
using WixToolset.Extensibility.Services;

namespace Hegsie.Wix.JsonExtension
{
	public class JsonWindowsInstallerBackendBinderExtension : BaseWindowsInstallerBackendBinderExtension
	{
		private static readonly Regex PropertyReferencePattern = new Regex(@"\[([^\]]+)\]", RegexOptions.Compiled);

		public override IReadOnlyCollection<TableDefinition> TableDefinitions => JsonFileTableDefinitions.All;

		public override void SymbolsFinalized(IntermediateSection section)
		{
			base.SymbolsFinalized(section);
			ValidateSensitiveSymbols(section, Messaging);
		}

		internal static void ValidateSensitiveSymbols(IntermediateSection section, IMessaging messaging)
		{
			if (section == null || messaging == null)
			{
				return;
			}

			var declaredProperties = new HashSet<string>(StringComparer.Ordinal);
			var hiddenProperties = new HashSet<string>(StringComparer.Ordinal);

			foreach (var prop in section.Symbols.OfType<PropertySymbol>())
			{
				if (prop.Id?.Id != null)
				{
					declaredProperties.Add(prop.Id.Id);
				}
			}
			foreach (var wixProp in section.Symbols.OfType<WixPropertySymbol>())
			{
				if (wixProp.Hidden && !string.IsNullOrEmpty(wixProp.PropertyRef))
				{
					hiddenProperties.Add(wixProp.PropertyRef);
				}
			}

			foreach (var symbol in section.Symbols.OfType<JsonFileSymbol>())
			{
				if ((symbol.Flags & (int)JsonFlags.Sensitive) == 0)
				{
					continue;
				}

				if ((symbol.Flags & (int)JsonFlags.RawValue) == 0 && !string.IsNullOrEmpty(symbol.Value))
				{
					ValidatePropertyReferences(symbol, symbol.Value, declaredProperties, hiddenProperties, messaging);
				}

				if (!string.IsNullOrEmpty(symbol.DefaultValue))
				{
					ValidatePropertyReferences(symbol, symbol.DefaultValue, declaredProperties, hiddenProperties, messaging);
				}

				if ((symbol.Flags & (int)JsonFlags.ReadValue) != 0 &&
				    !string.IsNullOrEmpty(symbol.Property) &&
				    !hiddenProperties.Contains(symbol.Property))
				{
					messaging.Write(WarningMessages.SensitivePropertyShouldBeHidden(
						symbol.SourceLineNumbers, "JsonFile", symbol.Property));
				}
			}
		}

		private static void ValidatePropertyReferences(
			JsonFileSymbol symbol,
			string formattedValue,
			HashSet<string> declaredProperties,
			HashSet<string> hiddenProperties,
			IMessaging messaging)
		{
			foreach (Match match in PropertyReferencePattern.Matches(formattedValue))
			{
				string propertyRef = match.Groups[1].Value;
				if (propertyRef.StartsWith("#") || propertyRef.StartsWith("!") ||
				    propertyRef.StartsWith("$") || propertyRef.StartsWith("%") ||
				    propertyRef == "\\[" || propertyRef == "\\]")
				{
					continue;
				}

				if (declaredProperties.Contains(propertyRef) && !hiddenProperties.Contains(propertyRef))
				{
					messaging.Write(WarningMessages.SensitivePropertyShouldBeHidden(
						symbol.SourceLineNumbers, "JsonFile", propertyRef));
				}
			}
		}
	}
}
