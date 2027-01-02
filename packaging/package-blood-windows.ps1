# Builds a single self-contained Pluto.exe (Windows x86_64 Blood build) with
# embedded icon, manifest, ManCave Prod. VERSIONINFO, UI assets, start-page
# backgrounds, and Magic Guard filter lists.
#   pwsh packaging/package-blood-windows.ps1
param(
    [string]$BloodBin = "",
    [string]$OptLevel = "1"
)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
Push-Location $root
try {
    $version = "0.2.0"
    if ((Get-Content "packages/pluto_win_app/package.blood" -Raw) -match 'version:\s*"([^"]+)"') {
        $version = $Matches[1]
    }

    # 1. Ensure WebView2 SDK headers + static loader lib are present
    $wvDir = Join-Path $root "packages\pluto_win\vendor\webview2"
    if (!(Test-Path "$wvDir\WebView2.h") -or !(Test-Path "$wvDir\WebView2LoaderStatic.lib")) {
        Write-Host "Fetching Microsoft.Web.WebView2 1.0.2903.40 from NuGet..."
        New-Item -ItemType Directory -Force $wvDir | Out-Null
        $nupkg = Join-Path $env:TEMP "webview2-$PID.zip"
        $ext = Join-Path $env:TEMP "webview2-ext-$PID"
        Invoke-WebRequest -Uri "https://www.nuget.org/api/v2/package/Microsoft.Web.WebView2/1.0.2903.40" -OutFile $nupkg
        Expand-Archive -Path $nupkg -DestinationPath $ext -Force
        Copy-Item "$ext\build\native\include\WebView2.h" "$wvDir\WebView2.h" -Force
        Copy-Item "$ext\build\native\include\WebView2EnvironmentOptions.h" "$wvDir\WebView2EnvironmentOptions.h" -Force
        Copy-Item "$ext\build\native\x64\WebView2LoaderStatic.lib" "$wvDir\WebView2LoaderStatic.lib" -Force
        if (Test-Path "$ext\LICENSE.txt") { Copy-Item "$ext\LICENSE.txt" "$wvDir\LICENSE.txt" -Force }
        Remove-Item $nupkg -Force
        Remove-Item -Recurse -Force $ext
    }

    # 2. Locate Blood, LLVM/Clang, and MSVC/Windows SDK environment
    $extraPath = @()
    if ($BloodBin) {
        $extraPath += $BloodBin
    } elseif (Test-Path "C:\Users\balla\AppData\Local\Programs\Blood-0.0.28\bin\blood.exe") {
        $extraPath += "C:\Users\balla\AppData\Local\Programs\Blood-0.0.28\bin"
    }
    if (Test-Path "C:\Program Files\LLVM\bin\clang.exe") {
        $extraPath += "C:\Program Files\LLVM\bin"
    }
    $pathPrefix = if ($extraPath.Count -gt 0) { ($extraPath -join ";") + ";" } else { "" }

    $vcvars = $null
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        $vc = & $vswhere -all -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1
        if ($vc) {
            $cand = Join-Path $vc "VC\Auxiliary\Build\vcvars64.bat"
            if (Test-Path $cand) { $vcvars = $cand }
        }
    }

    function Invoke-BuildCmd([string]$cmdText) {
        if ($vcvars) {
            cmd /c "`"$vcvars`" >nul && set `"PATH=$pathPrefix%PATH%`" && cd /d `"$root`" && $cmdText"
        } else {
            cmd /c "set `"PATH=$pathPrefix%PATH%`" && cd /d `"$root`" && $cmdText"
        }
        if ($LASTEXITCODE -ne 0) { throw "Command failed ($LASTEXITCODE): $cmdText" }
    }

    New-Item -ItemType Directory -Force "$root\dist\release" | Out-Null

    Write-Host "Running blood check and pluto_core tests..."
    Invoke-BuildCmd "blood check && blood test packages/pluto_core"

    Write-Host "Building pluto_win_app.main (--opt $OptLevel)..."
    Invoke-BuildCmd "blood build pluto_win_app.main --opt $OptLevel -o dist/Pluto-raw.exe"

    Write-Host "Compiling Windows resources (icon, manifest, VERSIONINFO, UI & Magic Guard assets)..."
    $resDir = Join-Path $root "packages\pluto_win\res"
    $resFile = Join-Path $root "dist\app.res"
    $rcExe = Get-ChildItem "C:\Program Files (x86)\Windows Kits\10\bin\*\x64\rc.exe" -ErrorAction SilentlyContinue | Sort-Object FullName -Descending | Select-Object -First 1 -ExpandProperty FullName
    if ($rcExe) {
        & $rcExe /nologo /fo $resFile "$resDir\app.rc"
        if ($LASTEXITCODE -ne 0) { throw "rc.exe failed ($LASTEXITCODE)" }
    } elseif (Test-Path "C:\Program Files\LLVM\bin\llvm-rc.exe") {
        & "C:\Program Files\LLVM\bin\llvm-rc.exe" /fo $resFile "$resDir\app.rc"
        if ($LASTEXITCODE -ne 0) { throw "llvm-rc.exe failed ($LASTEXITCODE)" }
    } else {
        Invoke-BuildCmd "rc /nologo /fo `"$resFile`" `"$resDir\app.rc`""
    }

    # 3. Embed compiled .res entries into a clean copy of Pluto.exe via Win32 UpdateResourceW
    $finalExe = Join-Path $root "dist\Pluto.exe"
    Copy-Item "$root\dist\Pluto-raw.exe" $finalExe -Force

    Add-Type -TypeDefinition @"
using System;
using System.IO;
using System.Text;
using System.Runtime.InteropServices;

public static class ResEmbedder {
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern IntPtr BeginUpdateResourceW(string pFileName, bool bDeleteExistingResources);

    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern bool UpdateResourceW(IntPtr hUpdate, IntPtr lpType, IntPtr lpName, ushort wLanguage, byte[] lpData, uint cbData);

    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool EndUpdateResourceW(IntPtr hUpdate, bool fDiscard);

    static object ReadIdOrString(BinaryReader br) {
        ushort first = br.ReadUInt16();
        if (first == 0xFFFF) {
            return (ushort)br.ReadUInt16();
        }
        var sb = new StringBuilder();
        while (first != 0) {
            sb.Append((char)first);
            first = br.ReadUInt16();
        }
        return sb.ToString();
    }

    static void Align4(BinaryReader br) {
        long mod = br.BaseStream.Position & 3;
        if (mod != 0) br.BaseStream.Position += (4 - mod);
    }

    public static int EmbedRes(string exePath, string resPath) {
        IntPtr h = BeginUpdateResourceW(exePath, false);
        if (h == IntPtr.Zero) throw new Exception("BeginUpdateResourceW failed: " + Marshal.GetLastWin32Error());
        int count = 0;
        try {
            using (var fs = File.OpenRead(resPath))
            using (var br = new BinaryReader(fs)) {
                while (fs.Position + 8 <= fs.Length) {
                    long start = fs.Position;
                    uint dataSize = br.ReadUInt32();
                    uint headerSize = br.ReadUInt32();
                    object typeId = ReadIdOrString(br);
                    object nameId = ReadIdOrString(br);
                    Align4(br);
                    uint dataVersion = br.ReadUInt32();
                    ushort memFlags = br.ReadUInt16();
                    ushort langId = br.ReadUInt16();
                    uint version = br.ReadUInt32();
                    uint characteristics = br.ReadUInt32();
                    fs.Position = start + headerSize;
                    byte[] data = br.ReadBytes((int)dataSize);
                    Align4(br);

                    if (dataSize == 0) continue; // skip dummy 32-byte .res header

                    IntPtr pType = IntPtr.Zero;
                    IntPtr pName = IntPtr.Zero;
                    bool freeType = false, freeName = false;
                    try {
                        if (typeId is ushort tu) { pType = new IntPtr(tu); }
                        else { pType = Marshal.StringToHGlobalUni((string)typeId); freeType = true; }
                        if (nameId is ushort nu) { pName = new IntPtr(nu); }
                        else { pName = Marshal.StringToHGlobalUni((string)nameId); freeName = true; }

                        if (!UpdateResourceW(h, pType, pName, langId, data, dataSize)) {
                            throw new Exception("UpdateResourceW failed (" + typeId + "/" + nameId + "): " + Marshal.GetLastWin32Error());
                        }
                        count++;
                    } finally {
                        if (freeType) Marshal.FreeHGlobal(pType);
                        if (freeName) Marshal.FreeHGlobal(pName);
                    }
                }
            }
            if (!EndUpdateResourceW(h, false)) {
                throw new Exception("EndUpdateResourceW failed: " + Marshal.GetLastWin32Error());
            }
        } catch {
            EndUpdateResourceW(h, true);
            throw;
        }
        return count;
    }
}
"@

    $embedded = [ResEmbedder]::EmbedRes($finalExe, $resFile)
    Write-Host "Embedded $embedded Windows resources into $finalExe"

    $outExe = Join-Path $root "dist\release\Pluto-$version-windows-x86_64-blood.exe"
    $outZip = Join-Path $root "dist\release\Pluto-$version-windows-x86_64-blood.zip"
    Copy-Item $finalExe $outExe -Force
    if (Test-Path $outZip) { Remove-Item $outZip -Force }
    Compress-Archive -Path $finalExe, "$root\LICENSE", "$root\THIRD-PARTY-LICENSES.txt" -DestinationPath $outZip

    Write-Host "Pluto $version (Windows x86_64 Blood)"
    Get-Item $outExe | Select-Object Name, Length, @{n='CompanyName';e={$_.VersionInfo.CompanyName}}, @{n='FileDescription';e={$_.VersionInfo.FileDescription}}, @{n='FileVersion';e={$_.VersionInfo.FileVersion}} | Format-List
    Get-FileHash $outExe -Algorithm SHA256 | Format-List
} finally {
    Pop-Location
}
