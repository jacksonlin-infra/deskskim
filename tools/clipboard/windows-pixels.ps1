param([string]$Reference,[string]$OutputPng)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName PresentationCore,PresentationFramework,WindowsBase
function PixelHash($source) {
    $img = [Windows.Media.Imaging.FormatConvertedBitmap]::new($source,[Windows.Media.PixelFormats]::Bgra32,$null,0)
    $pixels = [byte[]]::new(4 * $img.PixelWidth * $img.PixelHeight)
    $img.CopyPixels($pixels, 4 * $img.PixelWidth, 0)
    $sum = [Security.Cryptography.SHA256]::Create()
    try { return "$($img.PixelWidth)x$($img.PixelHeight) " + [BitConverter]::ToString($sum.ComputeHash($pixels)) }
    finally { $sum.Dispose() }
}
function EmbeddedImage($node) {
    if ($node -is [Windows.Controls.Image]) { return $node.Source }
    foreach ($child in [Windows.LogicalTreeHelper]::GetChildren($node)) {
        if ($child -is [Windows.DependencyObject]) {
            $image = EmbeddedImage $child
            if ($image) { return $image }
        }
    }
}
$expected = [Windows.Media.Imaging.BitmapFrame]::Create([Uri]$Reference)
$referenceHash = PixelHash $expected
$board = [Windows.Clipboard]::GetDataObject()
$formats = @($board.GetFormats($false))
$stream = $board.GetData('PNG', $false)
if (!$stream -or 'Format17' -notin $formats) { throw 'PNG or DIBV5 missing' }
$stream.Position = 0
$png = [Windows.Media.Imaging.BitmapFrame]::Create($stream)
$outputImage = [Windows.Media.Imaging.BitmapFrame]::Create([Uri]$OutputPng)
foreach ($source in @($png, [Windows.Clipboard]::GetImage(), $outputImage)) {
    if (!$source -or (PixelHash $source) -ne $referenceHash) { throw 'Image dimensions or BGRA pixels differ' }
}
$edit = [Windows.Controls.RichTextBox]::new()
$richResult = 'no embedded image'
try {
    $edit.Paste()
    $embedded = EmbeddedImage $edit.Document
    if ($embedded) {
        if ((PixelHash $embedded) -ne $referenceHash) { throw 'RichTextBox paste pixel mismatch' }
        $richResult = 'embedded pixels match'
    }
} catch {
    $cause = $_.Exception.GetBaseException()
    if ($cause -isnot [IO.IsolatedStorage.IsolatedStorageException]) { throw }
    $richResult = 'unverified: WPF isolated storage unavailable in service session'
}
[ordered]@{size="$($expected.PixelWidth)x$($expected.PixelHeight)";formats=$formats; nativePng='match';wpfGetImage='match';savedPng='match';richTextPaste=$richResult} | ConvertTo-Json -Compress
