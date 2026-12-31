function ConvertTo-HaemoPreviewVersion([string]$Version, [ValidateRange(0,9)][int]$Revision = 0) {
    if ($Version -cnotmatch '\A(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)-alpha\.([1-9][0-9]*)\z') {
        throw 'Expected a canonical alpha release version.'
    }
    # MSIX requires a nonzero major. Reserve a final digit for packaging-only updates.
    $sequence = [uint16](10 * [uint16]$Matches[4] + $Revision)
    return '{0}.{1}.{2}.{3}' -f [uint16](1 + [int]$Matches[1]), [uint16]$Matches[2], [uint16]$Matches[3], $sequence
}
