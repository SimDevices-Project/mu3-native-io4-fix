param(
    [Parameter(Mandatory = $true)]
    [string]$ReferenceGameDirectory
)

$ErrorActionPreference = 'Stop'
$project = (Get-Item -LiteralPath (Join-Path $PSScriptRoot '..')).FullName
$installer = Join-Path $project 'IO4Fix.ps1'
$engine = Join-Path $PSHOME $(if ($PSVersionTable.PSEdition -eq 'Core') { 'pwsh.exe' } else { 'powershell.exe' })
$original = Get-Item -LiteralPath (Join-Path $ReferenceGameDirectory 'amdaemon.exe')
$originalHash = '962C76331306D0839AFD40808EA99D83E651D39C4708C448ADE0C77E8BC0A1B0'

function Assert-True([bool]$Condition, [string]$Message) {
    if (-not $Condition) { throw $Message }
}

function Get-Digest([string]$File) {
    $sha = [Security.Cryptography.SHA256]::Create()
    try {
        $stream = [IO.File]::OpenRead($File)
        try { [BitConverter]::ToString($sha.ComputeHash($stream)).Replace('-', '') }
        finally { $stream.Dispose() }
    } finally {
        $sha.Dispose()
    }
}

function Get-TreeState([string]$Directory) {
    $entries = foreach ($item in Get-ChildItem -Force -Recurse -LiteralPath $Directory | Sort-Object FullName) {
        $name = $item.FullName.Substring($Directory.Length + 1)
        if ($item.PSIsContainer) { "DIR $name" }
        else { "$(Get-Digest $item.FullName) $name" }
    }
    $entries -join "`n"
}

function Invoke-Installer([string]$Action, [string]$Directory, [bool]$Success = $true) {
    # Windows PowerShell can turn a child's stderr into NativeCommandError records.
    $ErrorActionPreference = 'Continue'
    $messages = & $engine -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $installer -Action $Action -GameDirectory $Directory 2>&1
    $code = $LASTEXITCODE
    if (($code -eq 0) -ne $Success) {
        throw "$Action in '$Directory' returned $code. $($messages -join [Environment]::NewLine)"
    }
}

function New-GameFixture([string]$Name) {
    $directory = (New-Item -ItemType Directory -Path (Join-Path $scratch $Name)).FullName
    Copy-Item -LiteralPath $original.FullName -Destination (Join-Path $directory 'amdaemon.exe')
    [IO.File]::WriteAllText((Join-Path $directory 'unrelated.txt'), 'Keep this file.')
    $directory
}

function Change-OneByte([string]$File) {
    $stream = [IO.File]::Open($File, [IO.FileMode]::Open, [IO.FileAccess]::ReadWrite)
    try {
        $stream.Position = $stream.Length - 1
        $value = $stream.ReadByte()
        $stream.Position--
        $stream.WriteByte([byte]($value -bxor 1))
    } finally {
        $stream.Dispose()
    }
}

function Assert-RejectedUnchanged([string]$Action, [string]$Directory) {
    $before = Get-TreeState $Directory
    Invoke-Installer $Action $Directory $false
    Assert-True ((Get-TreeState $Directory) -ceq $before) "$Action modified a rejected game directory."
}

Assert-True (Test-Path -LiteralPath $installer -PathType Leaf) "Missing installer: $installer"
Assert-True ((Get-Digest $original.FullName) -eq $originalHash) 'Supply an unmodified SDDT 1.50 reference copy.'
$tempRoot = (Get-Item -LiteralPath ([IO.Path]::GetTempPath())).FullName
$scratch = [IO.Path]::GetFullPath((Join-Path $tempRoot ("mu3-io4-tests-" + [Guid]::NewGuid().ToString('N'))))
# Keep all proprietary fixtures outside both the repository and the reference installation.
foreach ($protected in @($project, $original.DirectoryName)) {
    $prefix = $protected.TrimEnd('\') + '\'
    Assert-True (-not $scratch.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase)) "Unsafe temporary directory: $scratch"
}
$null = New-Item -Path $scratch -ItemType Directory
try {
    $game = New-GameFixture 'supported game'
    $exe = Join-Path $game 'amdaemon.exe'
    $backup = Join-Path $game 'amdaemon.exe.io4fix-original'
    $before = Get-TreeState $game
    Invoke-Installer Status $game
    Assert-True ((Get-TreeState $game) -ceq $before) 'Status changed the original installation.'
    Invoke-Installer Install $game
    $patchedHash = Get-Digest $exe
    Assert-True ($patchedHash -ne $originalHash) 'Install did not change the executable.'
    Assert-True ((Get-Digest $backup) -eq $originalHash) 'Install did not preserve an exact original backup.'
    $installed = Get-TreeState $game
    Invoke-Installer Status $game
    Invoke-Installer Install $game
    Assert-True ((Get-TreeState $game) -ceq $installed) 'Status or a repeat Install changed the installed files.'
    Invoke-Installer Restore $game
    Assert-True ((Get-Digest $exe) -eq $originalHash) 'Restore did not recover the original executable byte-for-byte.'
    $restored = Get-TreeState $game
    Invoke-Installer Restore $game
    Assert-True ((Get-TreeState $game) -ceq $restored) 'A repeat Restore changed the restored files.'
    Assert-True ([IO.File]::ReadAllText((Join-Path $game 'unrelated.txt')) -ceq 'Keep this file.') 'An unrelated file changed.'

    $unknown = New-GameFixture 'unsupported'
    Change-OneByte (Join-Path $unknown 'amdaemon.exe')
    Assert-RejectedUnchanged Install $unknown

    $modified = New-GameFixture 'third party edits'
    Invoke-Installer Install $modified
    Change-OneByte (Join-Path $modified 'amdaemon.exe')
    Assert-RejectedUnchanged Restore $modified
    Assert-RejectedUnchanged Install $modified

    $damaged = New-GameFixture 'damaged backup'
    Invoke-Installer Install $damaged
    Change-OneByte (Join-Path $damaged 'amdaemon.exe.io4fix-original')
    Assert-RejectedUnchanged Restore $damaged

    Assert-True ((Get-Digest $original.FullName) -eq $originalHash) 'The reference game was modified.'
    Write-Host 'PASS: install, restore, idempotence, unsupported version, third-party changes, and damaged backup.'
} finally {
    # Only remove the single fresh GUID directory created above, never a caller-supplied path.
    $resolved = (Get-Item -Force -LiteralPath $scratch).FullName
    if ([IO.Path]::GetDirectoryName($resolved) -eq $tempRoot.TrimEnd('\') -and
        [IO.Path]::GetFileName($resolved) -match '^mu3-io4-tests-[0-9a-f]{32}$') {
        Remove-Item -Force -Recurse -LiteralPath $resolved
    } else {
        throw "Refusing to clean an unexpected directory: $resolved"
    }
}
