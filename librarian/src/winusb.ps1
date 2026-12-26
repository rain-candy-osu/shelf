# Binds Windows' own WinUSB driver to the console (USB 057E:3000). Run elevated.
# Windows only installs signed packages, so this makes a certificate for this PC,
# signs the package's catalog with it and then deletes its private key.
$ErrorActionPreference = 'Stop'
$dir = Join-Path $env:TEMP ('librarian-' + [guid]::NewGuid().ToString('N'))
try {
    New-Item -ItemType Directory -Path $dir | Out-Null
    $inf = Join-Path $dir 'librarian.inf'
    $cat = Join-Path $dir 'librarian.cat'
    @'
[Version]
Signature   = "$Windows NT$"
Class       = USBDevice
ClassGuid   = {88bae032-5a81-49f0-bc3d-a4ff138216d6}
Provider    = %Name%
CatalogFile = librarian.cat
DriverVer   = 01/01/2026,1.0.0.0

[Manufacturer]
%Name% = Devices,NTamd64,NTarm64

[Devices.NTamd64]
%Device% = Install, USB\VID_057E&PID_3000

[Devices.NTarm64]
%Device% = Install, USB\VID_057E&PID_3000

[Install]
Include = winusb.inf
Needs   = WINUSB.NT

[Install.Services]
Include = winusb.inf
Needs   = WINUSB.NT.Services

[Install.HW]
AddReg = Guid

[Guid]
HKR,,DeviceInterfaceGUIDs,0x10000,"{7B0C2F4E-1D93-4A6B-8E52-3C9A5D1F6E84}"

[Strings]
Name   = "Librarian"
Device = "Nintendo Switch (Shelf)"
'@ | Set-Content -Path $inf -Encoding ASCII
    New-FileCatalog -Path $inf -CatalogFilePath $cat -CatalogVersion 2.0 | Out-Null

    $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject 'CN=Librarian USB driver (this PC only)' `
        -CertStoreLocation Cert:\LocalMachine\My -NotAfter (Get-Date).AddYears(20)
    try {
        $cer = Join-Path $dir 'librarian.cer'
        Export-Certificate -Cert $cert -FilePath $cer | Out-Null
        Import-Certificate -FilePath $cer -CertStoreLocation Cert:\LocalMachine\Root | Out-Null
        Import-Certificate -FilePath $cer -CertStoreLocation Cert:\LocalMachine\TrustedPublisher | Out-Null
        $signed = Set-AuthenticodeSignature -FilePath $cat -Certificate $cert -HashAlgorithm SHA256
        if ($signed.Status -ne 'Valid') { throw $signed.StatusMessage }
    } finally {
        Remove-Item -Path $cert.PSPath -DeleteKey
    }
    pnputil.exe /add-driver $inf /install
    # 3010: a reboot is wanted. 259: stored, and used when the console is next plugged in.
    if ($LASTEXITCODE -notin 0, 259, 3010) { exit $LASTEXITCODE }
    exit 0
} finally {
    Remove-Item -Recurse -Force $dir -ErrorAction SilentlyContinue
}
