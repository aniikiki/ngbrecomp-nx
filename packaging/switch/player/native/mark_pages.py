"""Keep a conservative exclusive end for legacy handlers and encode span proofs.

The old comparison (VA < page start + 4093) remains valid with any
smaller exclusive end. In the last few bytes, ngb_guest_scalar_paged
does the exact width check. Never set a span bit at a mapping boundary.
"""

LOW = """
static void refresh_spans(unsigned first, unsigned count)
{
    if (!count) return;
    const unsigned limit = NGB_RAM_BYTES / PAGE;
    const unsigned begin = NGB_VM_BEGIN / PAGE, end = NGB_VM_END / PAGE;
    const unsigned lo = first > 1 ? first - 1 : 1;
    const unsigned hi = first + count < limit ? first + count : limit - 1;
    for (unsigned i = lo; i <= hi; ++i) {
        const int full = ngb_fast_page_bytes[i] == PAGE;
        const int adjacent = full && i + 1 < limit &&
            i != begin - 1 && i != begin && i != end - 1 && i != end &&
            ngb_fast_page_bytes[i - 1] == PAGE && ngb_fast_page_bytes[i + 1] == PAGE;
        // Low memory permits unaligned spans. Bits zero and one both set.
        opening_end4[i] = full ? (i << 12) + (adjacent ? 4091u : 4092u) : 0;
    }
}
"""
HIGH = """
    // A physical alias must have the same backing allocation on all
    // three pages. Never infer this from consecutive page numbers.
    const unsigned limit = XBOX_CONTIG_SIZE / PAGE_BYTES;
    const unsigned lo = begin ? begin - 1 : 0;
    const unsigned hi = end < limit ? end : limit - 1;
    for (unsigned i = lo; i <= hi; ++i) {
        const unsigned p = alias + i;
        const int full = ngb_fast_page_bytes[p] == PAGE_BYTES;
        const int adjacent = full && i && i + 1 < limit && physical_pages[i] &&
            physical_pages[i - 1] == physical_pages[i] && physical_pages[i + 1] == physical_pages[i] &&
            ngb_fast_page_bytes[p - 1] == PAGE_BYTES && ngb_fast_page_bytes[p + 1] == PAGE_BYTES;
        // Only aligned spans are permitted. Bit zero remains clear.
        opening_end4[p] = full ? (p << 12) + (adjacent ? 4090u : 4092u) : 0;
    }
"""


def prepare_mapping(name, source):
    # The retained guest indexes the same table in x27. Replace the old
    # per-page updates so all tags are derived from the final mappings.
    import re
    source, count = re.subn(r' opening_end4\[[^;]+?\+4093u : 0;', '', source)
    if name == 'vm.c':
        assert count == 3 and source.count('    *size = count * PAGE;') == 2
        assert source.count('static unsigned char *memory;') == 1
        assert source.count('    memset(pages, 0, sizeof(pages));') == 1
        source = source.replace('static unsigned char *memory;', 'static unsigned char *memory;\n' + LOW)
        source = source.replace('    memset(pages, 0, sizeof(pages));',
                                '    memset(pages, 0, sizeof(pages));\n    refresh_spans(0, NGB_RAM_BYTES / PAGE);')
        return source.replace('    *size = count * PAGE;',
                              '    refresh_spans(NGB_VM_BEGIN / PAGE + first, count);\n    *size = count * PAGE;')
    end = '\n}\n\n/* Only the Direct3D'
    assert name == 'contiguous.c' and count == 1 and source.count(end) == 1
    return source.replace(end, HIGH.rstrip() + end)
