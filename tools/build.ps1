param(
    [switch]$Test
)
$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$Clang = "C:\llvm-mingw\bin\x86_64-w64-mingw32-clang++.exe"
$Cc    = "C:\llvm-mingw\bin\x86_64-w64-mingw32-clang.exe"
if (-not (Test-Path $Clang)) { throw "llvm-mingw not found at $Clang" }

$BuildDir = Join-Path $Root "build\Release"
$ObjDir   = Join-Path $Root "build\obj"
New-Item -ItemType Directory -Force -Path $BuildDir, $ObjDir | Out-Null

$Includes = @(
    "-I$Root\src",
    "-I$Root\third_party\minhook\include",
    "-I$Root\third_party\minhook\src",
    "-I$Root\third_party\imgui",
    "-I$Root\third_party\dr_libs",
    "-I$Root\third_party\miniaudio",
    "-I$Root\third_party\stb"
)
$PrefixMap = "-ffile-prefix-map=$Root=."
$CFlagsCommon = @("-O2", "-DNDEBUG", "-DWIN32_LEAN_AND_MEAN", "-DNOMINMAX", "-D_CRT_SECURE_NO_WARNINGS", "-DUNICODE", "-D_UNICODE", "-fvisibility=hidden", $PrefixMap)
$CxxStrict    = @("-std=c++20", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers")

$TpC = @(
    "$Root\third_party\minhook\src\buffer.c",
    "$Root\third_party\minhook\src\hook.c",
    "$Root\third_party\minhook\src\trampoline.c",
    "$Root\third_party\minhook\src\hde\hde64.c",
    "$Root\third_party\stb\stb_vorbis.c"
)
$TpCpp = @(
    "$Root\third_party\imgui\imgui.cpp",
    "$Root\third_party\imgui\imgui_draw.cpp",
    "$Root\third_party\imgui\imgui_tables.cpp",
    "$Root\third_party\imgui\imgui_widgets.cpp",
    "$Root\third_party\imgui\imgui_impl_win32.cpp",
    "$Root\third_party\imgui\imgui_impl_dx11.cpp",
    "$Root\third_party\imgui\imgui_impl_dx12.cpp",
    "$Root\src\third_party_impl.cc"
)

$AllTpObjs = @()
foreach ($f in $TpC) {
    $obj = Join-Path $ObjDir (([IO.Path]::GetFileNameWithoutExtension($f)) + ".o")
    & $Cc -c $f -o $obj @CFlagsCommon @Includes -Wno-everything
    if ($LASTEXITCODE -ne 0) { throw "Failed compiling $f" }
    $AllTpObjs += $obj
}
foreach ($f in $TpCpp) {
    $obj = Join-Path $ObjDir (([IO.Path]::GetFileNameWithoutExtension($f)) + ".o")
    & $Clang -c $f -o $obj -std=c++20 @CFlagsCommon @Includes -Wno-everything
    if ($LASTEXITCODE -ne 0) { throw "Failed compiling $f" }
    $AllTpObjs += $obj
}

$OurCpp = @(
    "$Root\src\log.cc",
    "$Root\src\config.cc",
    "$Root\src\wwise_classifier.cc",
    "$Root\src\library.cc",
    "$Root\src\audio.cc",
    "$Root\src\headphone_anim.cc",
    "$Root\src\walkman_state.cc",
    "$Root\src\wwise_bridge.cc",
    "$Root\src\hud_overlay.cc",
    "$Root\src\dllmain.cc"
)
$OurObjs = @()
foreach ($f in $OurCpp) {
    $obj = Join-Path $ObjDir (([IO.Path]::GetFileNameWithoutExtension($f)) + ".o")
    & $Clang -c $f -o $obj @CxxStrict @CFlagsCommon @Includes
    if ($LASTEXITCODE -ne 0) { throw "Failed compiling $f" }
    $OurObjs += $obj
}

$Libs = @("-ld3d11", "-ld3d12", "-ldxgi", "-ld3dcompiler", "-ldwmapi", "-lxinput", "-lole32", "-luuid", "-lmfplat", "-lmfreadwrite", "-lmfuuid", "-lpropsys", "-lshell32", "-lgdi32")
$OutAsi = Join-Path $BuildDir "ControlWalkman.asi"
& $Clang @OurObjs @AllTpObjs -o $OutAsi -shared -static "-Wl,--kill-at" "-Wl,--build-id=none" -s @Libs
if ($LASTEXITCODE -ne 0) { throw "Linking ControlWalkman.asi failed" }
$sz = (Get-Item $OutAsi).Length
$hash = (Get-FileHash $OutAsi -Algorithm SHA256).Hash
"$hash  ControlWalkman.asi" | Set-Content (Join-Path $BuildDir "SHA256SUMS.txt") -Encoding ASCII
Write-Host "[OK] Built $OutAsi ($sz bytes, SHA-256: $hash)" -ForegroundColor Green

if ($Test) {
    $CoreObjs = $OurObjs | Where-Object { $_ -notmatch "dllmain\.o$|hud_overlay\.o$|wwise_bridge\.o$" }
    $TestExe = Join-Path $Root "build\walkman_tests.exe"
    & $Clang "$Root\tests\walkman_tests.cc" @CoreObjs @AllTpObjs -o $TestExe @CxxStrict @CFlagsCommon @Includes -static @Libs
    if ($LASTEXITCODE -ne 0) { throw "Building walkman_tests.exe failed" }
    & $TestExe
    if ($LASTEXITCODE -ne 0) { throw "walkman_tests.exe failed ($LASTEXITCODE)" }
}
