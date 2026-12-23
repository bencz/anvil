# The assembly text without its debug information: the `.file` and `.loc`
# directives, the labels of the debug entries and the debug sections (up to
# the next section change).  Compiled with debug information and stripped,
# a program's text must be its text compiled without.
/^\t\.(section|text|data|bss|subsections_via_symbols)/ { debug = index($0, "debug_") > 0 }
debug { next }
/^\t\.file [0-9]/ || /^\t\.loc / { next }
/^[^\t].*anvil_debug_/ { next }
{ print }
