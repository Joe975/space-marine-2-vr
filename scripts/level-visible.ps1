# Tells the test room from a loading screen in a screenshot. A loading screen is black but for a small progress bar
# (under 1% bright); every shot of the lit test room so far is over 60%. Not for a dark mission.
Add-Type -AssemblyName System.Drawing

function Get-Sm2BrightShare([Parameter(Mandatory)][string]$Path) {
    $image = [System.Drawing.Image]::FromFile($Path)
    try { $small = New-Object System.Drawing.Bitmap $image, 64, 36 } finally { $image.Dispose() }
    try {
        $bright = 0
        for ($y = 0; $y -lt 36; $y++) { for ($x = 0; $x -lt 64; $x++) { if ($small.GetPixel($x, $y).GetBrightness() -gt 0.16) { $bright++ } } }
        $bright / (64 * 36)
    } finally { $small.Dispose() }
}

function Test-Sm2LevelVisible([Parameter(Mandatory)][string]$Path) { (Get-Sm2BrightShare $Path) -gt 0.2 }
