# Included by the examples' Makefiles: ARCH, the target the generators build
# for (their first argument, examples/arch_select.h), is the host's
# (tests/host_arch.sh), unless given on the command line (make ARCH=...).
# The C compiler's driver assembles the generated text, with the host's
# flags for its assembler.
EXAMPLES_ROOT := $(dir $(lastword $(MAKEFILE_LIST)))
ifneq ($(origin ARCH),command line)
ARCH := $(shell bash -c 'source $(EXAMPLES_ROOT)../tests/host_arch.sh && echo "$$host_arch"')
endif
ifeq ($(ARCH),)
$(error no ANVIL target for this host: name one with make ARCH=<target>)
endif

# A failed generator leaves no partial assembly behind.
.DELETE_ON_ERROR:
