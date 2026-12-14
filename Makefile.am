# Only process subdirectories that use our Autotools config
SUBDIRS = libalgorithms

# Preprocessor flags for the main application
AM_CPPFLAGS = \
    -I$(top_srcdir)/sqlite \
    -I$(top_srcdir)/libalgorithms/include \
    -I$(top_srcdir)/libalgorithms/src \
    -I$(top_srcdir)/src \
    $(DEBUG_DEFINES)

# Path to the shared libraries (SQLite is referenced at its native build location)
LOCAL_LIBS = \
    $(top_builddir)/sqlite/.libs/libsqlite3.so \
    $(top_builddir)/libalgorithms/libalgorithms.la

SYSTEM_LIBS = -lpthread -lpcap -lssl -lcrypto -lconfig

# Programs to build
bin_PROGRAMS = niuchacz.out
bin_SCRIPTS = scripts/niuchaczctl

# Source definitions for the main application binary service deployment assets
niuchacz_out_SOURCES = \
    src/control/control.c \
    src/workmgr/workmgr.c \
    src/workmgr/work/no_op.c \
    src/psmgr/psmgr.c \
    src/database/database.c \
    src/main.c

/* FIXED: Replaced raw variables duplicate references to clear native tracking maps variables */
niuchacz_out_LDADD = $(LOCAL_LIBS) $(SYSTEM_LIBS)

# ====================================================================
# TOP-LEVEL UNIT TESTING INTEGRATION
# ====================================================================
TESTS = test_control.out test_psmgr.out test_workmgr.out test_no_op.out
check_PROGRAMS = test_control.out test_psmgr.out test_workmgr.out test_no_op.out

test_control_out_SOURCES = src/tests/test_control.c src/control/control.c src/psmgr/psmgr.c src/workmgr/workmgr.c src/workmgr/work/no_op.c
test_control_out_CFLAGS = $(AM_CFLAGS) $(CHECK_CFLAGS)
test_control_out_LDADD = $(LOCAL_LIBS) $(SYSTEM_LIBS) $(CHECK_LIBS)

test_psmgr_out_SOURCES = src/tests/test_psmgr.c src/psmgr/psmgr.c
test_psmgr_out_CFLAGS = $(AM_CFLAGS) $(CHECK_CFLAGS)
test_psmgr_out_LDADD = $(LOCAL_LIBS) $(SYSTEM_LIBS) $(CHECK_LIBS)

test_workmgr_out_SOURCES = src/tests/test_workmgr.c src/workmgr/workmgr.c src/psmgr/psmgr.c src/workmgr/work/no_op.c
test_workmgr_out_CFLAGS = $(AM_CFLAGS) $(CHECK_CFLAGS)
test_workmgr_out_LDADD = $(LOCAL_LIBS) $(SYSTEM_LIBS) $(CHECK_LIBS)

test_no_op_out_SOURCES = src/tests/test_no_op.c src/workmgr/work/no_op.c
test_no_op_out_CFLAGS = $(AM_CFLAGS) $(CHECK_CFLAGS)
test_no_op_out_LDADD = $(LOCAL_LIBS) $(SYSTEM_LIBS) $(CHECK_LIBS)

# ====================================================================
# SQLITE EMBEDDED SANDBOX AUTOMATED COMPILATION INTRINSICS
# ====================================================================

# Rule to build the standalone SQLite folder using its own configure system
$(top_builddir)/sqlite/.libs/libsqlite3.so:
	@echo "=== Building standalone SQLite component ==="
	cd $(top_srcdir)/sqlite && \
	if [ ! -f Makefile ]; then \
		./configure $(if $(filter -DDEBUG_MODE,$(DEBUG_DEFINES)),CPPFLAGS="-DSQLITE_DEBUG" CFLAGS="-g -O2 -Wno-implicit-function-declaration"); \
	fi && \
	$(MAKE) all

# Inject SQLite shared library as a strict build dependency for all targets
BUILT_SOURCES = $(top_builddir)/sqlite/.libs/libsqlite3.so

# Clean hook to ensure 'make clean' also wipes the SQLite sandbox
clean-local:
	@if [ -f $(top_srcdir)/sqlite/Makefile ]; then \
		$(MAKE) -C $(top_srcdir)/sqlite clean; \
	fi

# ====================================================================
# CONFIGURATION AND SYSTEMD AUTOMATED NATIVE INSTALLATION PIPELINES
# ====================================================================

# 1. Define configuration delivery paths (maps down to /etc/niuchacz/)
niuchaczconfdir = $(sysconfdir)/niuchacz
niuchaczconf_DATA = sys/etc/niuchacz/niuchacz.conf

# 2. Define Systemd unit configuration targets install directories locations
systemddir = $(prefix)/lib/systemd/system
systemd_DATA = sys/etc/systemd/system/niuchacz.service

# 3. Explicitly include non-code file structures assets into the distribution tarball (make dist)
EXTRA_DIST = \
    VERSION \
    scripts/niuchaczctl \
    scripts/release.sh \
    scripts/version.sh \
    sys/etc/niuchacz/niuchacz.conf \
    sys/etc/systemd/system/niuchacz.service

# 4. Default builds use snapshot versioning; releases use SemVer bumping
.PHONY: release
all-local:
	@BUILD_VERSION="$$(./scripts/version.sh)"; \
	echo "BUILD_VERSION=$$BUILD_VERSION"; \
	echo "$$BUILD_VERSION" > .build-version

release:
	./scripts/release.sh

# 5. Hook post-install scripts to ensure state folders exist and manage systemd lifecycle safely
install-data-hook:
	$(MKDIR_P) $(DESTDIR)$(localstatedir)/lib/niuchacz
	chmod 750 $(DESTDIR)$(localstatedir)/lib/niuchacz
	@echo "=== Refreshing systemd unit layout indices ==="
	-systemctl daemon-reload 2>/dev/null || true

# 5. Pre-install lifecycle hooks to safely stop running daemons before binaries updates
install-exec-hook:
	-systemctl stop niuchacz.service 2>/dev/null || true

# 6. Clean deployment files and runtime artifacts during uninstall requests executions
uninstall-hook:
	-systemctl stop niuchacz.service 2>/dev/null || true
	rm -rf $(DESTDIR)$(niuchaczconfdir)
	rm -f $(DESTDIR)$(systemddir)/niuchacz.service
	rm -rf $(DESTDIR)$(localstatedir)/lib/niuchacz
	-systemctl daemon-reload 2>/dev/null || true