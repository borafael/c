bin_PROGRAMS = rtworker
rtworker_SOURCES = main.c

rtworker_CPPFLAGS = -I$(top_srcdir)/libs/math -I$(top_srcdir)/libs/scene \
                    -I$(top_srcdir)/libs/raytrace -I$(top_srcdir)/libs/net \
                    -I$(top_srcdir)/libs/ini -I$(top_srcdir)/libs/sysinfo \
                    $(SDL2_CFLAGS) $(GL_CFLAGS)
rtworker_LDADD = $(top_builddir)/libs/raytrace/libraytrace.la \
                 $(top_builddir)/libs/scene/libscene.la \
                 $(top_builddir)/libs/thread/libthread.la \
                 $(top_builddir)/libs/net/libnet.la \
                 $(top_builddir)/libs/ini/libini.la \
                 $(top_builddir)/libs/sysinfo/libsysinfo.la \
                 $(SYSINFO_LIBS) $(NET_LIBS) $(SDL2_LIBS) $(GL_LIBS) -lm -lpthread
