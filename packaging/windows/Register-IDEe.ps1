$ErrorActionPreference = 'Stop'

function Set-DefaultRegistryValue([string]$SubKey, [string]$Value) {
    $key = [Microsoft.Win32.Registry]::CurrentUser.CreateSubKey($SubKey, $true)
    if (-not $key) { throw "Impossibile creare la chiave di registro: HKCU\$SubKey" }
    try { $key.SetValue('', $Value, [Microsoft.Win32.RegistryValueKind]::String) }
    finally { $key.Dispose() }
}

function Set-RegistryString([string]$SubKey, [string]$Name, [string]$Value) {
    $key = [Microsoft.Win32.Registry]::CurrentUser.CreateSubKey($SubKey, $true)
    if (-not $key) { throw "Impossibile creare la chiave di registro: HKCU\$SubKey" }
    try { $key.SetValue($Name, $Value, [Microsoft.Win32.RegistryValueKind]::String) }
    finally { $key.Dispose() }
}

try {
    $scriptDir = $PSScriptRoot

    # Supporta sia il pacchetto portatile sia l'esecuzione direttamente dai sorgenti.
    $packageExe = Join-Path $scriptDir 'bin\IDEe.exe'
    $sourceRoot = [System.IO.Path]::GetFullPath((Join-Path $scriptDir '..\..'))
    $buildExe = Join-Path $sourceRoot 'build\bin\IDEe.exe'

    if (Test-Path -LiteralPath $packageExe -PathType Leaf) {
        $exe = (Resolve-Path -LiteralPath $packageExe).Path
        $installType = 'pacchetto portatile'
    }
    elseif (Test-Path -LiteralPath $buildExe -PathType Leaf) {
        $exe = (Resolve-Path -LiteralPath $buildExe).Path
        $installType = 'cartella dei sorgenti (build)'
    }
    else {
        throw @"
Non trovo IDEe.exe.
Ho controllato questi percorsi:
  $packageExe
  $buildExe

Se stai usando i sorgenti, prima compila IDEe con:
  cmake --build build --parallel
Se invece vuoi usare il pacchetto portatile, esegui il BAT dalla cartella principale
IDEe-windows, quella che contiene bin\IDEe.exe.
"@
    }

    $progId = 'IDEe.SourceFile'
    $extensions = @(
        '.c', '.h', '.cc', '.hh', '.cpp', '.hpp', '.cxx', '.hxx',
        '.py', '.pyw', '.java', '.js', '.jsx', '.ts', '.tsx',
        '.html', '.htm', '.css', '.scss', '.json', '.xml', '.md', '.txt',
        '.csv', '.yml', '.yaml', '.toml', '.ini', '.cfg', '.sql',
        '.sh', '.bat', '.cmd', '.ps1', '.rs', '.go', '.php', '.rb',
        '.swift', '.kt', '.kts', '.lua', '.pl', '.r', '.properties'
    )

    $quotedExe = '"' + $exe + '"'
    $openCommand = $quotedExe + ' "%1"'
    $iconValue = $quotedExe + ',0'

    # Salva una sola volta le icone personalizzate già presenti, così
    # Unregister-IDEe.ps1 potrà ripristinarle senza toccare le associazioni.
    $backupDirectory = Join-Path $env:LOCALAPPDATA 'IDEe'
    $backupFile = Join-Path $backupDirectory 'file-icon-backup.json'
    if (-not (Test-Path -LiteralPath $backupFile -PathType Leaf)) {
        New-Item -ItemType Directory -Path $backupDirectory -Force | Out-Null
        $iconBackup = @()
        foreach ($extension in $extensions) {
            $iconKeyPath = "Software\Classes\$extension\DefaultIcon"
            $oldKey = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey($iconKeyPath)
            $hadValue = $false
            $oldValue = ''
            $oldKind = 'String'
            if ($oldKey) {
                try {
                    if ($oldKey.GetValueNames() -contains '') {
                        $hadValue = $true
                        $oldValue = [string]$oldKey.GetValue('', $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
                        $oldKind = [string]$oldKey.GetValueKind('')
                    }
                }
                finally { $oldKey.Dispose() }
            }
            $iconBackup += [pscustomobject]@{
                Extension = $extension
                HadValue = $hadValue
                Value = $oldValue
                Kind = $oldKind
            }
        }
        $iconBackup | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $backupFile -Encoding UTF8
    }

    # ProgID: voce riconoscibile in "Apri con" e nelle app predefinite.
    Set-DefaultRegistryValue "Software\Classes\$progId" 'File sorgente o testo - IDEe'
    Set-DefaultRegistryValue "Software\Classes\$progId\DefaultIcon" $iconValue
    Set-DefaultRegistryValue "Software\Classes\$progId\shell\open\command" $openCommand

    # Registrazione dell'applicazione e delle estensioni supportate.
    $appKey = 'Software\Classes\Applications\IDEe.exe'
    Set-RegistryString $appKey 'FriendlyAppName' 'IDEe'
    Set-RegistryString $appKey 'ApplicationDescription' 'Editor e ambiente di sviluppo IDEe'
    Set-RegistryString $appKey 'UseExecutableForIcon' '1'
    Set-DefaultRegistryValue "$appKey\DefaultIcon" $iconValue
    Set-DefaultRegistryValue "$appKey\shell\open\command" $openCommand

    foreach ($extension in $extensions) {
        Set-RegistryString "$appKey\SupportedTypes" $extension ''
        Set-RegistryString "Software\Classes\$extension\OpenWithProgids" $progId ''

        # Icona associata al tipo di file, indipendentemente dall'app predefinita.
        Set-DefaultRegistryValue "Software\Classes\$extension\DefaultIcon" $iconValue
    }

    # Voce nel menu contestuale classico per tutti i file.
    $contextKey = 'Software\Classes\*\shell\OpenWithIDEe'
    Set-DefaultRegistryValue $contextKey 'Apri con IDEe'
    Set-RegistryString $contextKey 'Icon' $iconValue
    Set-DefaultRegistryValue "$contextKey\command" $openCommand

    # Elenco in Impostazioni > App > App predefinite.
    $capabilities = 'Software\IDEe\Capabilities'
    Set-RegistryString $capabilities 'ApplicationName' 'IDEe'
    Set-RegistryString $capabilities 'ApplicationDescription' 'Editor e ambiente di sviluppo IDEe'
    Set-RegistryString $capabilities 'ApplicationIcon' $iconValue
    foreach ($extension in $extensions) {
        Set-RegistryString "$capabilities\FileAssociations" $extension $progId
    }
    Set-RegistryString 'Software\RegisteredApplications' 'IDEe' 'Software\IDEe\Capabilities'

    # Aggiorna la notifica di associazioni e icone di Explorer.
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

    Write-Host ''
    Write-Host 'IDEe e stato registrato correttamente per questo account Windows.' -ForegroundColor Green
    Write-Host "Eseguibile registrato: $exe"
    Write-Host "Tipo di installazione: $installType"
    Write-Host 'Ora puoi usare tasto destro > Apri con > IDEe.'
    Write-Host 'Le icone dei tipi di file registrati sono state impostate su IDEe.'
    Write-Host 'Per renderlo predefinito: Impostazioni > App > App predefinite > IDEe.'
    Write-Host 'Windows non cambia automaticamente le app predefinite.'
    Write-Host ''
    exit 0
}
catch {
    Write-Host ''
    Write-Host 'ERRORE durante la registrazione di IDEe:' -ForegroundColor Red
    Write-Host $_.Exception.Message -ForegroundColor Red
    Write-Host ''
    Write-Host 'Non servono normalmente privilegi di amministratore: la registrazione usa HKCU.'
    exit 1
}
