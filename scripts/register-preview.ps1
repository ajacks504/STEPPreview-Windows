param([switch]$Uninstall)

$ErrorActionPreference = 'Stop'
if (-not [Environment]::Is64BitProcess) { throw 'Run this script from 64-bit PowerShell.' }

$id = '{211978F1-F975-40B4-8F14-7618388BFB04}'
$category = '{8895b1c6-b41f-4c1c-a562-0d564250836f}'
$caption = 'STEPPreview Interactive Preview'
$classes = 'Software\Classes\'
$class = "CLSID\$id"
$catalog = 'Software\Microsoft\Windows\CurrentVersion\PreviewHandlers'
$bindings = @('.step', '.stp') | ForEach-Object { "SystemFileAssociations\$_\ShellEx\$category" }
$user = [Microsoft.Win32.Registry]::CurrentUser

function Get-Default($root, [string]$path) {
    $key = $root.OpenSubKey($path)
    if ($key) {
        try { $key.GetValue('') } finally { $key.Dispose() }
    }
}

function Set-String([string]$path, [string]$name, [string]$value) {
    $key = $user.CreateSubKey($path)
    try { $key.SetValue($name, $value, [Microsoft.Win32.RegistryValueKind]::String) }
    finally { $key.Dispose() }
}

function Remove-String([string]$path, [string]$name, [string]$expected) {
    $key = $user.OpenSubKey($path, $true)
    if ($key) {
        try {
            if ($key.GetValue($name) -eq $expected) { $key.DeleteValue($name, $false) }
        } finally { $key.Dispose() }
    }
}

if ($Uninstall) {
    foreach ($binding in $bindings) { Remove-String ($classes + $binding) '' $id }
    Remove-String $catalog $id $caption
    $user.DeleteSubKeyTree(($classes + $class), $false)
} else {
    $dll = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot 'StepPreview.dll')).Path
    if (-not (Test-Path -LiteralPath (Join-Path $PSScriptRoot 'StepThumbWorker.exe'))) {
        throw 'Keep StepPreview.dll and StepThumbWorker.exe in the same installation folder.'
    }
    foreach ($binding in $bindings) {
        $existing = Get-Default ([Microsoft.Win32.Registry]::ClassesRoot) $binding
        if ($existing -and $existing -ne $id) {
            throw "An existing STEP preview handler owns $binding."
        }
    }
    $previous = Get-Default $user ($classes + $class + '\InprocServer32')
    if ($previous -and $previous -ne $dll) {
        throw 'Uninstall the previous STEPPreview Preview Pane registration before moving it.'
    }
    $addedBindings = @()
    try {
        Set-String ($classes + $class) '' $caption
        Set-String ($classes + $class) 'AppID' '{6d2b5079-2f0b-48dd-ab7f-97cec514d30b}'
        Set-String ($classes + $class + '\InprocServer32') '' $dll
        Set-String ($classes + $class + '\InprocServer32') 'ThreadingModel' 'Apartment'
        Set-String $catalog $id $caption
        foreach ($binding in $bindings) {
            if (-not (Get-Default $user ($classes + $binding))) { $addedBindings += $binding }
            Set-String ($classes + $binding) '' $id
        }
    } catch {
        foreach ($binding in $addedBindings) { Remove-String ($classes + $binding) '' $id }
        if (-not $previous) {
            Remove-String $catalog $id $caption
            $user.DeleteSubKeyTree(($classes + $class), $false)
        }
        throw
    }
}

Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class StepPreviewShell {
    [DllImport("shell32.dll")]
    public static extern void SHChangeNotify(uint eventId, uint flags, IntPtr item1, IntPtr item2);
}
'@
[StepPreviewShell]::SHChangeNotify(0x08000000, 0, [IntPtr]::Zero, [IntPtr]::Zero)
