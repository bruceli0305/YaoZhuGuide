param(
    [Parameter(Mandatory)][ValidatePattern('^\d+\.\d+\.\d+$')][string]$Version,
    [ValidateSet('v143', 'v145')][string]$PlatformToolset = 'v145'
)
$ErrorActionPreference = 'Stop'
if (-not $env:VCToolsInstallDir) { throw 'Run from an x64 Native Tools PowerShell prompt.' }
Push-Location $PSScriptRoot
try {
    $project = if (Test-Path -LiteralPath 'YaoZhuGuide.vcxproj') { 'YaoZhuGuide.vcxproj' } else { 'TyriaAtlasBrowser.vcxproj' }
    $source = if ($project -eq 'YaoZhuGuide.vcxproj') { 'YaoZhuGuide.cpp' } else { 'TyriaAtlasBrowser.cpp' }
    $parts = $Version.Split('.')
    $versionPattern = '\{' + ($parts -join ',\s*') + ',\s*0\}'
    if ((Get-Content -LiteralPath $source -Raw) -notmatch $versionPattern) { throw 'Release version does not match the addon definition.' }
    & msbuild $project /m /t:Rebuild /p:Configuration=Release /p:Platform=x64 "/p:PlatformToolset=$PlatformToolset" /p:WindowsTargetPlatformVersion=10.0 /v:minimal /nologo
    if ($LASTEXITCODE -ne 0) { throw 'Release build failed.' }
    & cmd.exe /d /c tests\build-checks.cmd
    if ($LASTEXITCODE -ne 0) { throw 'Native DLL checks failed.' }
    $stage = Join-Path $PSScriptRoot "build\release\v$Version"
    New-Item -ItemType Directory -Path $stage -Force | Out-Null
    $dll = Join-Path $stage 'YaoZhuGuide.dll'
    Copy-Item -LiteralPath 'build\x64\Release\YaoZhuGuide.dll' -Destination $dll -Force
    $zip = Join-Path $stage "YaoZhuGuide-v$Version.zip"
    Compress-Archive -LiteralPath $dll -DestinationPath $zip -Force
    function Get-ReleaseHash([string]$Path) {
        $sha = [Security.Cryptography.SHA256]::Create()
        try { return ([BitConverter]::ToString($sha.ComputeHash([IO.File]::ReadAllBytes($Path)))).Replace('-', '').ToLowerInvariant() }
        finally { $sha.Dispose() }
    }
    $manifest = [ordered]@{
        version = $Version
        signature = 'EA4022D7'
        provider = 2
        updateLink = 'https://github.com/bruceli0305/YaoZhuGuide'
        dllSha256 = Get-ReleaseHash $dll
        zipSha256 = Get-ReleaseHash $zip
    }
    $manifestPath = Join-Path $stage "YaoZhuGuide-v$Version.json"
    [IO.File]::WriteAllText($manifestPath, ($manifest | ConvertTo-Json) + "`n", [Text.UTF8Encoding]::new($false))
    & python tests/verify-release.py --tag "v$Version"
    if ($LASTEXITCODE -ne 0) { throw 'Release package validation failed.' }
    Write-Output "Prepared v$Version (local only): $dll"
    Write-Output "Package: $zip"
    Write-Output "Manifest: $manifestPath"
} finally { Pop-Location }
