# Generates ZeloraPulse.sln (dotnet sln add mishandles the existing solution folders).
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
    (VC, 'ZeloraPulse.SharedIPC', N + 'ZeloraPulse.SharedIPC\\ZeloraPulse.SharedIPC.vcxproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C01}', F_NATIVE),
    (VC, 'ZeloraPulse.TelemetryCore', N + 'ZeloraPulse.TelemetryCore\\ZeloraPulse.TelemetryCore.vcxproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C02}', F_NATIVE),
    (VC, 'ZeloraPulse.TelemetryHost', N + 'ZeloraPulse.TelemetryHost\\ZeloraPulse.TelemetryHost.vcxproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C03}', F_NATIVE),
    (VC, 'ZeloraPulse.TelemetryConsole', N + 'ZeloraPulse.TelemetryConsole\\ZeloraPulse.TelemetryConsole.vcxproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C04}', F_NATIVE),
    (VC, 'ZeloraPulse.OverlayCore', N + 'ZeloraPulse.OverlayCore\\ZeloraPulse.OverlayCore.vcxproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C06}', F_NATIVE),
    (VC, 'ZeloraPulse.Overlay', N + 'ZeloraPulse.Overlay\\ZeloraPulse.Overlay.vcxproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C07}', F_NATIVE),
    (VC, 'ZeloraPulse.RenderHook', N + 'ZeloraPulse.RenderHook\\ZeloraPulse.RenderHook.vcxproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C08}', F_NATIVE),
    (VC, 'ZeloraPulse.Injector', N + 'ZeloraPulse.Injector\\ZeloraPulse.Injector.vcxproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C09}', F_NATIVE),
    (VC, 'ZeloraPulse.HookTestApp', 'tests\\ZeloraPulse.HookTestApp\\ZeloraPulse.HookTestApp.vcxproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C0A}', F_TESTS),
    (VC, 'ZeloraPulse.NativeTests', 'tests\\ZeloraPulse.NativeTests\\ZeloraPulse.NativeTests.vcxproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C05}', F_TESTS),
    (CS, 'ZeloraPulse.Telemetry.Client', M + 'ZeloraPulse.Telemetry.Client\\ZeloraPulse.Telemetry.Client.csproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C20}', F_MANAGED),
    (CS, 'ZeloraPulse.Core', M + 'ZeloraPulse.Core\\ZeloraPulse.Core.csproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C21}', F_MANAGED),
    (CS, 'ZeloraPulse.Localization', M + 'ZeloraPulse.Localization\\ZeloraPulse.Localization.csproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C22}', F_MANAGED),
    (CS, 'ZeloraPulse.Companion', M + 'ZeloraPulse.Companion\\ZeloraPulse.Companion.csproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C25}', F_MANAGED),
    (CS, 'ZeloraPulse.DesktopHub', M + 'ZeloraPulse.DesktopHub\\ZeloraPulse.DesktopHub.csproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C23}', F_MANAGED),
    (CS, 'ZeloraPulse.ManagedTests', 'tests\\ZeloraPulse.ManagedTests\\ZeloraPulse.ManagedTests.csproj', '{6B2C1E10-3F4A-4C61-9A0E-1D2F3A4B5C24}', F_TESTS),
]
s = ['', 'Microsoft Visual Studio Solution File, Format Version 12.00', '# Visual Studio Version 18',
     'VisualStudioVersion = 18.0.0.0', 'MinimumVisualStudioVersion = 10.0.40219.1']
for name, guid in (('Native', F_NATIVE), ('Managed', F_MANAGED), ('Tests', F_TESTS)):
    s += ['Project("%s") = "%s", "%s", "%s"' % (SF, name, name, guid), 'EndProject']
s += ['Project("%s") = "Solution Items", "Solution Items", "%s"' % (SF, F_ITEMS),
      '\tProjectSection(SolutionItems) = preProject',
      '\t\tbuild\\ZeloraPulse.Native.props = build\\ZeloraPulse.Native.props',
      '\t\tbuild\\ZeloraPulse.Managed.props = build\\ZeloraPulse.Managed.props',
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
with open('ZeloraPulse.sln', 'w', encoding='utf-8-sig', newline='\r\n') as fh:
    fh.write('\n'.join(s))
print('sln written:', len(projects), 'projects')
