noinst_LTLIBRARIES = libsysinfo.la
libsysinfo_la_SOURCES = \
	sysinfo.c sysinfo.h sysinfo_internal.h \
	sysinfo_sha256.c \
	sysinfo_linux.c sysinfo_macos.c sysinfo_windows.c
libsysinfo_la_LIBADD = $(SYSINFO_LIBS)

# Prints what the library sees: handy on a new machine.
noinst_PROGRAMS = tools/sysinfo
tools_sysinfo_SOURCES = tools/sysinfo.c
tools_sysinfo_CFLAGS  = -I$(srcdir)
tools_sysinfo_LDADD   = libsysinfo.la

if BUILD_TESTS
check_PROGRAMS = tests/check_sysinfo
tests_check_sysinfo_SOURCES = tests/check_sysinfo.c
tests_check_sysinfo_CFLAGS  = $(CHECK_CFLAGS) -I$(srcdir)
tests_check_sysinfo_LDADD   = libsysinfo.la $(CHECK_LIBS)
TESTS = $(check_PROGRAMS)
endif
