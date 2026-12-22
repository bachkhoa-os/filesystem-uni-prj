# Normalize the comparison fixtures, whose byte offsets fit exactly in awk numbers.
function fail(message) {
    print "normalize_mapping: " message > "/dev/stderr"
    failed = 1
    exit 1
}

function flush() {
    if (previous_kind != "")
        printf "%s %.0f %.0f %s\n", previous_kind, previous_logical, previous_length, previous_device
}

function emit(kind, logical, span_length, device) {
    if (previous_kind == kind && previous_logical + previous_length == logical &&
        (kind == "HOLE" ||
         ((kind == "DATA" || kind == "UNWRITTEN") && previous_device + previous_length == device))) {
        previous_length += span_length
        return
    }
    flush()
    previous_kind = kind
    previous_logical = logical
    previous_length = span_length
    previous_device = device ~ /^[0-9]+$/ ? sprintf("%.0f", device) : device
}

function add_range(kind, logical, span_length, device) {
    if (logical < next_byte || logical >= size || span_length <= 0)
        fail("unordered or invalid extent")
    if (source == "filefrag") {
        if (logical > next_byte)
            emit("HOLE", next_byte, logical - next_byte, "-")
        if (logical + span_length > size)
            span_length = size - logical
    } else if (logical != next_byte || logical + span_length > size) {
        fail("extinspect report does not cover the file in order")
    }
    emit(kind, logical, span_length, device)
    next_byte = logical + span_length
}

# debugfs -f - prints the command before each result. Require the exact
# logical sequence so missing results cannot shift the remaining blocks.
source == "debugfs" {
    if (size == 0 && NF == 0)
        next
    if ($1 == "debugfs:") {
        if (pending || NF != 4 || $2 != "bmap" || $4 !~ /^[0-9]+$/ ||
            block_size <= 0 || $4 * block_size != next_byte || next_byte >= size)
            fail("unexpected debugfs bmap command")
        pending = 1
        next
    }
    if (!pending || $1 !~ /^[0-9]+$/ || (NF != 1 && !(NF == 2 && $2 == "(uninit)" && $1 > 0)))
        fail("invalid debugfs bmap result")
    kind = ($1 == 0 ? "HOLE" : (NF == 2 ? "UNWRITTEN" : "DATA"))
    span_length = (size - next_byte < block_size ? size - next_byte : block_size)
    add_range(kind, next_byte + 0, span_length, $1 == 0 ? "-" : $1 * block_size)
    pending = 0
    next
}

source == "extinspect" && /^\[mapping\]$/ {
    mapping = 1
    next
}

source == "extinspect" && mapping && /^block size: [0-9]+ bytes$/ {
    if (block_size && block_size != $3)
        fail("unexpected image block size")
    image_units = 1
    next
}

source == "extinspect" && mapping && /^(DATA|UNWRITTEN|HOLE|UNKNOWN) / {
    if ($2 !~ /^[0-9]+$/ || $3 !~ /^[0-9]+$/ ||
        (($1 == "DATA" || $1 == "UNWRITTEN") && $4 !~ /^[0-9]+$/) ||
        ($1 == "HOLE" && $4 != "-") || ($1 == "UNKNOWN" && $4 != "unknown"))
        fail("malformed extinspect row")
    if (block_size && (!image_units || NF < 6 || $1 == "UNKNOWN" ||
        ($1 == "HOLE" ? $5 != "-" : ($5 !~ /^[1-9][0-9]*$/ || $5 * block_size != $4))))
        fail("invalid image block or source")
    add_range($1, $2 + 0, $3 + 0, $4)
    next
}

source == "extinspect" && mapping && /^no mapping \(size 0\)$/ { empty = 1 }

source == "filefrag" && /^File size of .* \([0-9]+ blocks? of 1 bytes?\)$/ { byte_units = 1 }

source == "filefrag" && /^[[:space:]]*[0-9]+:/ {
    split($0, fields, ":")
    logical = fields[2]
    physical = fields[3]
    span_length = fields[4]
    gsub(/[[:space:]]/, "", logical)
    gsub(/[[:space:]]/, "", physical)
    gsub(/[[:space:]]/, "", span_length)
    if (logical !~ /^[0-9]+(\.\.[0-9]+)?$/ || span_length !~ /^[0-9]+$/)
        fail("malformed filefrag row")
    split(logical, logical_range, /\.\./)
    logical = logical_range[1] + 0
    if ($0 ~ /(^|[ ,:])(unknown_loc|delalloc)([,[:space:]]|$)/) {
        # filefrag can report zero physical length for an unallocated extent.
        span_length = logical_range[2] == "" ? 1 : logical_range[2] - logical + 1
        add_range("UNKNOWN", logical, span_length, "unknown")
    } else {
        if (physical !~ /^[0-9]+(\.\.[0-9]+)?$/)
            fail("missing physical filefrag offset")
        sub(/\.\..*$/, "", physical)
        kind = $0 ~ /(^|[ ,:])unwritten([,[:space:]]|$)/ ? "UNWRITTEN" : "DATA"
        add_range(kind, logical, span_length + 0, physical)
    }
}

# filefrag's footer counts physical fragments. Multiple rows can share one fragment.
source == "filefrag" && /[[:space:]][0-9]+ extents? found$/ {
    footer = 1
}

END {
    if (failed)
        exit 1
    if (source == "debugfs") {
        if (pending || next_byte + 0 != size)
            fail("incomplete debugfs mapping")
    } else if (source == "filefrag") {
        if (!byte_units || !footer)
            fail("incomplete filefrag report or unexpected units")
        if (next_byte < size)
            emit("HOLE", next_byte + 0, size - next_byte, "-")
    } else if (!mapping || (block_size && !image_units) || (size == 0) != (empty == 1) ||
               next_byte + 0 != size) {
        fail("incomplete extinspect mapping")
    }
    flush()
}
