$sh = New-Object -ComObject Shell.Application
Write-Host "Window count: $($sh.Windows().Count)"
foreach ($w in $sh.Windows()) {
    Write-Host "URL: $($w.LocationURL) | Name: $($w.LocationName)"
}
