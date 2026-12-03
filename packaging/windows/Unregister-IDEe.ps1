$ErrorActionPreference = 'Stop'
$progId = 'IDEe.SourceFile'
$extensions = @(
    '.c', '.h', '.cc', '.hh', '.cpp', '.hpp', '.cxx', '.hxx',
    '.py', '.pyw', '.java', '.js', '.jsx', '.ts', '.tsx',
    '.html', '.htm', '.css', '.scss', '.json', '.xml', '.md', '.txt',
    '.csv', '.yml', '.yaml', '.toml', '.ini', '.cfg', '.sql',
    '.sh', '.bat', '.cmd', '.ps1', '.rs', '.go', '.php', '.rb',
    '.swift', '.kt', '.kts', '.lua', '.pl', '.r', '.properties'
)

# Ripristina le icone precedenti, se esiste un backup creato dal nuovo Register.
$backupFile = Join-Path $env:LOCALAPPDATA 'IDEe\file-icon-backup.json'
if (Test-Path -LiteralPath $backupFile -PathType Leaf) {
    $backup = Get-Content -LiteralPath $backupFile -Raw | ConvertFrom-Json
    foreach ($item in $backup) {
        $keyPath = "Software\Classes\$($item.Extension)\DefaultIcon"
        if ($item.HadValue) {
            $key = [Microsoft.Win32.Registry]::CurrentUser.CreateSubKey($keyPath, $true)
            if (-not $key) { throw "Impossibile ripristinare l'icona per $($item.Extension)" }
            try {
                $kind = [System.Enum]::Parse([Microsoft.Win32.RegistryValueKind], [string]$item.Kind)
                $key.SetValue('', [string]$item.Value, $kind)
            }
            finally { $key.Dispose() }
        }
        else {
            $key = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey($keyPath, $true)
            if ($key) {
                try { $key.DeleteValue('', $false) }
                finally { $key.Dispose() }
                [Microsoft.Win32.Registry]::CurrentUser.DeleteSubKey($keyPath, $false)
            }
        }
    }
    Remove-Item -LiteralPath $backupFile -Force
    $backupDirectory = Split-Path -Parent $backupFile
    if ((Test-Path -LiteralPath $backupDirectory) -and
        -not (Get-ChildItem -LiteralPath $backupDirectory -Force | Select-Object -First 1)) {
        Remove-Item -LiteralPath $backupDirectory -Force
    }
}

$isDefaultFor = @()
foreach ($extension in $extensions) {
    $userChoicePath = "Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\$extension\UserChoice"
    $choice = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey($userChoicePath)
    if ($choice) {
        try {
            if ($choice.GetValue('ProgId', '') -eq $progId) { $isDefaultFor += $extension }
        }
        finally { $choice.Dispose() }
    }
}

if ($isDefaultFor.Count -gt 0) {
    Write-Warning ("Le icone precedenti sono state ripristinate. IDEe risulta ancora l'app predefinita per: " + ($isDefaultFor -join ', ') + ". Cambia prima l'app predefinita in Impostazioni > App > App predefinite, poi ripeti la rimozione.")
    exit 1
}

foreach ($extension in $extensions) {
    $keyPath = "Software\Classes\$extension\OpenWithProgids"
    $key = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey($keyPath, $true)
    if ($key) {
        try { $key.DeleteValue($progId, $false) }
        finally { $key.Dispose() }
    }
}

$paths = @(
    'Software\Classes\*\shell\OpenWithIDEe',
    'Software\Classes\Applications\IDEe.exe',
    "Software\Classes\$progId",
    'Software\IDEe\Capabilities'
)
foreach ($path in $paths) {
    [Microsoft.Win32.Registry]::CurrentUser.DeleteSubKeyTree($path, $false)
}

$registered = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey('Software\RegisteredApplications', $true)
if ($registered) {
    try { $registered.DeleteValue('IDEe', $false) }
    finally { $registered.Dispose() }
}

if (-not ('IDEeShellNotify' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class IDEeShellNotify {
    [DllImport("shell32.dll")]
    public static extern void SHChangeNotify(uint eventId, uint flags, IntPtr item1, IntPtr item2);
}
'@
}
[IDEeShellNotify]::SHChangeNotify(0x08000000, 0x0000, [IntPtr]::Zero, [IntPtr]::Zero)

Write-Host 'Registrazione di IDEe rimossa e icone precedenti ripristinate.' -ForegroundColor Green
