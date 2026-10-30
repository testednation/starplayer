Get-ChildItem -Path Registry::HKEY_CLASSES_ROOT -ErrorAction SilentlyContinue | ForEach-Object {
     = Join-Path .PSPath 'shellex\{8895b1c6-b41f-4c1c-a562-0d564250836f}'
    if (Test-Path ) {
         = (Get-ItemProperty -Path  -ErrorAction SilentlyContinue).'(default)'
        if ( -eq '{031EE060-67BC-460d-8847-E4A7C5E45A27}') {
            .PSChildName
        }
    }
}