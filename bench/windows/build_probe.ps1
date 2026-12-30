param([string]$Build = 'build/ntfs-parity', [string]$DecoderRoot)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath "$PSScriptRoot/../..").Path
$destination = (Resolve-Path -LiteralPath $Build).Path
$flags = @('/nologo', '/std:c++latest', '/permissive-', '/EHsc', '/utf-8', '/MT', '/W4', '/WX', '/wd4324', '/O2',
           '/DNOMINMAX', '/DUNICODE', '/D_UNICODE', '/D_CRT_SECURE_NO_WARNINGS')
if ($DecoderRoot) { $decoder = (Resolve-Path -LiteralPath $DecoderRoot).Path }
if (Select-String -Quiet -LiteralPath "$root/src/scan/scan.h" -Pattern 'enum class ScanReader') {
    $flags += '/DMAIOR_READER_API=1'
}
$link = @('/link', "/LIBPATH:$destination/src", '/MANIFEST:EMBED', "/MANIFESTINPUT:$root/cmake/utf8.manifest",
          'maior_scan.lib', 'maior_util.lib', 'ntdll.lib', 'shell32.lib', 'ole32.lib', 'ws2_32.lib',
          'mincore.lib', 'advapi32.lib', 'bcrypt.lib', 'comctl32.lib', 'user32.lib')
Push-Location -LiteralPath $destination
try {
    & cl.exe @flags "/I$root/src" "$PSScriptRoot/entries.cpp" "$root/src/scan/windows_start.cpp" /Fe:entries.exe @link
    if ($LASTEXITCODE -ne 0) { throw 'Could not build the test-only entry checker' }
    if ($DecoderRoot) {
        $sources = @("$PSScriptRoot/decode.cpp", "$decoder/src/scan/windows_start.cpp")
        if ($decoder -ne $root) {
            # A separate checkout supplies its own decoder and result types.
            $sources += @("$decoder/src/mft/protocol.cpp", "$decoder/src/scan/scan.cpp", "$decoder/src/util/utf8.cpp")
            if (Test-Path -LiteralPath "$decoder/src/scan/windows_links.cpp") {
                $sources += "$decoder/src/scan/windows_links.cpp"
            }
        }
        & cl.exe @flags "/I$decoder/src" @sources /Fe:decode.exe @link
        if ($LASTEXITCODE -ne 0) { throw 'Could not build the in-memory decoder check' }
    }
} finally {
    Pop-Location
}
