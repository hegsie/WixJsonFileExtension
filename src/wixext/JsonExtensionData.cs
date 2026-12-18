using Hegsie.Wix.JsonExtension.Table;
using WixToolset.Data;
using WixToolset.Extensibility;

namespace Hegsie.Wix.JsonExtension
{
	/// <summary>
	/// The WiX Toolset JSON Extension.
	/// </summary>
	public sealed class JsonExtensionData : BaseExtensionData
	{
#pragma warning disable CS0672 // BaseExtensionData.DefaultCulture is obsolete in WiX 5+ but still required for WiX 4/5 neutral-culture fallback
		public override string DefaultCulture => "en-us";
#pragma warning restore CS0672

		public override bool TryGetSymbolDefinitionByName(string name, out IntermediateSymbolDefinition symbolDefinition)
		{
			symbolDefinition = JsonFileDefinitions.ByName(name);
			return symbolDefinition != null;
		}

		public override Intermediate GetLibrary(ISymbolDefinitionCreator symbolDefinitions)
		{
			return Intermediate.Load(typeof(JsonExtensionData).Assembly, "Hegsie.Wix.JsonExtension.Data.json.wixlib", symbolDefinitions);

		}
	}
}
