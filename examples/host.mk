# Included by the examples' Makefiles: ARCH, the target the generators build
# for (their first argument, examples/arch_select.h), is the host's
# (tests/host_arch.sh), unless given on the command line (make ARCH=...,
# a target the C compiler $(CC) builds and runs, since its driver assembles
# and links the generated text).
EXAMPLES_ROOT := $(dir $(lastword $(MAKEFILE_LIST)))
ifneq ($(origin ARCH),command line)
ARCH := $(shell bash -c 'source $(EXAMPLES_ROOT)../tests/host_arch.sh && echo "$$host_arch"')
endif
ifeq ($(ARCH),)
ifneq ($(filter-out clean,$(or $(MAKECMDGOALS),all)),)
$(error no ANVIL target for this host: name one with make ARCH=<target>)
endif
endif
# The flags that link the generators' code, which has ANVIL's default
# relocation model (static_link_flags in tests/host_arch.sh).
STATIC_LINK_FLAGS := $(shell bash -c 'source $(EXAMPLES_ROOT)../tests/host_arch.sh && static_link_flags "$(ARCH)"')

# A failed generator leaves no partial assembly behind.
.DELETE_ON_ERROR:
