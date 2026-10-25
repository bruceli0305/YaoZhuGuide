$ErrorActionPreference = 'Stop'
# Same existing SDK version as fetch-webview2.nu; no runtime ships in the DLL.
$version = '1.0.4191.47'
$vendor = Join-Path $PSScriptRoot 'vendor'
$sdk = Join-Path $vendor 'WebView2'
if ((Test-Path -LiteralPath "$sdk\build\native\include\WebView2.h") -and
    (Test-Path -LiteralPath "$sdk\build\native\x64\WebView2LoaderStatic.lib")) {
    Write-Output 'WebView2 SDK already available.'
    return
}
New-Item -ItemType Directory -Path $vendor -Force | Out-Null
$package = Join-Path $vendor "Microsoft.Web.WebView2.$version.zip"
Invoke-WebRequest -Uri "https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/$version/microsoft.web.webview2.$version.nupkg" -OutFile $package
Expand-Archive -LiteralPath $package -DestinationPath $sdk -Force
if (-not (Test-Path -LiteralPath "$sdk\build\native\include\WebView2.h") -or
    -not (Test-Path -LiteralPath "$sdk\build\native\x64\WebView2LoaderStatic.lib")) {
    throw 'WebView2 SDK restore did not provide the x64 build files.'
}
Write-Output "Restored WebView2 SDK $version."
