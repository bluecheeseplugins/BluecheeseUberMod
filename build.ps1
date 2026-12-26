<#
.SYNOPSIS
    Bluecheese UberMod — сборка VST3-плагина (Windows, PowerShell).

.DESCRIPTION
    Настраивает проект через CMake, собирает плагин и DSP-тесты, прогоняет
    тесты и печатает путь к готовому .vst3.

    Примеры:
        .\build.ps1                      # всё, Release
        .\build.ps1 -Config Debug -Jobs 4
        .\build.ps1 -TestsOnly           # только DSP-тесты (без JUCE)
        .\build.ps1 -Clean -JuceDir C:\JUCE-8.0.4

    Подробная инструкция по всем ОС: BUILDING.txt

.PARAMETER Config
    Release (по умолчанию) или Debug.

.PARAMETER TestsOnly
    Собирать только DSP-тесты (плагин и JUCE не нужны).

.PARAMETER PluginOnly
    Собирать только плагин, без DSP-тестов.

.PARAMETER Clean
    Удалить папку build/ перед конфигурацией.

.PARAMETER Jobs
    Число параллельных заданий сборки. 0 = все ядра (по умолчанию).

.PARAMETER JuceDir
    Локальная папка JUCE 8.0.4 вместо скачивания через FetchContent.
    По умолчанию берётся из переменной окружения BLUECHEESE_JUCE_DIR.

.PARAMETER Generator
    Генератор CMake (по умолчанию Visual Studio 17 2022).
#>
[CmdletBinding()]
param(
    [ValidateSet('Release', 'Debug')]
    [string]$Config = 'Release',
    [switch]$TestsOnly,
    [switch]$PluginOnly,
    [switch]$Clean,
    [int]$Jobs = 0,
    [string]$JuceDir = $env:BLUECHEESE_JUCE_DIR,
    [string]$Generator = 'Visual Studio 17 2022'
)

$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot

function Invoke-Checked {
    param([Parameter(Mandatory)][string]$Exe, [string[]]$Arguments)
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "$Exe завершился с кодом $LASTEXITCODE"
    }
}

if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) {
    throw "cmake не найден в PATH. Установите CMake >= 3.22 (https://cmake.org/download/, отметьте 'Add cmake to PATH') или добавьте в PATH папку CMake из Visual Studio — см. BUILDING.txt."
}

$buildPlugin = if ($TestsOnly) { 'OFF' } else { 'ON' }
$buildTests  = if ($PluginOnly) { 'OFF' } else { 'ON' }

if ($Clean -and (Test-Path build)) {
    Remove-Item build -Recurse -Force
}

$cmakeArgs = @(
    '-S', '.', '-B', 'build',
    '-G', $Generator, '-A', 'x64',
    "-DBLUECHEESE_BUILD_PLUGIN=$buildPlugin",
    "-DBLUECHEESE_BUILD_TESTS=$buildTests"
)
if ($JuceDir) {
    $cmakeArgs += "-DBLUECHEESE_JUCE_DIR=$JuceDir"
}
if ($env:JUCE_WEBVIEW2_PACKAGE_LOCATION) {
    $cmakeArgs += "-DJUCE_WEBVIEW2_PACKAGE_LOCATION=$env:JUCE_WEBVIEW2_PACKAGE_LOCATION"
}

Write-Host "==> Конфигурация ($Config, plugin=$buildPlugin, tests=$buildTests)..."
Invoke-Checked cmake $cmakeArgs

Write-Host "==> Сборка..."
$buildArgs = @('--build', 'build', '--config', $Config, '--parallel')
if ($Jobs -gt 0) { $buildArgs += $Jobs }
Invoke-Checked cmake $buildArgs

if ($buildTests -eq 'ON') {
    Write-Host "==> DSP-тесты..."
    Invoke-Checked ctest @('--test-dir', 'build', '-C', $Config, '--output-on-failure')
}

if ($buildPlugin -eq 'ON') {
    Write-Host "==> Готовый плагин:"
    Get-ChildItem build -Recurse -Filter *.vst3 | ForEach-Object { Write-Host "    $($_.FullName)" }
    Write-Host 'Установка: скопируйте папку .vst3 в "C:\Program Files\Common Files\VST3" или в %LOCALAPPDATA%\Programs\VST3'
}

Write-Host "Готово."
