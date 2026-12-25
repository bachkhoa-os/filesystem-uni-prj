.DEFAULT_GOAL := all

# Start every run on a clean screen, before any recipe prints. Skip it when the
# output is not a terminal, on dry runs (-n) and in nested makes. -x keeps scrollback.
ifeq ($(MAKELEVEL),0)
ifneq ($(MAKE_TERMOUT),)
ifeq ($(findstring n,$(firstword -$(MAKEFLAGS))),)
$(shell [ "$${TERM:-dumb}" = dumb ] || clear -x >/dev/tty 2>/dev/null)
endif
endif
endif

CPPFLAGS += -D_GNU_SOURCE -Isrc
CFLAGS += -std=gnu11 -Wall -Wextra -Wpedantic -Werror

ifeq ($(DEBUG),1)
variant := debug
CFLAGS += -O0 -g -fsanitize=address,undefined
LDFLAGS += -fsanitize=address,undefined
else
variant := release
CFLAGS += -O2
endif

out := build/$(variant)
image_objects := $(addprefix $(out)/,image.o image_map.o map_ext3.o map_ext4.o io_exact.o mapping.o)
objects := $(addprefix $(out)/,main.o live.o fiemap.o report.o) $(image_objects)
cli := $(out)/extinspect
report_test := $(out)/test_report
fiemap_test := $(out)/test_fiemap
image_test := $(out)/test_image
unit_tests := $(report_test) $(fiemap_test) $(image_test)
test_objects := $(addsuffix .o,$(unit_tests))
fixtures ?= fixtures/sprint1

.PHONY: all help inspect test test-start clean
all: $(cli)
	ln -sfn $(variant)/extinspect build/extinspect

help:
	@printf 'extinspect build commands\n\n'
	@printf '  %-23s %s\n' \
		'make' 'Build build/extinspect (default)' \
		'make inspect FILE=path' 'Show live inode, metadata and block mappings for a regular file' \
		'make test' 'Run tests and check fixture images if present' \
		'make DEBUG=1' 'Build with AddressSanitizer and UndefinedBehaviorSanitizer' \
		'make DEBUG=1 test' 'Run tests with sanitizers enabled' \
		'make clean' 'Remove the build directory' \
		'make help' 'Show this help'

# Preserve literal dollar signs and spaces in the file path.
inspect: override export FILE := $(value FILE)
inspect: $(cli)
	@if [ -z "$$FILE" ]; then \
	    printf '%s\n' 'Usage: make inspect FILE=<path>' >&2; \
	    exit 1; \
	fi
	@"$(cli)" live "$$FILE"

$(cli): $(objects)
	$(CC) $(LDFLAGS) $^ $(LDLIBS) -o $@

$(report_test): $(out)/test_report.o $(out)/report.o
	$(CC) $(LDFLAGS) $^ $(LDLIBS) -o $@

$(fiemap_test): $(out)/test_fiemap.o $(out)/fiemap.o $(out)/report.o $(out)/mapping.o
	$(CC) $(LDFLAGS) -Wl,--wrap=ioctl $^ $(LDLIBS) -o $@

$(image_test): $(out)/test_image.o $(image_objects)
	$(CC) $(LDFLAGS) -Wl,--wrap=pread $^ $(LDLIBS) -o $@

$(out)/%.o: src/%.c | $(out)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(out)/test_%.o: tests/test_%.c | $(out)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(out):
	mkdir -p $@

ifneq ($(filter test,$(MAKECMDGOALS)),)
.SILENT: all $(cli) $(unit_tests) $(objects) $(test_objects) $(out)
$(out): | test-start
endif

test: test-start all $(unit_tests)
	@bash scripts/run_tests.sh "$(report_test)" "$(fiemap_test)" "$(image_test)" "$(cli)" "$(fixtures)" "$(out)"

test-start:
	@bash scripts/run_tests.sh --start "$(variant)" "$(fixtures)"

clean:
	rm -rf build

-include $(objects:.o=.d) $(test_objects:.o=.d)
