#requires -Version 5.1
[CmdletBinding()]
param(
    [ValidateSet('Status', 'Install', 'Restore')]
    [string] $Action = 'Status',
    [Parameter(Mandatory = $true)]
    [string] $GameDirectory
)

$ErrorActionPreference = 'Stop'
$originalHash = '962C76331306D0839AFD40808EA99D83E651D39C4708C448ADE0C77E8BC0A1B0'
$patchedHash = 'F4F7DC1E454D7CF1732549FC4FAAC9F8B0299AF40977E305A213F921198605F7'

function Get-ImageHash([byte[]] $Bytes) {
    $sha = [Security.Cryptography.SHA256]::Create()
    try { return [BitConverter]::ToString($sha.ComputeHash($Bytes)).Replace('-', '') }
    finally { $sha.Dispose() }
}

function New-PatchedImage([byte[]] $Original) {
    # The verified SDDT image uses 4 KiB file and virtual alignment. The next
    # section starts at both file offset and RVA 0xAF0000.
    $payload = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot 'mod\collect.bin'))
    $inlineSize = 0x2B817D - 0x2B80B7
    $helperSize = $payload.Length - $inlineSize
    if ($helperSize -le 0 -or $helperSize -gt 0x1000) { throw 'Invalid collect.bin size.' }
    $image = [byte[]]::new(0xAF1000)
    [Buffer]::BlockCopy($Original, 0, $image, 0, $Original.Length)
    [Buffer]::BlockCopy($payload, 0, $image, 0x2B80B7, $inlineSize)
    [Buffer]::BlockCopy($payload, $inlineSize, $image, 0xAF0000, $helperSize)

    $pe = [BitConverter]::ToInt32($image, 0x3C)
    $optional = $pe + 24
    $sections = [BitConverter]::ToUInt16($image, $pe + 6)
    $header = $optional + [BitConverter]::ToUInt16($image, $pe + 20) + 40 * $sections
    [BitConverter]::GetBytes([uint16]($sections + 1)).CopyTo($image, $pe + 6)
    $codeSize = [BitConverter]::ToUInt32($image, $optional + 4)
    [BitConverter]::GetBytes([uint32]($codeSize + 0x1000)).CopyTo($image, $optional + 4)
    [BitConverter]::GetBytes([uint32]$image.Length).CopyTo($image, $optional + 56)
    [Text.Encoding]::ASCII.GetBytes(".io4fix").CopyTo($image, $header)
    [BitConverter]::GetBytes([uint32]$helperSize).CopyTo($image, $header + 8)
    [BitConverter]::GetBytes([uint32]0xAF0000).CopyTo($image, $header + 12)
    [BitConverter]::GetBytes([uint32]0x1000).CopyTo($image, $header + 16)
    [BitConverter]::GetBytes([uint32]0xAF0000).CopyTo($image, $header + 20)
    [BitConverter]::GetBytes([uint32]0x60000020).CopyTo($image, $header + 36)
    return ,$image
}

function Invoke-IO4Fix([string] $Directory) {
    $target = Join-Path $directory 'amdaemon.exe'
    $backup = "$target.io4fix-original"
    $current = [IO.File]::ReadAllBytes($target)
    $currentHash = Get-ImageHash $current
    if ($currentHash -eq $originalHash) { $state = 'Original' }
    elseif ($currentHash -eq $patchedHash) { $state = 'Installed' }
    else { throw "Unsupported or modified amdaemon.exe (SHA-256 $currentHash)." }

    if ($Action -eq 'Status') {
        Write-Output "$state  $currentHash  $target"
        return
    }
    $hasBackup = [IO.File]::Exists($backup)
    if ($hasBackup) {
        $saved = [IO.File]::ReadAllBytes($backup)
        if ((Get-ImageHash $saved) -ne $originalHash) { throw "Original backup failed verification: $backup" }
    }
    if ($Action -eq 'Install') {
        if ($state -eq 'Installed') {
            if (-not $hasBackup) { throw "Installed, but original backup is missing: $backup" }
            Write-Output 'Already installed.'
            return
        }
        $replacement = New-PatchedImage $current
        $expected = $patchedHash
    } else {
        if ($state -eq 'Original') { Write-Output 'Already original.'; return }
        if (-not $hasBackup) { throw "Cannot restore without the original backup: $backup" }
        $replacement = $saved
        $expected = $originalHash
    }
    if ((Get-ImageHash $replacement) -ne $expected) { throw 'Replacement image failed verification.' }

    $temporary = Join-Path $directory ('.io4fix-' + [Guid]::NewGuid().ToString('N') + '.tmp')
    try {
        [IO.File]::WriteAllBytes($temporary, $replacement)
        if ((Get-ImageHash ([IO.File]::ReadAllBytes($target))) -ne $currentHash) {
            throw 'amdaemon.exe changed during the operation. Close the game and try again.'
        }
        if ($Action -eq 'Install' -and -not $hasBackup) {
            [IO.File]::Replace($temporary, $target, $backup)
        } else {
            [IO.File]::Replace($temporary, $target, [Management.Automation.Language.NullString]::Value)
        }
    } finally {
        if ([IO.File]::Exists($temporary)) { [IO.File]::Delete($temporary) }
    }
    Write-Output "$Action complete. SHA-256 $expected"
}

# Serialize installers that operate on the same game directory.
$directory = (Get-Item -LiteralPath $GameDirectory).FullName
$key = Get-ImageHash ([Text.Encoding]::UTF8.GetBytes($directory.TrimEnd('\').ToUpperInvariant()))
$mutex = [Threading.Mutex]::new($false, "Local\SimDevices.MU3.NativeIO4Fix.$key")
$held = $false
try {
    try { $held = $mutex.WaitOne(0) }
    catch [Threading.AbandonedMutexException] { $held = $true }
    if (-not $held) { throw 'Another IO4Fix operation is running.' }
    Invoke-IO4Fix $directory
} finally {
    if ($held) { $mutex.ReleaseMutex() }
    $mutex.Dispose()
}
