param(
    [ValidateSet('v143', 'v145')][string]$PlatformToolset = 'v145',
    [string]$MSBuildPath = 'msbuild'
)
$ErrorActionPreference = 'Stop'
Push-Location $PSScriptRoot
try {
    $version = '2.0.3'
    $project = 'nexus-addon/TyriaAtlasBrowser/native/Guide.vcxproj'
    $build = Join-Path $PSScriptRoot 'build/native'
    $download = Join-Path $build 'published/CoSNetwork.exe'
    New-Item -ItemType Directory -Path (Split-Path $download -Parent) -Force | Out-Null
    $helperSha = 'B12E5C11E6ECD1A455B6C1004C6F7D2720C941B72CC95EED26D7C57372F2BFE4'
    $helperUrl = 'https://gw2.org.cn/downloads/plugins/cos-network/0.1.0/CoSNetwork.exe'
    & curl.exe -fsS --proto '=https' --max-time 30 -o $download $helperUrl
    if ($LASTEXITCODE -ne 0 -or (Get-FileHash -LiteralPath $download).Hash -ne $helperSha) {
        throw 'The published CoSNetwork.exe failed SHA-256 verification.'
    }
    $buildOptions = @($project, '/p:Configuration=Release', '/p:Platform=x64', "/p:PlatformToolset=$PlatformToolset", '/nologo', '/v:minimal')
    & $MSBuildPath @buildOptions "/p:OutDir=$build\" "/p:PublishedNetworkHost=$download"
    if ($LASTEXITCODE -ne 0) { throw 'Native release build failed.' }
    & $MSBuildPath @buildOptions "/p:OutDir=$build\" /p:TestHost=true
    if ($LASTEXITCODE -ne 0) { throw 'Native test host build failed.' }
    & "$build/GuideHost.exe" --check-release "$build/YaoZhuGuide.dll"
    if ($LASTEXITCODE -ne 0) { throw 'Native DLL validation failed.' }

    $stage = Join-Path $PSScriptRoot "build/release/v$version"
    New-Item -ItemType Directory -Path $stage -Force | Out-Null
    $dll = Join-Path $stage 'YaoZhuGuide.dll'
    $zip = Join-Path $stage "YaoZhuGuide-v$version.zip"
    Copy-Item -LiteralPath "$build/YaoZhuGuide.dll" -Destination $dll -Force
    Compress-Archive -LiteralPath $dll -DestinationPath $zip -Force
    Copy-Item -LiteralPath 'nexus-addon/RotationAssistant/vendor/imgui/LICENSE.txt' -Destination "$stage/THIRD-PARTY-NOTICES.txt" -Force
    $manifest = [ordered]@{
        version = $version
        signature = 'EA4022D7'
        provider = 2
        updateLink = 'https://github.com/bruceli0305/YaoZhuGuide'
        dllSha256 = (Get-FileHash -LiteralPath $dll).Hash.ToLowerInvariant()
        zipSha256 = (Get-FileHash -LiteralPath $zip).Hash.ToLowerInvariant()
    }
    $manifest | ConvertTo-Json | Set-Content -LiteralPath "$stage/YaoZhuGuide-v$version.json" -Encoding utf8NoBOM
    & python tests/verify-release.py --tag "v$version"
    if ($LASTEXITCODE -ne 0) { throw 'Release package verification failed.' }
    Write-Output "Prepared v$version at $stage"
} finally { Pop-Location }
