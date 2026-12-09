noinst_LTLIBRARIES = libnet.la
libnet_la_SOURCES = \
	net_buf.c net_buf.h \
	net_msg.c net_msg.h \
	net_socket.c net_socket.h \
	net_discovery.c net_discovery.h \
	net_peer.c net_peer.h
libnet_la_LIBADD = $(NET_LIBS)

# Manual / multi-container network testing (see docker/net-test.sh).
noinst_PROGRAMS = tools/netprobe
tools_netprobe_SOURCES = tools/netprobe.c
tools_netprobe_CFLAGS  = -I$(srcdir)
tools_netprobe_LDADD   = libnet.la

if BUILD_TESTS
check_PROGRAMS = \
	tests/check_net_buf \
	tests/check_net_socket \
	tests/check_net_discovery \
	tests/check_net_peer

tests_check_net_buf_SOURCES = tests/check_net_buf.c
tests_check_net_buf_CFLAGS  = $(CHECK_CFLAGS) -I$(srcdir)
tests_check_net_buf_LDADD   = libnet.la $(CHECK_LIBS) -lm

tests_check_net_socket_SOURCES = tests/check_net_socket.c
tests_check_net_socket_CFLAGS  = $(CHECK_CFLAGS) -I$(srcdir)
tests_check_net_socket_LDADD   = libnet.la $(CHECK_LIBS)

tests_check_net_discovery_SOURCES = tests/check_net_discovery.c
tests_check_net_discovery_CFLAGS  = $(CHECK_CFLAGS) -I$(srcdir)
tests_check_net_discovery_LDADD   = libnet.la $(CHECK_LIBS)

tests_check_net_peer_SOURCES = tests/check_net_peer.c
tests_check_net_peer_CFLAGS  = $(CHECK_CFLAGS) -I$(srcdir)
tests_check_net_peer_LDADD   = libnet.la $(CHECK_LIBS)

TESTS = $(check_PROGRAMS)
endif
