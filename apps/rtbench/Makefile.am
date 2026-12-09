bin_PROGRAMS = rtbench
rtbench_SOURCES = main.c

rtbench_CPPFLAGS = -I$(top_srcdir)/libs/math -I$(top_srcdir)/libs/scene \
                   -I$(top_srcdir)/libs/raytrace -I$(top_srcdir)/libs/sysinfo \
                   $(SDL2_CFLAGS) $(GL_CFLAGS)
rtbench_LDADD = $(top_builddir)/libs/raytrace/libraytrace.la \
                $(top_builddir)/libs/scene/libscene.la \
                $(top_builddir)/libs/thread/libthread.la \
                $(top_builddir)/libs/sysinfo/libsysinfo.la \
                $(SYSINFO_LIBS) $(SDL2_LIBS) $(GL_LIBS) -lm -lpthread
