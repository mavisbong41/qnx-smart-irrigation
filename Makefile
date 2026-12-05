# QNX Smart Irrigation - root Makefile (contract v1, section 1)
#
#   make all        cross-build build/qnx/{irrigation_edge,ipc_security_broker,
#                   telemetry_genai_client,qnx_tests,p3_timeout_peer,
#                   p3_contention_tests} with qcc (QNX SDP sourced)
#   make test-qnx   build build/qnx/qnx_tests (run it on the target)
#   make test-host  build and run portable logic tests with the host compiler
#                   (NOT QNX evidence). On Windows/MinGW: mingw32-make test-host
#   make clean
#
# Sources are picked up by wildcard so each owner can add files in their own
# directory without editing this file. Files named *_main.c are entry points
# and are excluded from qnx_tests. Files named *_core.c must be portable
# (no QNX headers) and are linked into host tests.

QCC          ?= qcc
QNX_VARIANT  ?= gcc_ntox86_64
HOSTCC       ?= gcc

COMMON_FLAGS := -std=gnu11 -Wall -Wextra -Wno-unused-parameter -O2 -g -Iinclude
QNX_CFLAGS   ?= -V$(QNX_VARIANT) $(COMMON_FLAGS) -D_QNX_SOURCE
# P3 HMAC uses SDP libcrypto. SDK linking is verified separately from the
# mandatory target HMAC-vector probe (see docs/design/p3_ipc.md).
QNX_LDLIBS   ?= -lcrypto
TELEMETRY_LDLIBS ?= -lsocket
HOST_CFLAGS  ?= $(COMMON_FLAGS) -DIRR_HOST_TEST
HOST_LDLIBS  ?= -lpthread -lcrypto

ifeq ($(OS),Windows_NT)
EXE := .exe
HOST_CFLAGS += -D__USE_MINGW_ANSI_STDIO=1
else
EXE :=
endif

QNX_OUT  := build/qnx
HOST_OUT := build/host

COMMON_SRCS    := $(wildcard src/common/*.c)
IPC_HEADERS    := $(wildcard src/common/ipc_*.h)
SENSOR_SRCS    := $(wildcard src/edge/sensor/*.c)
CONTROL_SRCS   := $(wildcard src/edge/control/*.c)
BROKER_SRCS    := $(wildcard src/broker/*.c)
TELEMETRY_SRCS := $(wildcard src/telemetry/*.c)
STRESS_SRCS    := $(wildcard src/stress/*.c)
QNX_TEST_SRCS  := $(wildcard tests/qnx/*.c)

EDGE_SRCS      := $(COMMON_SRCS) $(SENSOR_SRCS) $(CONTROL_SRCS)
BROKER_ALL     := $(COMMON_SRCS) $(BROKER_SRCS)
TELEMETRY_ALL  := $(COMMON_SRCS) $(TELEMETRY_SRCS) $(STRESS_SRCS)
QNX_TESTS_ALL  := $(QNX_TEST_SRCS) $(COMMON_SRCS) \
                  $(filter-out %_main.c,$(SENSOR_SRCS) $(CONTROL_SRCS) $(STRESS_SRCS))

HOST_LIB_SRCS  := src/common/config.c src/common/clock.c \
                  $(wildcard src/*/*_core.c src/*/*/*_core.c)
HOST_TEST_SRCS := $(wildcard tests/unit/test_*.c)
HOST_TESTS     := $(patsubst tests/unit/%.c,$(HOST_OUT)/%$(EXE),$(HOST_TEST_SRCS))

PYTHON ?= python3

.PHONY: all test-qnx test-host test-scripts clean

all: $(QNX_OUT)/irrigation_edge $(QNX_OUT)/ipc_security_broker \
     $(QNX_OUT)/telemetry_genai_client $(QNX_OUT)/qnx_tests $(QNX_OUT)/p3_timeout_peer $(QNX_OUT)/p3_contention_tests $(QNX_OUT)/p3_telemetry_fixture

$(QNX_OUT):
	mkdir -p $@

$(HOST_OUT):
	mkdir -p $@

$(QNX_OUT)/irrigation_edge: $(EDGE_SRCS) $(IPC_HEADERS) | $(QNX_OUT)
	$(QCC) $(QNX_CFLAGS) -o $@ $(EDGE_SRCS) $(QNX_LDLIBS)

$(QNX_OUT)/ipc_security_broker: $(BROKER_ALL) $(IPC_HEADERS) $(wildcard src/broker/*.h) | $(QNX_OUT)
	$(QCC) $(QNX_CFLAGS) -o $@ $(BROKER_ALL) $(QNX_LDLIBS)

$(QNX_OUT)/telemetry_genai_client: $(TELEMETRY_ALL) $(IPC_HEADERS) $(wildcard src/telemetry/*.h) | $(QNX_OUT)
	$(QCC) $(QNX_CFLAGS) -o $@ $(TELEMETRY_ALL) $(QNX_LDLIBS) $(TELEMETRY_LDLIBS)

$(QNX_OUT)/qnx_tests: $(QNX_TESTS_ALL) $(IPC_HEADERS) tests/p3/timeout_fixture.h | $(QNX_OUT)
	$(QCC) $(QNX_CFLAGS) -o $@ $(QNX_TESTS_ALL) $(QNX_LDLIBS) $(TELEMETRY_LDLIBS)

$(QNX_OUT)/p3_timeout_peer: tests/p3/timeout_peer_main.c tests/p3/timeout_fixture.h $(COMMON_SRCS) $(IPC_HEADERS) | $(QNX_OUT)
	$(QCC) $(QNX_CFLAGS) -o $@ tests/p3/timeout_peer_main.c $(COMMON_SRCS) $(QNX_LDLIBS)

$(QNX_OUT)/p3_contention_tests: tests/p3/contention_main.c $(COMMON_SRCS) $(IPC_HEADERS) | $(QNX_OUT)
	$(QCC) $(QNX_CFLAGS) -o $@ tests/p3/contention_main.c $(COMMON_SRCS) $(QNX_LDLIBS)

$(QNX_OUT)/p3_telemetry_fixture: tests/p3/telemetry_fixture_main.c $(COMMON_SRCS) $(IPC_HEADERS) | $(QNX_OUT)
	$(QCC) $(QNX_CFLAGS) -o $@ tests/p3/telemetry_fixture_main.c $(COMMON_SRCS) $(QNX_LDLIBS)

# P2 control component tests: real control.c + stress.c threads driven by a
# scripted sensor TEST DOUBLE (tests/p2/sensor_double.c), never linked into
# irrigation_edge. Component evidence only, not the integrated experiment.
P2CTL_ALL := tests/p2/p2_control_tests.c tests/p2/sensor_double.c $(COMMON_SRCS) \
             $(filter-out %_main.c,$(CONTROL_SRCS)) $(STRESS_SRCS)

$(QNX_OUT)/p2_control_tests: $(P2CTL_ALL) $(IPC_HEADERS) tests/p2/sensor_double.h | $(QNX_OUT)
	$(QCC) $(QNX_CFLAGS) -o $@ $(P2CTL_ALL) $(QNX_LDLIBS)

# P2 test-only load/fault driver for the integrated P1+P2+P3 run
# (tests/integration/run_integrated.sh). Never part of the product processes.
M4LOAD_ALL := tests/integration/m4_load_main.c $(COMMON_SRCS) $(STRESS_SRCS)

$(QNX_OUT)/m4_load: $(M4LOAD_ALL) $(IPC_HEADERS) | $(QNX_OUT)
	$(QCC) $(QNX_CFLAGS) -o $@ $(M4LOAD_ALL) $(QNX_LDLIBS)

test-qnx: $(QNX_OUT)/qnx_tests $(QNX_OUT)/p3_timeout_peer $(QNX_OUT)/p2_control_tests \
          $(QNX_OUT)/m4_load $(QNX_OUT)/p3_contention_tests $(QNX_OUT)/p3_telemetry_fixture

$(HOST_OUT)/%$(EXE): tests/unit/%.c $(HOST_LIB_SRCS) $(IPC_HEADERS) $(wildcard src/telemetry/*.h) | $(HOST_OUT)
	$(HOSTCC) $(HOST_CFLAGS) -o $@ $< $(HOST_LIB_SRCS) $(HOST_LDLIBS)

test-host: $(HOST_TESTS)
	@set -e; for t in $(HOST_TESTS); do echo "== $$t"; ./$$t; done

# Analysis-script unit tests (synthetic fixtures; not QNX evidence).
# On Windows: mingw32-make test-scripts PYTHON="py -3"
test-scripts:
	$(PYTHON) -m unittest discover -s tests/unit -p "test_*.py"

clean:
	rm -rf build
