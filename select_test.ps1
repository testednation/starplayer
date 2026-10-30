$sh = New-Object -ComObject Shell.Application
$wins = @($sh.Windows())
Write-Host "Wins count: $($wins.Count)"
foreach ($w in $wins) {
    Write-Host "Found Window:"
    try {
        Write-Host "  Name: $($w.LocationName)"
        Write-Host "  URL:  $($w.LocationURL)"
        $doc = $w.Document
        if ($doc) {
            Write-Host "  Folder: $($doc.Folder.Self.Path)"
            $it = $doc.Folder.ParseName("ms vomit.mp4")
            if ($it) {
                Write-Host "  Found ms vomit.mp4! Selecting it..."
                $doc.SelectItem($it, 1 -bor 4 -bor 8 -bor 16)
                Write-Host "  Selected successfully!"
            }
        }
    } catch {
        Write-Host "  Error: $_"
    }
}
