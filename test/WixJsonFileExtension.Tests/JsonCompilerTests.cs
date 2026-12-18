using System;
using System.Collections.Generic;
using System.Linq;
using System.Reflection;
using System.Xml.Linq;
using Hegsie.Wix.JsonExtension;
using Hegsie.Wix.JsonExtension.Table;
using WixToolset.Data;
using WixToolset.Data.Symbols;
using WixToolset.Extensibility;
using WixToolset.Extensibility.Data;
using WixToolset.Extensibility.Services;
using Xunit;

namespace WixJsonFileExtension.Tests
{
    public class JsonCompilerTests
    {
        private static readonly XNamespace JsonNs = "http://schemas.hegsie.com/wix/JsonExtension";
        private static readonly XNamespace WixNs = "http://wixtoolset.org/schemas/v4/wxs";

        private sealed class RecordedMessages
        {
            public List<Message> Messages { get; } = new List<Message>();
            public List<string> CustomActionRefs { get; } = new List<string>();
            public bool EncounteredError => Messages.Any(m => m.Level == MessageLevel.Error);
            public IEnumerable<Message> Warnings => Messages.Where(m => m.Level == MessageLevel.Warning);
            public IEnumerable<Message> Errors => Messages.Where(m => m.Level == MessageLevel.Error);
        }

        private class CompilerProxy : DispatchProxy
        {
            public RecordedMessages Recorded { get; set; }

            protected override object Invoke(MethodInfo targetMethod, object[] args)
            {
                switch (targetMethod.Name)
                {
                    case "Write":
                        if (args.Length > 0 && args[0] is Message msg)
                        {
                            Recorded.Messages.Add(msg);
                        }
                        return null;
                    case "get_EncounteredError":
                        return Recorded.EncounteredError;
                    case "get_ErrorCount":
                        return Recorded.Errors.Count();
                    case "get_Platform":
                        return Platform.X64;
                    case "get_Extensions":
                        return Array.Empty<ICompilerExtension>();
                    case "GetSourceLineNumbers":
                        return new SourceLineNumber("test.wxs", 1);
                    case "GetAttributeValue":
                        return ((XAttribute)args[1])?.Value;
                    case "GetAttributeIdentifier":
                    {
                        var attr = (XAttribute)args[1];
                        return string.IsNullOrEmpty(attr?.Value) ? null : new Identifier(AccessModifier.Section, attr.Value);
                    }
                    case "GetAttributeYesNoValue":
                    {
                        var attr = (XAttribute)args[1];
                        string val = attr?.Value ?? string.Empty;
                        if (val.Equals("yes", StringComparison.OrdinalIgnoreCase) || val.Equals("true", StringComparison.OrdinalIgnoreCase))
                            return YesNoType.Yes;
                        if (val.Equals("no", StringComparison.OrdinalIgnoreCase) || val.Equals("false", StringComparison.OrdinalIgnoreCase))
                            return YesNoType.No;
                        Recorded.Messages.Add(ErrorMessages.IllegalAttributeValue(new SourceLineNumber("test.wxs", 1), attr?.Parent?.Name.LocalName ?? "", attr?.Name.LocalName ?? "", val, "yes", "no"));
                        return YesNoType.IllegalValue;
                    }
                    case "CreateCustomActionReference":
                        if (args.Length > 2 && args[2] is string caName)
                        {
                            Recorded.CustomActionRefs.Add(caName);
                        }
                        return null;
                    case "UnexpectedAttribute":
                    {
                        var node = (XElement)args[0];
                        var attr = (XAttribute)args[1];
                        Recorded.Messages.Add(ErrorMessages.UnexpectedAttribute(new SourceLineNumber("test.wxs", 1), node.Name.ToString(), attr.Name.ToString()));
                        return null;
                    }
                    case "UnexpectedElement":
                    {
                        var parent = (XElement)args[0];
                        var child = (XElement)args[1];
                        Recorded.Messages.Add(ErrorMessages.UnexpectedElement(new SourceLineNumber("test.wxs", 1), parent.Name.ToString(), child.Name.ToString()));
                        return null;
                    }
                    default:
                        return targetMethod.ReturnType.IsValueType ? Activator.CreateInstance(targetMethod.ReturnType) : null;
                }
            }
        }

        private static (JsonCompiler compiler, Intermediate intermediate, IntermediateSection section, RecordedMessages recorded) CreateHarness()
        {
            var recorded = new RecordedMessages();

            var messaging = DispatchProxy.Create<IMessaging, CompilerProxy>();
            ((CompilerProxy)(object)messaging).Recorded = recorded;

            var parseHelper = DispatchProxy.Create<IParseHelper, CompilerProxy>();
            ((CompilerProxy)(object)parseHelper).Recorded = recorded;

            var context = DispatchProxy.Create<ICompileContext, CompilerProxy>();
            ((CompilerProxy)(object)context).Recorded = recorded;

            var compiler = new JsonCompiler();
            // Inject BaseCompilerExtension's protected properties via reflection.
            var baseType = typeof(BaseCompilerExtension);
            baseType.GetProperty("Context", BindingFlags.Instance | BindingFlags.NonPublic | BindingFlags.Public).SetValue(compiler, context);
            baseType.GetProperty("Messaging", BindingFlags.Instance | BindingFlags.NonPublic | BindingFlags.Public).SetValue(compiler, messaging);
            baseType.GetProperty("ParseHelper", BindingFlags.Instance | BindingFlags.NonPublic | BindingFlags.Public).SetValue(compiler, parseHelper);

            var section = new IntermediateSection("TestSection", SectionType.Fragment);
            var intermediate = new Intermediate("TestIntermediate", new[] { section }, new Dictionary<string, Localization>());
            return (compiler, intermediate, section, recorded);
        }

        private static Dictionary<string, string> ComponentContext() =>
            new Dictionary<string, string> { ["ComponentId"] = "Comp1", ["DirectoryId"] = "INSTALLFOLDER" };

        [Fact]
        public void OnlyIfNotExists_SetsFlagOnJsonFileSymbol()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");
            var elem = new XElement(JsonNs + "JsonFile",
                new XAttribute("Id", "SetDefault"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("Action", "createJsonPointerValue"),
                new XAttribute("ElementPath", "/Defaults/Timeout"),
                new XAttribute("Value", "30"),
                new XAttribute("OnlyIfNotExists", "yes"));

            compiler.ParseElement(intermediate, section, component, elem, ComponentContext());

            Assert.False(recorded.EncounteredError);
            var symbol = Assert.Single(section.Symbols.OfType<JsonFileSymbol>());
            Assert.True((symbol.Flags & (int)JsonFlags.OnlyIfNotExists) != 0);
            Assert.True((symbol.Flags & (int)JsonFlags.OnlyIfExists) == 0);
        }

        [Fact]
        public void OnlyIfNotExists_WithOnlyIfExists_ReportsError()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");
            var elem = new XElement(JsonNs + "JsonFile",
                new XAttribute("Id", "Conflict"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("Action", "setValue"),
                new XAttribute("ElementPath", "$.a"),
                new XAttribute("Value", "1"),
                new XAttribute("OnlyIfExists", "yes"),
                new XAttribute("OnlyIfNotExists", "yes"));

            compiler.ParseElement(intermediate, section, component, elem, ComponentContext());

            Assert.True(recorded.EncounteredError);
            Assert.Empty(section.Symbols.OfType<JsonFileSymbol>());
        }

        [Fact]
        public void OnlyIfNotExists_WithReadValue_ReportsError()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");
            var elem = new XElement(JsonNs + "JsonFile",
                new XAttribute("Id", "ReadConflict"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("Action", "readValue"),
                new XAttribute("ElementPath", "$.a"),
                new XAttribute("Property", "MY_PROP"),
                new XAttribute("OnlyIfNotExists", "yes"));

            compiler.ParseElement(intermediate, section, component, elem, ComponentContext());

            Assert.True(recorded.EncounteredError);
            Assert.Empty(section.Symbols.OfType<JsonFileSymbol>());
        }

        [Fact]
        public void JsonTransaction_InheritsDefaultsAndSupportsCompositeChildren()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");
            var tx = new XElement(JsonNs + "JsonTransaction",
                new XAttribute("Id", "TxAll"),
                new XAttribute("File", "[#AppSettings]"),
                new XAttribute("BaseSequence", "10"),
                new XAttribute("SchemaFile", "[#SchemaJson]"),
                new XAttribute("CreateBackup", "yes"),
                new XAttribute("BackupSuffix", ".orig"),
                new XAttribute("RestoreOnUninstall", "yes"),
                new XAttribute("On", "both"),
                new XAttribute("Sensitive", "yes"),
                new XAttribute("OnlyIfNotExists", "yes"),
                new XElement(JsonNs + "JsonFile",
                    new XAttribute("Id", "ChildJsonFile"),
                    new XAttribute("Action", "createJsonPointerValue"),
                    new XAttribute("ElementPath", "/Feature/Enabled"),
                    new XAttribute("Value", "true")),
                new XElement(JsonNs + "JsonFile",
                    new XAttribute("Id", "ChildOverride"),
                    new XAttribute("Action", "setValue"),
                    new XAttribute("ElementPath", "$.Feature.Mode"),
                    new XAttribute("Value", "Strict"),
                    new XAttribute("Sensitive", "no"),
                    new XAttribute("OnlyIfNotExists", "no"),
                    new XAttribute("OnlyIfExists", "yes"),
                    new XAttribute("On", "install")),
                new XElement(JsonNs + "AppSettings",
                    new XAttribute("Id", "ChildAppSetting"),
                    new XAttribute("Key", "App.Name"),
                    new XAttribute("Value", "Contoso")),
                new XElement(JsonNs + "ConnectionString",
                    new XAttribute("Id", "ChildConn"),
                    new XAttribute("Name", "DefaultConnection"),
                    new XAttribute("Value", "Server=db;")),
                new XElement(JsonNs + "LoggingLevel",
                    new XAttribute("Id", "ChildLog"),
                    new XAttribute("Category", "Microsoft"),
                    new XAttribute("Level", "Warning")));

            compiler.ParseElement(intermediate, section, component, tx, ComponentContext());

            Assert.False(recorded.EncounteredError);
            var symbols = section.Symbols.OfType<JsonFileSymbol>().ToDictionary(s => s.Id.Id);
            Assert.Equal(5, symbols.Count);

            // Inherited JsonFile
            var f1 = symbols["ChildJsonFile"];
            Assert.Equal("[#AppSettings]", f1.File);
            Assert.Equal("[#SchemaJson]", f1.SchemaFile);
            Assert.Equal(".orig", f1.BackupSuffix);
            Assert.Equal((int)JsonTiming.Both, f1.On);
            Assert.Equal(10, f1.Sequence);
            Assert.True((f1.Flags & (int)JsonFlags.ValidateSchema) != 0);
            Assert.True((f1.Flags & (int)JsonFlags.CreateBackup) != 0);
            Assert.True((f1.Flags & (int)JsonFlags.RestoreOnUninstall) != 0);
            Assert.True((f1.Flags & (int)JsonFlags.Sensitive) != 0);
            Assert.True((f1.Flags & (int)JsonFlags.OnlyIfNotExists) != 0);

            // Overridden JsonFile
            var f2 = symbols["ChildOverride"];
            Assert.Equal(11, f2.Sequence);
            Assert.Equal((int)JsonTiming.Install, f2.On);
            Assert.True((f2.Flags & (int)JsonFlags.Sensitive) == 0);
            Assert.True((f2.Flags & (int)JsonFlags.OnlyIfNotExists) == 0);
            Assert.True((f2.Flags & (int)JsonFlags.OnlyIfExists) != 0);

            // Composite children inherit File, SchemaFile, Backup, Timing, Sensitive, OnlyIfNotExists, and sequential Sequence
            var app = symbols["ChildAppSetting"];
            Assert.Equal("[#AppSettings]", app.File);
            Assert.Equal("/App/Name", app.ElementPath);
            Assert.Equal(12, app.Sequence);
            Assert.Equal("[#SchemaJson]", app.SchemaFile);
            Assert.Equal(".orig", app.BackupSuffix);
            Assert.True((app.Flags & (int)JsonFlags.Sensitive) != 0);
            Assert.True((app.Flags & (int)JsonFlags.OnlyIfNotExists) != 0);

            var conn = symbols["ChildConn"];
            Assert.Equal("$.ConnectionStrings.DefaultConnection", conn.ElementPath);
            Assert.Equal(13, conn.Sequence);
            Assert.True((conn.Flags & (int)JsonFlags.Sensitive) != 0);

            var log = symbols["ChildLog"];
            Assert.Equal("$.Logging.LogLevel.Microsoft", log.ElementPath);
            Assert.Equal(14, log.Sequence);
            Assert.True((log.Flags & (int)JsonFlags.CreateBackup) != 0);

            Assert.Contains("WixSchedJsonFile", recorded.CustomActionRefs);
            Assert.Contains("WixSchedJsonFileUninstall", recorded.CustomActionRefs);
        }

        [Fact]
        public void JsonTransaction_ConflictingExistenceGuards_ReportsError()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");
            var tx = new XElement(JsonNs + "JsonTransaction",
                new XAttribute("Id", "TxConflict"),
                new XAttribute("File", "[#AppSettings]"),
                new XAttribute("OnlyIfExists", "yes"),
                new XAttribute("OnlyIfNotExists", "yes"),
                new XElement(JsonNs + "JsonFile",
                    new XAttribute("Id", "Child1"),
                    new XAttribute("ElementPath", "$.a"),
                    new XAttribute("Value", "1")));

            compiler.ParseElement(intermediate, section, component, tx, ComponentContext());

            Assert.True(recorded.EncounteredError);
        }

        [Fact]
        public void Sensitive_WarnsWhenReferencedPropertyIsNotHidden()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            // Declare PLAIN_SECRET without Hidden="yes", and HIDDEN_SECRET with Hidden="yes".
            section.AddSymbol(new PropertySymbol(new SourceLineNumber("test.wxs", 1), new Identifier(AccessModifier.Section, "PLAIN_SECRET")) { Value = "x" });
            section.AddSymbol(new PropertySymbol(new SourceLineNumber("test.wxs", 1), new Identifier(AccessModifier.Section, "HIDDEN_SECRET")) { Value = "y" });
            section.AddSymbol(new WixPropertySymbol(new SourceLineNumber("test.wxs", 1), new Identifier(AccessModifier.Section, "HIDDEN_SECRET"))
            {
                PropertyRef = "HIDDEN_SECRET",
                Hidden = true
            });

            var component = new XElement(WixNs + "Component");
            var warnElem = new XElement(JsonNs + "JsonFile",
                new XAttribute("Id", "WarnSecret"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("ElementPath", "$.Secret"),
                new XAttribute("Value", "[PLAIN_SECRET]"),
                new XAttribute("Sensitive", "yes"));
            var cleanElem = new XElement(JsonNs + "JsonFile",
                new XAttribute("Id", "CleanSecret"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("ElementPath", "$.HiddenSecret"),
                new XAttribute("Value", "[HIDDEN_SECRET]-[#ConfigJson]"),
                new XAttribute("Sensitive", "yes"));

            compiler.ParseElement(intermediate, section, component, warnElem, ComponentContext());
            compiler.ParseElement(intermediate, section, component, cleanElem, ComponentContext());
            // Also verify out-of-order declaration (Property added after JsonFile is parsed).
            section.AddSymbol(new PropertySymbol(new SourceLineNumber("test.wxs", 20), new Identifier(AccessModifier.Section, "LATE_SECRET")) { Value = "z" });
            var lateElem = new XElement(JsonNs + "JsonFile",
                new XAttribute("Id", "LateSecret"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("ElementPath", "$.Late"),
                new XAttribute("Value", "[LATE_SECRET]"),
                new XAttribute("Sensitive", "yes"));
            compiler.ParseElement(intermediate, section, component, lateElem, ComponentContext());

            var messaging = DispatchProxy.Create<IMessaging, CompilerProxy>();
            ((CompilerProxy)(object)messaging).Recorded = recorded;
            JsonWindowsInstallerBackendBinderExtension.ValidateSensitiveSymbols(section, messaging);

            Assert.False(recorded.EncounteredError);
            var warnings = recorded.Warnings.Where(w => w.Id == (int)Hegsie.Wix.JsonExtension.WarningMessages.Ids.SensitivePropertyShouldBeHidden).ToList();
            Assert.Equal(2, warnings.Count);
            Assert.Contains(warnings, w => w.ToString().Contains("PLAIN_SECRET"));
            Assert.Contains(warnings, w => w.ToString().Contains("LATE_SECRET"));
        }

        [Fact]
        public void FormattedNo_SkipsPropertyReferenceValidationWarnings()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            section.AddSymbol(new PropertySymbol(new SourceLineNumber("test.wxs", 1), new Identifier(AccessModifier.Section, "PLAIN_SECRET")) { Value = "x" });

            var component = new XElement(WixNs + "Component");
            var elem = new XElement(JsonNs + "JsonFile",
                new XAttribute("Id", "RawArray"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("Action", "setValue"),
                new XAttribute("ElementPath", "$.items"),
                new XAttribute("Value", "[\"alpha\",\"beta\"]"),
                new XAttribute("ValueType", "json"),
                new XAttribute("Formatted", "no"),
                new XAttribute("Sensitive", "yes"));

            compiler.ParseElement(intermediate, section, component, elem, ComponentContext());

            Assert.False(recorded.EncounteredError);
            Assert.Empty(recorded.Warnings);
        }

        [Fact]
        public void FormattedNo_WarnsOnPropertyLikeToken()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");
            var elem = new XElement(JsonNs + "JsonFile",
                new XAttribute("Id", "RawPropToken"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("Action", "setValue"),
                new XAttribute("ElementPath", "$.host"),
                new XAttribute("Value", "[DB_HOST]"),
                new XAttribute("Formatted", "no"));

            compiler.ParseElement(intermediate, section, component, elem, ComponentContext());

            Assert.False(recorded.EncounteredError);
            var warning = Assert.Single(recorded.Warnings, w => w.Id == (int)Hegsie.Wix.JsonExtension.WarningMessages.Ids.UnformattedPropertyReference);
            Assert.Contains("DB_HOST", warning.ToString());
        }

        [Fact]
        public void JsonTransaction_ChildCreateBackupNo_OverridesParentBackupSettings()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");
            var tx = new XElement(JsonNs + "JsonTransaction",
                new XAttribute("Id", "TxBackup"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("CreateBackup", "yes"),
                new XAttribute("BackupSuffix", ".custombak"),
                new XAttribute("RestoreOnUninstall", "yes"),
                new XElement(JsonNs + "JsonFile",
                    new XAttribute("Id", "OptOutBackup"),
                    new XAttribute("ElementPath", "$.a"),
                    new XAttribute("Value", "1"),
                    new XAttribute("CreateBackup", "no")));

            compiler.ParseElement(intermediate, section, component, tx, ComponentContext());

            Assert.False(recorded.EncounteredError);
            var sym = Assert.Single(section.Symbols.OfType<JsonFileSymbol>());
            Assert.Equal(0, sym.Flags & (int)JsonFlags.CreateBackup);
            Assert.Equal(0, sym.Flags & (int)JsonFlags.RestoreOnUninstall);
            Assert.Null(sym.BackupSuffix);
        }

        [Fact]
        public void JsonTransaction_CompositeBackupSuffixWithoutCreateBackup_IsError()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");
            var tx = new XElement(JsonNs + "JsonTransaction",
                new XAttribute("Id", "TxBadCompositeBackup"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("BackupSuffix", ".bak"),
                new XAttribute("RestoreOnUninstall", "yes"),
                new XElement(JsonNs + "AppSettings",
                    new XAttribute("Id", "App1"),
                    new XAttribute("Key", "Env"),
                    new XAttribute("Value", "Prod")));

            compiler.ParseElement(intermediate, section, component, tx, ComponentContext());

            Assert.True(recorded.EncounteredError);
            Assert.True(recorded.Errors.Count() >= 2);
        }

        [Fact]
        public void OnlyIfExists_And_AppSettingsCreateIfMissing_AcceptTrueFalse()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");

            var f1 = new XElement(JsonNs + "JsonFile",
                new XAttribute("Id", "F1"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("ElementPath", "$.a"),
                new XAttribute("Value", "1"),
                new XAttribute("OnlyIfExists", "true"));
            var f2 = new XElement(JsonNs + "JsonFile",
                new XAttribute("Id", "F2"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("ElementPath", "$.b"),
                new XAttribute("Value", "2"),
                new XAttribute("OnlyIfExists", "false"));
            var a1 = new XElement(JsonNs + "AppSettings",
                new XAttribute("Id", "A1"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("Key", "K1"),
                new XAttribute("Value", "V1"),
                new XAttribute("CreateIfMissing", "false"));
            var a2 = new XElement(JsonNs + "AppSettings",
                new XAttribute("Id", "A2"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("Key", "K2"),
                new XAttribute("Value", "V2"),
                new XAttribute("CreateIfMissing", "true"));

            compiler.ParseElement(intermediate, section, component, f1, ComponentContext());
            compiler.ParseElement(intermediate, section, component, f2, ComponentContext());
            compiler.ParseElement(intermediate, section, component, a1, ComponentContext());
            compiler.ParseElement(intermediate, section, component, a2, ComponentContext());

            Assert.False(recorded.EncounteredError);
            var symbols = section.Symbols.OfType<JsonFileSymbol>().ToDictionary(s => s.Id.Id);
            Assert.NotEqual(0, symbols["F1"].Flags & (int)JsonFlags.OnlyIfExists);
            Assert.Equal(0, symbols["F2"].Flags & (int)JsonFlags.OnlyIfExists);
            Assert.NotEqual(0, symbols["A1"].Flags & (int)JsonFlags.OnlyIfExists);
            Assert.NotEqual(0, symbols["A2"].Flags & (int)JsonFlags.CreateJsonPointerValue);
        }

        [Fact]
        public void JsonTransaction_InheritsOnlyIfExists_AndDefaultBackupSuffix()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");
            var tx = new XElement(JsonNs + "JsonTransaction",
                new XAttribute("Id", "TxDefaults"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("OnlyIfExists", "yes"),
                new XAttribute("CreateBackup", "yes"),
                new XElement(JsonNs + "JsonFile",
                    new XAttribute("Id", "Child1"),
                    new XAttribute("ElementPath", "$.a"),
                    new XAttribute("Value", "1")),
                new XElement(JsonNs + "ConnectionString",
                    new XAttribute("Id", "Conn1"),
                    new XAttribute("Name", "Default"),
                    new XAttribute("Value", "Server=.;")));

            compiler.ParseElement(intermediate, section, component, tx, ComponentContext());

            Assert.False(recorded.EncounteredError);
            var symbols = section.Symbols.OfType<JsonFileSymbol>().ToDictionary(s => s.Id.Id);
            Assert.NotEqual(0, symbols["Child1"].Flags & (int)JsonFlags.OnlyIfExists);
            Assert.Equal(".wixbak", symbols["Child1"].BackupSuffix);
            Assert.NotEqual(0, symbols["Conn1"].Flags & (int)JsonFlags.OnlyIfExists);
            Assert.Equal(".wixbak", symbols["Conn1"].BackupSuffix);
        }

        [Fact]
        public void JsonTransaction_InvalidOn_AndUnexpectedChild_AreErrors()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");

            var txBadOn = new XElement(JsonNs + "JsonTransaction",
                new XAttribute("Id", "TxBadOn"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("On", "never"),
                new XElement(JsonNs + "JsonFile",
                    new XAttribute("Id", "C1"),
                    new XAttribute("ElementPath", "$.a"),
                    new XAttribute("Value", "1")));
            compiler.ParseElement(intermediate, section, component, txBadOn, ComponentContext());
            Assert.True(recorded.EncounteredError);

            var (compiler2, intermediate2, section2, recorded2) = CreateHarness();
            var txBadChild = new XElement(JsonNs + "JsonTransaction",
                new XAttribute("Id", "TxBadChild"),
                new XAttribute("File", "[#ConfigJson]"),
                new XElement(JsonNs + "UnknownChild"));
            compiler2.ParseElement(intermediate2, section2, component, txBadChild, ComponentContext());
            Assert.True(recorded2.EncounteredError);

            var (compiler3, intermediate3, section3, recorded3) = CreateHarness();
            var badAction = new XElement(JsonNs + "JsonFile",
                new XAttribute("Id", "BadAct"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("Action", "bogusAction"),
                new XAttribute("ElementPath", "$.a"),
                new XAttribute("Value", "1"));
            compiler3.ParseElement(intermediate3, section3, component, badAction, ComponentContext());
            Assert.True(recorded3.EncounteredError);
        }

        [Theory]
        [InlineData("mergeJson", 65536, "$", "{\"a\":1}")]
        [InlineData("mergeJson", 65536, "/nested", "{\"a\":1}")]
        [InlineData("mergeFile", 131072, "$", "[#OverlayJson]")]
        [InlineData("mergeFile", 131072, "/nested", "[#OverlayJson]")]
        public void MergeActions_CompileWithJsonPathOrJsonPointerWithoutWarnings(string action, int expectedFlag, string path, string val)
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");
            var elem = new XElement(JsonNs + "JsonFile",
                new XAttribute("Id", "MergeOp"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("Action", action),
                new XAttribute("ElementPath", path),
                new XAttribute("Value", val),
                new XAttribute("AllowComments", "yes"),
                new XAttribute("CreateFile", "yes"));

            compiler.ParseElement(intermediate, section, component, elem, ComponentContext());

            Assert.False(recorded.EncounteredError);
            Assert.Empty(recorded.Warnings);
            var sym = Assert.Single(section.Symbols.OfType<JsonFileSymbol>());
            Assert.True((sym.Flags & expectedFlag) != 0);
            Assert.True((sym.Flags & (int)JsonFlags.AllowComments) != 0);
            Assert.True((sym.Flags & (int)JsonFlags.CreateFile) != 0);
        }

        [Fact]
        public void MergeJson_MissingValue_ReportsError()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");
            var elem = new XElement(JsonNs + "JsonFile",
                new XAttribute("Id", "BadMerge"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("Action", "mergeJson"),
                new XAttribute("ElementPath", "$"));

            compiler.ParseElement(intermediate, section, component, elem, ComponentContext());

            Assert.True(recorded.EncounteredError);
        }

        [Fact]
        public void CreateFile_WithReadValue_ReportsError()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");
            var elem = new XElement(JsonNs + "JsonFile",
                new XAttribute("Id", "BadCreateRead"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("Action", "readValue"),
                new XAttribute("ElementPath", "$.x"),
                new XAttribute("Property", "MY_PROP"),
                new XAttribute("CreateFile", "yes"));

            compiler.ParseElement(intermediate, section, component, elem, ComponentContext());

            Assert.True(recorded.EncounteredError);
        }

        [Fact]
        public void JsonTransaction_InheritsAllowCommentsAndCreateFileToChildren()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");
            var tx = new XElement(JsonNs + "JsonTransaction",
                new XAttribute("Id", "TxV74"),
                new XAttribute("File", "[#AppSettings]"),
                new XAttribute("AllowComments", "yes"),
                new XAttribute("CreateFile", "yes"),
                new XElement(JsonNs + "JsonFile",
                    new XAttribute("Id", "Child1"),
                    new XAttribute("Action", "mergeJson"),
                    new XAttribute("ElementPath", "$"),
                    new XAttribute("Value", "{\"a\":1}")),
                new XElement(JsonNs + "AppSettings",
                    new XAttribute("Id", "Child2"),
                    new XAttribute("Key", "Env"),
                    new XAttribute("Value", "Prod")));

            compiler.ParseElement(intermediate, section, component, tx, ComponentContext());

            Assert.False(recorded.EncounteredError);
            var symbols = section.Symbols.OfType<JsonFileSymbol>().ToList();
            Assert.Equal(2, symbols.Count);
            foreach (var sym in symbols)
            {
                Assert.True((sym.Flags & (int)JsonFlags.AllowComments) != 0);
                Assert.True((sym.Flags & (int)JsonFlags.CreateFile) != 0);
            }
        }

        [Fact]
        public void ParseJsonFile_CreateFileAndOnlyIfExists_ReportsError()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");
            var elem = new XElement(JsonNs + "JsonFile",
                new XAttribute("Id", "BadCreateOnlyIfExists"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("Action", "setValue"),
                new XAttribute("ElementPath", "$.a"),
                new XAttribute("Value", "1"),
                new XAttribute("CreateFile", "yes"),
                new XAttribute("OnlyIfExists", "yes"));

            compiler.ParseElement(intermediate, section, component, elem, ComponentContext());

            Assert.True(recorded.EncounteredError);
        }

        [Fact]
        public void ParseJsonTransaction_CreateFileAndOnlyIfExists_ReportsError()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");
            var tx = new XElement(JsonNs + "JsonTransaction",
                new XAttribute("Id", "BadTxCreateOnlyIfExists"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("CreateFile", "yes"),
                new XAttribute("OnlyIfExists", "yes"),
                new XElement(JsonNs + "JsonFile",
                    new XAttribute("Id", "TxChild"),
                    new XAttribute("Action", "setValue"),
                    new XAttribute("ElementPath", "$.a"),
                    new XAttribute("Value", "1")));

            compiler.ParseElement(intermediate, section, component, tx, ComponentContext());

            Assert.True(recorded.EncounteredError);
        }

        [Fact]
        public void ParseJsonFile_MergeJsonUnescapedBrackets_EmitsWarning()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");
            var elem = new XElement(JsonNs + "JsonFile",
                new XAttribute("Id", "MergeUnescaped"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("Action", "mergeJson"),
                new XAttribute("ElementPath", "$.items[0]"),
                new XAttribute("Value", "{\"a\":1}"));

            compiler.ParseElement(intermediate, section, component, elem, ComponentContext());

            Assert.False(recorded.EncounteredError);
            Assert.Contains(recorded.Warnings, w => w.Id == (int)Hegsie.Wix.JsonExtension.WarningMessages.Ids.UnescapedBracketsInElementPath);
        }

        [Fact]
        public void CreateIfMissing_OnSetValue_SetsFlag()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");
            var elem = new XElement(JsonNs + "JsonFile",
                new XAttribute("Id", "UpsertVal"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("Action", "setValue"),
                new XAttribute("ElementPath", "$.a.b.c"),
                new XAttribute("Value", "42"),
                new XAttribute("CreateIfMissing", "yes"));

            compiler.ParseElement(intermediate, section, component, elem, ComponentContext());

            Assert.False(recorded.EncounteredError);
            var symbol = Assert.Single(section.Symbols.OfType<JsonFileSymbol>());
            Assert.True((symbol.Flags & (int)JsonFlags.SetValue) != 0);
            Assert.True((symbol.Flags & (int)JsonFlags.CreateIfMissing) != 0);
        }

        [Fact]
        public void CreateIfMissing_OnNonSetValue_ReportsError()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");
            var elem = new XElement(JsonNs + "JsonFile",
                new XAttribute("Id", "BadUpsert"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("Action", "deleteValue"),
                new XAttribute("ElementPath", "$.a.b"),
                new XAttribute("CreateIfMissing", "yes"));

            compiler.ParseElement(intermediate, section, component, elem, ComponentContext());

            Assert.True(recorded.EncounteredError);
        }

        [Fact]
        public void Condition_OnJsonFileAndInheritedViaTransaction()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");
            var tx = new XElement(JsonNs + "JsonTransaction",
                new XAttribute("Id", "TxCond"),
                new XAttribute("File", "[#AppSettings]"),
                new XAttribute("Condition", "ENABLE_FEATURE = 1"),
                new XAttribute("CreateIfMissing", "yes"),
                new XElement(JsonNs + "JsonFile",
                    new XAttribute("Id", "ChildInherited"),
                    new XAttribute("Action", "setValue"),
                    new XAttribute("ElementPath", "$.a.b"),
                    new XAttribute("Value", "true")),
                new XElement(JsonNs + "JsonFile",
                    new XAttribute("Id", "ChildOverride"),
                    new XAttribute("Action", "setValue"),
                    new XAttribute("ElementPath", "$.a.c"),
                    new XAttribute("Value", "false"),
                    new XAttribute("Condition", "OVERRIDE = 1")),
                new XElement(JsonNs + "AppSettings",
                    new XAttribute("Id", "ChildComposite"),
                    new XAttribute("Key", "Env"),
                    new XAttribute("Value", "Prod")));

            compiler.ParseElement(intermediate, section, component, tx, ComponentContext());

            Assert.False(recorded.EncounteredError);
            var symbols = section.Symbols.OfType<JsonFileSymbol>().ToList();
            Assert.Equal(3, symbols.Count);
            Assert.Equal("ENABLE_FEATURE = 1", symbols[0].Condition);
            Assert.True((symbols[0].Flags & (int)JsonFlags.CreateIfMissing) != 0);
            Assert.Equal("OVERRIDE = 1", symbols[1].Condition);
            Assert.Equal("ENABLE_FEATURE = 1", symbols[2].Condition);
        }

        [Fact]
        public void Sensitive_OnReadValue_IsAllowedAndWarnsWhenPropertyNotHidden()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            section.AddSymbol(new PropertySymbol(new SourceLineNumber("test.wxs", 1), new Identifier(AccessModifier.Section, "SECRET_TOKEN"))
            {
                Value = string.Empty
            });

            var component = new XElement(WixNs + "Component");
            var elem = new XElement(JsonNs + "JsonFile",
                new XAttribute("Id", "ReadSecret"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("Action", "readValue"),
                new XAttribute("ElementPath", "$.auth.token"),
                new XAttribute("Property", "SECRET_TOKEN"),
                new XAttribute("Sensitive", "yes"));

            compiler.ParseElement(intermediate, section, component, elem, ComponentContext());
            var messaging = DispatchProxy.Create<IMessaging, CompilerProxy>();
            ((CompilerProxy)(object)messaging).Recorded = recorded;
            JsonWindowsInstallerBackendBinderExtension.ValidateSensitiveSymbols(section, messaging);

            Assert.False(recorded.EncounteredError);
            var symbol = Assert.Single(section.Symbols.OfType<JsonFileSymbol>());
            Assert.True((symbol.Flags & (int)JsonFlags.ReadValue) != 0);
            Assert.True((symbol.Flags & (int)JsonFlags.Sensitive) != 0);
            Assert.Contains(recorded.Warnings, w => w.Id == (int)Hegsie.Wix.JsonExtension.WarningMessages.Ids.SensitivePropertyShouldBeHidden);
        }

        [Fact]
        public void CreateIfMissing_WithOnlyIfExists_ReportsError()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");
            var elem = new XElement(JsonNs + "JsonFile",
                new XAttribute("Id", "BadCombo"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("Action", "setValue"),
                new XAttribute("ElementPath", "$.a.b"),
                new XAttribute("Value", "1"),
                new XAttribute("CreateIfMissing", "yes"),
                new XAttribute("OnlyIfExists", "yes"));

            compiler.ParseElement(intermediate, section, component, elem, ComponentContext());
            Assert.True(recorded.EncounteredError);

            var (compiler2, intermediate2, section2, recorded2) = CreateHarness();
            var tx = new XElement(JsonNs + "JsonTransaction",
                new XAttribute("Id", "BadTxCombo"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("CreateIfMissing", "yes"),
                new XAttribute("OnlyIfExists", "yes"),
                new XElement(JsonNs + "JsonFile",
                    new XAttribute("Id", "Child"),
                    new XAttribute("Action", "setValue"),
                    new XAttribute("ElementPath", "$.a"),
                    new XAttribute("Value", "1")));

            compiler2.ParseElement(intermediate2, section2, component, tx, ComponentContext());
            Assert.True(recorded2.EncounteredError);
        }

        [Fact]
        public void JsonTransaction_CreateIfMissing_InheritedByLoggingLevelComposite()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");
            var tx = new XElement(JsonNs + "JsonTransaction",
                new XAttribute("Id", "TxLogUpsert"),
                new XAttribute("File", "[#AppSettings]"),
                new XAttribute("CreateIfMissing", "yes"),
                new XElement(JsonNs + "LoggingLevel",
                    new XAttribute("Id", "LogDef"),
                    new XAttribute("Category", "Default"),
                    new XAttribute("Level", "Warning")));

            compiler.ParseElement(intermediate, section, component, tx, ComponentContext());

            Assert.False(recorded.EncounteredError);
            var symbol = Assert.Single(section.Symbols.OfType<JsonFileSymbol>());
            Assert.True((symbol.Flags & (int)JsonFlags.SetValue) != 0);
            Assert.True((symbol.Flags & (int)JsonFlags.CreateIfMissing) != 0);
        }

        [Fact]
        public void PreserveSettings_EmitsReadAndConditionalMergeSymbols()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");
            var elem = new XElement(JsonNs + "PreserveSettings",
                new XAttribute("Id", "Custom"),
                new XAttribute("File", "[#AppSettings]"),
                new XAttribute("ElementPath", "$.CustomSettings"),
                new XAttribute("Sequence", "15"));

            compiler.ParseElement(intermediate, section, component, elem, ComponentContext());

            Assert.False(recorded.EncounteredError);
            var symbols = section.Symbols.OfType<JsonFileSymbol>().ToList();
            Assert.Equal(2, symbols.Count);

            var readSym = symbols[0];
            Assert.Equal("Custom_Read", readSym.Id.Id);
            Assert.True((readSym.Flags & (int)JsonFlags.ReadValue) != 0);
            Assert.True((readSym.Flags & (int)JsonFlags.OnlyIfExists) != 0);
            Assert.StartsWith("WIXJSON_PRESERVE_CUSTOM_", readSym.Property);
            Assert.Equal(15, readSym.Sequence);

            var restoreSym = symbols[1];
            Assert.Equal("Custom_Restore", restoreSym.Id.Id);
            Assert.True((restoreSym.Flags & (int)JsonFlags.MergeJson) != 0);
            Assert.Equal($"[{readSym.Property}]", restoreSym.Value);
            Assert.Equal(readSym.Property, restoreSym.Condition);
            Assert.Equal(15, restoreSym.Sequence);
        }

        [Fact]
        public void PreserveSettings_InsideTransaction_InheritsDefaultsAndCustomAttributes()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");
            var tx = new XElement(JsonNs + "JsonTransaction",
                new XAttribute("Id", "TxPreserve"),
                new XAttribute("File", "[#AppSettings]"),
                new XAttribute("AllowComments", "yes"),
                new XAttribute("Condition", "UPGRADING"),
                new XElement(JsonNs + "PreserveSettings",
                    new XAttribute("Id", "Auth"),
                    new XAttribute("ElementPath", "$.Auth"),
                    new XAttribute("Property", "SAVED_AUTH"),
                    new XAttribute("Sensitive", "yes")));

            compiler.ParseElement(intermediate, section, component, tx, ComponentContext());

            Assert.False(recorded.EncounteredError);
            var symbols = section.Symbols.OfType<JsonFileSymbol>().ToList();
            Assert.Equal(2, symbols.Count);
            Assert.True((symbols[0].Flags & (int)JsonFlags.AllowComments) != 0);
            Assert.True((symbols[0].Flags & (int)JsonFlags.Sensitive) != 0);
            Assert.Equal("SAVED_AUTH", symbols[0].Property);
            Assert.True((symbols[1].Flags & (int)JsonFlags.AllowComments) != 0);
            Assert.True((symbols[1].Flags & (int)JsonFlags.Sensitive) != 0);
            Assert.Equal("(UPGRADING) AND SAVED_AUTH", symbols[1].Condition);
        }

        [Fact]
        public void PreserveSettings_ExplicitCondition_CollisionResistance_Sequence_AndTxExistenceGuard()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");

            // Explicit Condition must still guard with snapshot property, and standalone default sequence must match between Read and Restore.
            var dotted = new XElement(JsonNs + "PreserveSettings",
                new XAttribute("Id", "Auth.Config"),
                new XAttribute("File", "[#AppSettings]"),
                new XAttribute("ElementPath", "$.Auth"),
                new XAttribute("Condition", "NOT Installed"));
            var underscored = new XElement(JsonNs + "PreserveSettings",
                new XAttribute("Id", "Auth_Config"),
                new XAttribute("File", "[#AppSettings]"),
                new XAttribute("ElementPath", "$.Auth2"));

            compiler.ParseElement(intermediate, section, component, dotted, ComponentContext());
            compiler.ParseElement(intermediate, section, component, underscored, ComponentContext());

            Assert.False(recorded.EncounteredError);
            var symbols = section.Symbols.OfType<JsonFileSymbol>().ToList();
            Assert.Equal(4, symbols.Count);
            Assert.Equal(symbols[0].Sequence, symbols[1].Sequence);
            Assert.Equal(symbols[0].Sequence + 1, symbols[2].Sequence);
            Assert.Equal(symbols[2].Sequence, symbols[3].Sequence);
            Assert.NotEqual(symbols[0].Property, symbols[2].Property);
            Assert.Equal($"(NOT Installed) AND {symbols[0].Property}", symbols[1].Condition);

            // Transaction OnlyIfExists should propagate to PreserveSettings restore symbol.
            var (compiler2, intermediate2, section2, recorded2) = CreateHarness();
            var tx = new XElement(JsonNs + "JsonTransaction",
                new XAttribute("Id", "TxGuard"),
                new XAttribute("File", "[#AppSettings]"),
                new XAttribute("OnlyIfExists", "yes"),
                new XElement(JsonNs + "PreserveSettings",
                    new XAttribute("Id", "Guarded"),
                    new XAttribute("ElementPath", "$.Guarded")));
            compiler2.ParseElement(intermediate2, section2, component, tx, ComponentContext());
            Assert.False(recorded2.EncounteredError);
            var txSymbols = section2.Symbols.OfType<JsonFileSymbol>().ToList();
            Assert.True((txSymbols[1].Flags & (int)JsonFlags.OnlyIfExists) != 0);
        }

        [Fact]
        public void JsonTransaction_CreateIfMissing_OnlyInheritedBySetValueChildren()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");
            var tx = new XElement(JsonNs + "JsonTransaction",
                new XAttribute("Id", "TxMixed"),
                new XAttribute("File", "[#AppSettings]"),
                new XAttribute("CreateIfMissing", "yes"),
                new XElement(JsonNs + "JsonFile",
                    new XAttribute("Id", "SetRow"),
                    new XAttribute("Action", "setValue"),
                    new XAttribute("ElementPath", "$.a.b"),
                    new XAttribute("Value", "1")),
                new XElement(JsonNs + "JsonFile",
                    new XAttribute("Id", "DelRow"),
                    new XAttribute("Action", "deleteValue"),
                    new XAttribute("ElementPath", "$.old")));

            compiler.ParseElement(intermediate, section, component, tx, ComponentContext());
            Assert.False(recorded.EncounteredError);
            var symbols = section.Symbols.OfType<JsonFileSymbol>().ToList();
            Assert.Equal(2, symbols.Count);
            Assert.True((symbols[0].Flags & (int)JsonFlags.CreateIfMissing) != 0);
            Assert.True((symbols[1].Flags & (int)JsonFlags.CreateIfMissing) == 0);
        }

        [Fact]
        public void Sensitive_DefaultValuePropertyReference_WarnsEvenWhenUnformatted()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            section.AddSymbol(new PropertySymbol(new SourceLineNumber("test.wxs", 1), new Identifier(AccessModifier.Section, "DEST_SECRET"))
            {
                Value = string.Empty
            });
            section.AddSymbol(new WixPropertySymbol(new SourceLineNumber("test.wxs", 1), new Identifier(AccessModifier.Section, "DEST_SECRET"))
            {
                PropertyRef = "DEST_SECRET",
                Hidden = true
            });
            section.AddSymbol(new PropertySymbol(new SourceLineNumber("test.wxs", 2), new Identifier(AccessModifier.Section, "FALLBACK_SECRET"))
            {
                Value = string.Empty
            });

            var component = new XElement(WixNs + "Component");
            var elem = new XElement(JsonNs + "JsonFile",
                new XAttribute("Id", "ReadWithFallback"),
                new XAttribute("File", "[#ConfigJson]"),
                new XAttribute("Action", "readValue"),
                new XAttribute("ElementPath", "$.auth.token"),
                new XAttribute("Property", "DEST_SECRET"),
                new XAttribute("DefaultValue", "[FALLBACK_SECRET]"),
                new XAttribute("Formatted", "no"),
                new XAttribute("Sensitive", "yes"));

            compiler.ParseElement(intermediate, section, component, elem, ComponentContext());
            var messaging = DispatchProxy.Create<IMessaging, CompilerProxy>();
            ((CompilerProxy)(object)messaging).Recorded = recorded;
            JsonWindowsInstallerBackendBinderExtension.ValidateSensitiveSymbols(section, messaging);

            Assert.Contains(recorded.Warnings, w => w.Id == (int)Hegsie.Wix.JsonExtension.WarningMessages.Ids.SensitivePropertyShouldBeHidden);
        }

        [Fact]
        public void PreserveSettings_SensitiveAutoProperty_EmitsHiddenWixPropertySymbol()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");
            var elem = new XElement(JsonNs + "PreserveSettings",
                new XAttribute("Id", "Secrets"),
                new XAttribute("File", "[#AppSettings]"),
                new XAttribute("ElementPath", "$.Secrets"),
                new XAttribute("Sensitive", "yes"));

            compiler.ParseElement(intermediate, section, component, elem, ComponentContext());

            var hiddenProp = Assert.Single(section.Symbols.OfType<WixPropertySymbol>());
            Assert.StartsWith("WIXJSON_PRESERVE_SECRETS_", hiddenProp.PropertyRef);
            Assert.True(hiddenProp.Hidden);

            var messaging = DispatchProxy.Create<IMessaging, CompilerProxy>();
            ((CompilerProxy)(object)messaging).Recorded = recorded;
            JsonWindowsInstallerBackendBinderExtension.ValidateSensitiveSymbols(section, messaging);
            Assert.DoesNotContain(recorded.Warnings, w => w.Id == (int)Hegsie.Wix.JsonExtension.WarningMessages.Ids.SensitivePropertyShouldBeHidden);

            // Existing user-declared WixPropertySymbol for an uppercase auto-generated property must not be duplicated.
            var (c2, i2, s2, r2) = CreateHarness();
            s2.AddSymbol(new WixPropertySymbol(new SourceLineNumber("test.wxs", 1), new Identifier(AccessModifier.Section, "WIXJSON_PRESERVE_PREDECLARED"))
            {
                PropertyRef = "WIXJSON_PRESERVE_PREDECLARED",
                Hidden = true
            });
            c2.ParseElement(i2, s2, component,
                new XElement(JsonNs + "PreserveSettings",
                    new XAttribute("Id", "PREDECLARED"),
                    new XAttribute("File", "[#AppSettings]"),
                    new XAttribute("ElementPath", "$.Secrets"),
                    new XAttribute("Sensitive", "yes")),
                ComponentContext());
            Assert.False(r2.EncounteredError);
            Assert.Single(s2.Symbols.OfType<WixPropertySymbol>());
        }

        [Fact]
        public void PreserveSettings_CaseDistinctIds_AndIncompatibleTransactionDefaults()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component");

            compiler.ParseElement(intermediate, section, component,
                new XElement(JsonNs + "PreserveSettings",
                    new XAttribute("Id", "Config"),
                    new XAttribute("File", "[#AppSettings]"),
                    new XAttribute("ElementPath", "$.a")),
                ComponentContext());
            compiler.ParseElement(intermediate, section, component,
                new XElement(JsonNs + "PreserveSettings",
                    new XAttribute("Id", "CONFIG"),
                    new XAttribute("File", "[#AppSettings]"),
                    new XAttribute("ElementPath", "$.b")),
                ComponentContext());

            Assert.False(recorded.EncounteredError);
            var symbols = section.Symbols.OfType<JsonFileSymbol>().ToList();
            Assert.Equal(4, symbols.Count);
            Assert.StartsWith("WIXJSON_PRESERVE_CONFIG_", symbols[0].Property);
            Assert.Equal("WIXJSON_PRESERVE_CONFIG", symbols[2].Property);
            Assert.NotEqual(symbols[0].Property, symbols[2].Property);

            // Inherited OnlyIfNotExists="yes" must be rejected on PreserveSettings.
            var (c2, i2, s2, r2) = CreateHarness();
            c2.ParseElement(i2, s2, component,
                new XElement(JsonNs + "JsonTransaction",
                    new XAttribute("Id", "TxNotExists"),
                    new XAttribute("File", "[#AppSettings]"),
                    new XAttribute("OnlyIfNotExists", "yes"),
                    new XElement(JsonNs + "PreserveSettings",
                        new XAttribute("Id", "P1"),
                        new XAttribute("ElementPath", "$.a"))),
                ComponentContext());
            Assert.True(r2.EncounteredError);

            // Inherited On="uninstall" and On="both" must be rejected on PreserveSettings.
            foreach (var badOn in new[] { "uninstall", "both" })
            {
                var (c3, i3, s3, r3) = CreateHarness();
                c3.ParseElement(i3, s3, component,
                    new XElement(JsonNs + "JsonTransaction",
                        new XAttribute("Id", "TxBadOn"),
                        new XAttribute("File", "[#AppSettings]"),
                        new XAttribute("On", badOn),
                        new XElement(JsonNs + "PreserveSettings",
                            new XAttribute("Id", "P2"),
                            new XAttribute("ElementPath", "$.a"))),
                    ComponentContext());
                Assert.True(r3.EncounteredError);
            }
        }

        [Fact]
        public void LoggingLevel_DottedCategory_EmitsEscapedBracketSelector()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component", new XAttribute("Id", "C1"));

            compiler.ParseElement(intermediate, section, component,
                new XElement(JsonNs + "LoggingLevel",
                    new XAttribute("Id", "LogAspNet"),
                    new XAttribute("File", "[#AppSettings]"),
                    new XAttribute("Category", "Microsoft.AspNetCore"),
                    new XAttribute("Level", "Warning")),
                ComponentContext());

            Assert.False(recorded.EncounteredError);
            var symbol = Assert.Single(section.Symbols.OfType<JsonFileSymbol>());
            Assert.Equal(@"$.Logging.LogLevel[\[]'Microsoft.AspNetCore'[\]]", symbol.ElementPath);
        }

        [Fact]
        public void AppSettings_CreateIfMissingNo_DoesNotInheritTransactionCreationFlags()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component", new XAttribute("Id", "C1"));

            compiler.ParseElement(intermediate, section, component,
                new XElement(JsonNs + "JsonTransaction",
                    new XAttribute("Id", "TxCreate"),
                    new XAttribute("File", "[#AppSettings]"),
                    new XAttribute("CreateIfMissing", "yes"),
                    new XAttribute("CreateFile", "yes"),
                    new XElement(JsonNs + "AppSettings",
                        new XAttribute("Id", "AppNoCreate"),
                        new XAttribute("Key", "Feature.Mode"),
                        new XAttribute("Value", "Strict"),
                        new XAttribute("CreateIfMissing", "no"))),
                ComponentContext());

            Assert.False(recorded.EncounteredError);
            var symbol = Assert.Single(section.Symbols.OfType<JsonFileSymbol>());
            Assert.NotEqual(0, symbol.Flags & (int)JsonFlags.SetValue);
            Assert.NotEqual(0, symbol.Flags & (int)JsonFlags.OnlyIfExists);
            Assert.Equal(0, symbol.Flags & (int)JsonFlags.CreateIfMissing);
            Assert.Equal(0, symbol.Flags & (int)JsonFlags.CreateFile);
        }

        [Fact]
        public void PreserveSettings_LongId_ProducesBoundedDistinctPrimaryKeys()
        {
            var (compiler, intermediate, section, recorded) = CreateHarness();
            var component = new XElement(WixNs + "Component", new XAttribute("Id", "C1"));
            string longIdA = new string('A', 68) + "1";
            string longIdB = new string('A', 68) + "2";

            compiler.ParseElement(intermediate, section, component,
                new XElement(JsonNs + "PreserveSettings",
                    new XAttribute("Id", longIdA),
                    new XAttribute("File", "[#AppSettings]"),
                    new XAttribute("ElementPath", "$.a")),
                ComponentContext());
            compiler.ParseElement(intermediate, section, component,
                new XElement(JsonNs + "PreserveSettings",
                    new XAttribute("Id", longIdB),
                    new XAttribute("File", "[#AppSettings]"),
                    new XAttribute("ElementPath", "$.b")),
                ComponentContext());

            Assert.False(recorded.EncounteredError);
            var symbols = section.Symbols.OfType<JsonFileSymbol>().ToList();
            Assert.Equal(4, symbols.Count);
            Assert.All(symbols, s => Assert.True(s.Id.Id.Length <= 72, $"Row id '{s.Id.Id}' exceeded 72 chars"));
            Assert.Equal(4, symbols.Select(s => s.Id.Id).Distinct().Count());
        }

        [Fact]
        public void FlagsColumnDefinition_AllowsHighBitFlags()
        {
            var flagsCol = System.Array.Find(JsonFileTableDefinitions.JsonFile.Columns, c => c.Name == "Flags");
            Assert.NotNull(flagsCol);
            Assert.True(flagsCol.MaxValue >= (int)JsonFlags.CreateIfMissing);
            Assert.Contains(JsonFileTableDefinitions.JsonFile.Columns, c => c.Name == "Condition");

            var propertyCol = System.Array.Find(JsonFileTableDefinitions.JsonFile.Columns, c => c.Name == "Property");
            Assert.NotNull(propertyCol);
            Assert.Equal(WixToolset.Data.WindowsInstaller.ColumnCategory.Identifier, propertyCol.Category);
            Assert.Equal(WixToolset.Data.WindowsInstaller.ColumnModularizeType.Column, propertyCol.ModularizeType);
        }
    }
}
