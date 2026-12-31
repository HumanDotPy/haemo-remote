function ConvertTo-HaemoPreviewVersion([string]$Version) {
    if ($Version -cnotmatch '\A(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)-alpha\.([1-9][0-9]*)\z') {
        throw 'Expected a canonical alpha release version.'
    }
    # MSIX requires a nonzero major. The fourth component orders alphas within a patch.
    return '{0}.{1}.{2}.{3}' -f [uint16](1 + [int]$Matches[1]), [uint16]$Matches[2], [uint16]$Matches[3], [uint16]$Matches[4]
}
