param(
    [string]$Escape = "true"
)

Add-Type -AssemblyName System.Windows.Forms
if ($Escape -eq "true") {
    [System.Windows.Forms.SendKeys]::SendWait("{ESC}")
    Write-Output "sent ESC"
}
