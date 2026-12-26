# The file that is RDX's disk (build\disk.img), used by build.cmd and run.cmd:
#   disk.ps1 new FILE GB      make an empty one, if there is none
#   disk.ps1 keep FILE        before RDX moves a disk in its first format to
#                             the new one: keep a copy (docs/rdxfs.md)
#   disk.ps1 bigger FILE GB   make it bigger; the files on it stay
# The files are sparse: they take only as much room as has been written.
param([string]$what, [string]$file, [int]$gb = 8)
$ErrorActionPreference = 'Stop'
$file = [IO.Path]::GetFullPath([IO.Path]::Combine((Get-Location).Path, $file))
$start = 16 * 512 # where the first format's two halves begin

function Set-Sparse($path) { & fsutil sparse setflag $path | Out-Null }

function Read-At($f, [long]$at, [int]$count) {
    $bytes = New-Object byte[] $count
    $f.Position = $at
    $done = 0
    while ($done -lt $count) {
        $n = $f.Read($bytes, $done, $count - $done)
        if ($n -le 0) { break }
        $done += $n
    }
    , $bytes
}

function Get-Text($bytes, $count) { [Text.Encoding]::ASCII.GetString($bytes, 0, $count) }

function Get-Kind($path) {
    $f = [IO.File]::Open($path, 'Open', 'Read', 'ReadWrite')
    try {
        $kind = Get-Text (Read-At $f 0 8) 8
        $used = $false
        foreach ($slot in 0, 1) { if ((Get-Text (Read-At $f (512 * (1 + $slot)) 8) 8) -eq 'RDXSNAP1') { $used = $true } }
        @{ Kind = $kind; Used = $used }
    } finally { $f.Close() }
}

function Test-Same($a, $b) { (Get-FileHash $a).Hash -eq (Get-FileHash $b).Hash }

try {
    if ($what -eq 'new') {
        if (Test-Path -LiteralPath $file) { exit 0 }
        $f = [IO.File]::Open($file, 'CreateNew')
        $f.Close()
        Set-Sparse $file
        $f = [IO.File]::Open($file, 'Open', 'ReadWrite', 'None')
        $f.SetLength([long]$gb * 1GB)
        $f.Write([Text.Encoding]::ASCII.GetBytes('RDXDISK1'), 0, 8) # (RDX puts its filesystem on it)
        $f.Close()
    } elseif ($what -eq 'keep') {
        $now = Get-Kind $file
        if ($now.Kind -ne 'RDXDISK1' -or -not $now.Used) { exit 0 }
        # The first copy is never written over; if the disk could not be moved
        # and has changed since, the newest state is in a second one.
        $folder = [IO.Path]::GetDirectoryName($file)
        $name = [IO.Path]::GetFileNameWithoutExtension($file)
        $copy = [IO.Path]::Combine($folder, "$name-before-rdxfs.img")
        if (Test-Path -LiteralPath $copy) {
            if (Test-Same $copy $file) { exit 0 }
            $copy = [IO.Path]::Combine($folder, "$name-before-rdxfs-latest.img")
        }
        Copy-Item -LiteralPath $file -Destination "$copy.part" -Force
        if (-not (Test-Same "$copy.part" $file)) { throw 'the copy differs from the disk' }
        Move-Item -LiteralPath "$copy.part" -Destination $copy -Force
        Write-Host "The disk as it was is kept in $copy"
    } elseif ($what -eq 'bigger') {
        $old = (Get-Item -LiteralPath $file).Length
        $size = [long]$gb * 1GB
        if ($size -le $old) { throw "it already has $([Math]::Round($old / 1GB, 2)) GB (a disk can only be made bigger: run.cmd bigger GB)" }
        $now = Get-Kind $file
        if ($now.Kind -eq 'RDXDISK2' -or ($now.Kind -eq 'RDXDISK1' -and -not $now.Used)) {
            $f = [IO.File]::Open($file, 'Open', 'ReadWrite', 'None') # (fails while RDX is running)
            $f.Close()
            Set-Sparse $file
            $f = [IO.File]::Open($file, 'Open', 'ReadWrite', 'None')
            $f.SetLength($size)
            $f.Close()
        } elseif ($now.Kind -eq 'RDXDISK1') {
            # In the first format the second half begins in the middle of the
            # disk, so it has to move. That is done in a copy.
            $f = [IO.File]::Open($file, 'Open', 'ReadWrite', 'None')
            $new = "$file.part"
            $n = [IO.File]::Create($new)
            $n.Close()
            Set-Sparse $new
            $n = [IO.File]::Open($new, 'Open', 'ReadWrite', 'None')
            try {
                $f.Position = 0
                $f.CopyTo($n)
                $n.SetLength($size)
                $from = $start + 512 * [Math]::Floor(($old / 512 - 16) / 2)
                $to = $start + 512 * [Math]::Floor(($size / 512 - 16) / 2)
                if ((Get-Text (Read-At $f 1024 8) 8) -eq 'RDXSNAP1') {
                    $length = [BitConverter]::ToInt64((Read-At $f 1040 8), 0)
                    if ($length -lt 0 -or $length -gt $old - $from) { $length = 0 } # (that half is no good anyway)
                    for ($at = 0L; $at -lt $length; $at += 1MB) {
                        $piece = Read-At $f ($from + $at) ([Math]::Min(1MB, $length - $at))
                        $n.Position = $to + $at
                        $n.Write($piece, 0, $piece.Length)
                    }
                }
                $n.Flush($true)
            } finally {
                $n.Close()
                $f.Close()
            }
            $aside = "$file.smaller"
            if (Test-Path -LiteralPath $aside) { throw "$aside is in the way" }
            Move-Item -LiteralPath $file -Destination $aside
            Move-Item -LiteralPath $new -Destination $file
            Write-Host "The smaller disk is kept in $aside"
        } else {
            throw 'it is not a disk of RDX'
        }
        Write-Host "The disk now has $gb GB. RDX uses all of it from the next start on."
    } else {
        throw 'new, keep or bigger?'
    }
} catch {
    Write-Host "ERROR: ${file}: $($_.Exception.Message)"
    exit 1
}
