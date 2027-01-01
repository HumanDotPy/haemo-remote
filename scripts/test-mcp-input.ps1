param([Parameter(Mandatory)][string]$HostExe)
$ErrorActionPreference = 'Stop'

# Exercise the real Win32 pipe, including fragmented CRLF, drain and EOF.
$start = [Diagnostics.ProcessStartInfo]::new((Resolve-Path -LiteralPath $HostExe).Path)
$start.Arguments = 'mcp --synthetic'
$start.UseShellExecute = $false
$start.CreateNoWindow = $true
$start.RedirectStandardInput = $true
$start.RedirectStandardOutput = $true
$start.Environment.Remove('HAEMO_DELEGATION_FILE') | Out-Null
$child = [Diagnostics.Process]::Start($start)
try {
    $stream = $child.StandardInput.BaseStream
    $output = $child.StandardOutput.ReadToEndAsync()
    function Send-McpBytes([byte[]]$Bytes) {
        $null = $stream.WriteAsync($Bytes,0,$Bytes.Length).WaitAsync([TimeSpan]::FromSeconds(15)).GetAwaiter().GetResult()
    }
    $init = '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{}}'
    $ready = '{"jsonrpc":"2.0","method":"notifications/initialized"}'
    $list = '{"jsonrpc":"2.0","id":2,"method":"tools/list"}'
    $crlf = [Environment]::NewLine
    $ascii = [Text.Encoding]::ASCII
    Send-McpBytes ($ascii.GetBytes($init.PadRight(65536) + [char]13))
    Send-McpBytes ($ascii.GetBytes([char]10 + $ready + $crlf + (' ' * 65537) + $crlf))
    Send-McpBytes ([byte[]](255,10))
    # The valid-looking suffix of the discarded line must never be dispatched.
    Send-McpBytes ($ascii.GetBytes(('x' * 1048576) + $list + $crlf + $list))
    $child.StandardInput.Close()
    if (!$child.WaitForExit(15000) -or $child.ExitCode) { throw 'MCP input test failed to exit' }
    $lines = $output.GetAwaiter().GetResult().Trim().Split([char]10)
    $result = @($lines | ForEach-Object { ConvertFrom-Json -InputObject $_ })
    if ($result.Count -ne 5 -or $result[0].id -ne 1 -or !$result[0].result.serverInfo -or
        $result[1].error.code -ne -32600 -or $result[2].error.code -ne -32700 -or
        $result[3].error.code -ne -32600 -or $result[4].id -ne 2 -or !$result[4].result.tools) {
        throw "Unexpected MCP framing response sequence ($($result.Count) replies)"
    }
    Write-Output 'PASS MCP boundary, CRLF, invalid UTF-8, bounded discard, resynchronization and unterminated EOF'
} finally {
    if (!$child.HasExited) { $child.Kill(); $child.WaitForExit() }
    $child.Dispose()
}
