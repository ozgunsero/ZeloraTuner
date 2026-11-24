# Generates ZeloraTuner.sln (dotnet sln add mishandles the existing solution folders).
# Usage: python tools/gen_sln.py <repo root>
import os, sys
os.chdir(sys.argv[1])
VC = '{8BC9CEB8-8B4A-11D0-8D11-00A0C91E2BEB}'
CS = '{9A19103F-16F7-4668-BE54-9A1E7A4F7556}'
SF = '{2150E333-8FDC-42A3-9474-1A3956D46DE8}'
F_NATIVE = '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C10}'
F_TESTS = '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C11}'
F_ITEMS = '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C12}'
F_MANAGED = '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C13}'
N = 'src\\Native\\'
M = 'src\\Managed\\'
projects = [
    (VC, 'ZeloraTuner.SharedIPC', N + 'ZeloraTuner.SharedIPC\\ZeloraTuner.SharedIPC.vcxproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C01}', F_NATIVE),
    (VC, 'ZeloraTuner.TelemetryCore', N + 'ZeloraTuner.TelemetryCore\\ZeloraTuner.TelemetryCore.vcxproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C02}', F_NATIVE),
    (VC, 'ZeloraTuner.TelemetryHost', N + 'ZeloraTuner.TelemetryHost\\ZeloraTuner.TelemetryHost.vcxproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C03}', F_NATIVE),
    (VC, 'ZeloraTuner.TelemetryConsole', N + 'ZeloraTuner.TelemetryConsole\\ZeloraTuner.TelemetryConsole.vcxproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C04}', F_NATIVE),
    (VC, 'ZeloraTuner.OverlayCore', N + 'ZeloraTuner.OverlayCore\\ZeloraTuner.OverlayCore.vcxproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C06}', F_NATIVE),
    (VC, 'ZeloraTuner.Overlay', N + 'ZeloraTuner.Overlay\\ZeloraTuner.Overlay.vcxproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C07}', F_NATIVE),
    (VC, 'ZeloraTuner.RenderHook', N + 'ZeloraTuner.RenderHook\\ZeloraTuner.RenderHook.vcxproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C08}', F_NATIVE),
    (VC, 'ZeloraTuner.Injector', N + 'ZeloraTuner.Injector\\ZeloraTuner.Injector.vcxproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C09}', F_NATIVE),
    (VC, 'ZeloraTuner.HookTestApp', 'tests\\ZeloraTuner.HookTestApp\\ZeloraTuner.HookTestApp.vcxproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C0A}', F_TESTS),
    (VC, 'ZeloraTuner.NativeTests', 'tests\\ZeloraTuner.NativeTests\\ZeloraTuner.NativeTests.vcxproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C05}', F_TESTS),
    (CS, 'ZeloraTuner.Telemetry.Client', M + 'ZeloraTuner.Telemetry.Client\\ZeloraTuner.Telemetry.Client.csproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C20}', F_MANAGED),
    (CS, 'ZeloraTuner.Core', M + 'ZeloraTuner.Core\\ZeloraTuner.Core.csproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C21}', F_MANAGED),
    (CS, 'ZeloraTuner.Localization', M + 'ZeloraTuner.Localization\\ZeloraTuner.Localization.csproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C22}', F_MANAGED),
    (CS, 'ZeloraTuner.Companion', M + 'ZeloraTuner.Companion\\ZeloraTuner.Companion.csproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C25}', F_MANAGED),
    (CS, 'ZeloraTuner.DesktopHub', M + 'ZeloraTuner.DesktopHub\\ZeloraTuner.DesktopHub.csproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C23}', F_MANAGED),
    (CS, 'ZeloraTuner.ManagedTests', 'tests\\ZeloraTuner.ManagedTests\\ZeloraTuner.ManagedTests.csproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C24}', F_TESTS),
]
s = ['', 'Microsoft Visual Studio Solution File, Format Version 12.00', '# Visual Studio Version 18',
     'VisualStudioVersion = 18.0.0.0', 'MinimumVisualStudioVersion = 10.0.40219.1']
for name, guid in (('Native', F_NATIVE), ('Managed', F_MANAGED), ('Tests', F_TESTS)):
    s += ['Project("%s") = "%s", "%s", "%s"' % (SF, name, name, guid), 'EndProject']
s += ['Project("%s") = "Solution Items", "Solution Items", "%s"' % (SF, F_ITEMS),
      '\tProjectSection(SolutionItems) = preProject',
      '\t\tbuild\\ZeloraTuner.Native.props = build\\ZeloraTuner.Native.props',
      '\t\tbuild\\ZeloraTuner.Managed.props = build\\ZeloraTuner.Managed.props',
      '\t\tdocs\\ARCHITECTURE.md = docs\\ARCHITECTURE.md',
      '\tEndProjectSection', 'EndProject']
for t, n, p, g, _ in projects:
    s += ['Project("%s") = "%s", "%s", "%s"' % (t, n, p, g), 'EndProject']
s += ['Global', '\tGlobalSection(SolutionConfigurationPlatforms) = preSolution', '\t\tDebug|x64 = Debug|x64',
      '\t\tRelease|x64 = Release|x64', '\tEndGlobalSection', '\tGlobalSection(ProjectConfigurationPlatforms) = postSolution']
for t, n, p, g, _ in projects:
    for c in ('Debug', 'Release'):
        s += ['\t\t%s.%s|x64.ActiveCfg = %s|x64' % (g, c, c), '\t\t%s.%s|x64.Build.0 = %s|x64' % (g, c, c)]
s += ['\tEndGlobalSection', '\tGlobalSection(SolutionProperties) = preSolution', '\t\tHideSolutionNode = FALSE', '\tEndGlobalSection',
      '\tGlobalSection(NestedProjects) = preSolution']
for t, n, p, g, f in projects:
    s.append('\t\t%s = %s' % (g, f))
s += ['\tEndGlobalSection', 'EndGlobal', '']
with open('ZeloraTuner.sln', 'w', encoding='utf-8-sig', newline='\r\n') as fh:
    fh.write('\n'.join(s))
print('sln written:', len(projects), 'projects')
