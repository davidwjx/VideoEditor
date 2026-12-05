# Assembles a clean, portable release folder for VideoEditor and (optionally)
# compiles the Inno Setup installer. No AI model binaries are ever packaged:
# the fail-closed models manifest is the only AI artifact shipped.

param(
    [string]$BuildRelease = "D:/works/VideoEditor/build/windows-x64-release/Release",
    [string]$RepoRoot = "D:/works/VideoEditor",
    [string]$QtDir = "C:/Qt/6.8.3/msvc2022_64",
    [string]$FfmpegBin = "C:/Users/David/AppData/Local/Microsoft/WinGet/Packages/BtbN.FFmpeg.LGPL.Shared.7.1_Microsoft.Winget.Source_8wekyb3d8bbwe/ffmpeg-n7.1.5-12-g1fdbca85aa-win64-lgpl-shared-7.1/bin",
    [string]$OpenCvBin = "C:/m4-spike/deps/opencv-root/bin",
    [string]$OrtBin = "C:/m4-spike/deps/ort-root/bin",
    [string]$Stage = "D:/works/VideoEditor/build/dist/stage/VideoEditor",
    [switch]$SkipInstaller
)

$ErrorActionPreference = "Stop"
$Iscc = "$env:LOCALAPPDATA/Programs/Inno Setup 6/ISCC.exe"

if (-not (Test-Path "$BuildRelease/VideoEditor.exe")) {
    throw "build output not found: $BuildRelease/VideoEditor.exe (build first)"
}

# 1. Clean stage, copy the two executables we ship.
if (Test-Path $Stage) { Remove-Item -Recurse -Force $Stage }
New-Item -ItemType Directory -Force $Stage | Out-Null
Copy-Item "$BuildRelease/VideoEditor.exe" $Stage
Copy-Item "$BuildRelease/VisionAiEngine.exe" $Stage

# 2. Qt runtime + plugins for the main executable (QML is compiled into it).
#    --no-translations skips windeployqt's lconvert step, which fails in this
#    environment; the app ships its own Chinese strings, so Qt's dialog
#    translations are not needed.
& "$QtDir/bin/windeployqt.exe" --release --no-compiler-runtime --no-translations --qmldir "$RepoRoot/src/app" "$Stage/VideoEditor.exe" | Out-Null
if ($LASTEXITCODE -ne 0) { throw "windeployqt failed" }

# 3. FFmpeg LGPL runtime (playback/decode) + ffmpeg.exe (proxy generation).
Copy-Item "$FfmpegBin/*.dll" $Stage
Copy-Item "$FfmpegBin/ffmpeg.exe" $Stage

# 4. AI runtime DLLs. Works only when the user later adds a model bundle;
#    without models the feature gate stays closed.
$opencvDlls = @("opencv_core320", "opencv_imgproc320", "opencv_video320",
    "opencv_optflow320", "opencv_photo320", "opencv_ximgproc320",
    "opencv_flann320", "opencv_videoio320", "opencv_imgcodecs320",
    "opencv_calib3d320", "opencv_features2d320")
foreach ($dll in $opencvDlls) {
    Copy-Item "$OpenCvBin/$dll.dll" $Stage
}
Copy-Item "$OrtBin/onnxruntime.dll" $Stage

# 5. App-local VC++ runtime so the install never needs admin/redist.
$crtDir = Get-ChildItem "C:/Program Files/Microsoft Visual Studio/2022/*/VC/Redist/MSVC/*/x64/Microsoft.VC143.CRT" -Directory |
    Sort-Object Name -Descending | Select-Object -First 1
if ($crtDir) {
    Copy-Item "$($crtDir.FullName)/msvcp140.dll" $Stage
    Copy-Item "$($crtDir.FullName)/vcruntime140.dll" $Stage
    Copy-Item "$($crtDir.FullName)/vcruntime140_1.dll" $Stage
}

# 6. Fail-closed AI manifest + docs. Models are never packaged.
New-Item -ItemType Directory -Force "$Stage/models" | Out-Null
Copy-Item "$RepoRoot/assets/models/models.manifest.json" "$Stage/models/"
Copy-Item "$RepoRoot/LICENSE" $Stage
Copy-Item "$RepoRoot/README.md" $Stage

Write-Output ("STAGED " + (Get-ChildItem $Stage -Recurse -File | Measure-Object -Property Length -Sum).Sum + " bytes")

# 7. Compile the installer unless asked not to.
if (-not $SkipInstaller) {
    if (-not (Test-Path $Iscc)) { throw "ISCC not found at $Iscc" }
    & $Iscc "/DStageDir=$($Stage -replace '/','\')" "$RepoRoot/installer/videoeditor.iss" | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "ISCC failed" }
    $setup = Get-Item "$RepoRoot/build/dist/VideoEditor-*-setup.exe" |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1
    Write-Output ("SETUP " + $setup.FullName + " " + $setup.Length + " bytes")
}
