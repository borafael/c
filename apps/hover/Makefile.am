bin_PROGRAMS = hover
hover_SOURCES = main.c \
                course.c course.h \
                hover.c hover.h \
                game.c game.h \
                render.c render.h \
                hud.c hud.h

hover_CPPFLAGS = -I$(top_srcdir)/libs/math \
                 -I$(top_srcdir)/libs/scene \
                 -I$(top_srcdir)/libs/raytrace \
                 -I$(top_srcdir)/libs/postfx \
                 -I$(top_srcdir)/libs/thread \
                 $(SDL2_CFLAGS) $(GL_CFLAGS)

hover_LDADD = $(top_builddir)/libs/raytrace/libraytrace.la \
              $(top_builddir)/libs/scene/libscene.la \
              $(top_builddir)/libs/postfx/libpostfx.la \
              $(top_builddir)/libs/thread/libthread.la \
              -lm -lpthread $(SDL2_LIBS) $(GL_LIBS)

if BUILD_TESTS
check_PROGRAMS = tests/check_hover
tests_check_hover_SOURCES = tests/check_hover.c course.c course.h hover.c hover.h game.c game.h
tests_check_hover_CFLAGS = $(CHECK_CFLAGS) -I$(srcdir) -I$(top_srcdir)/libs/math \
                           -I$(top_srcdir)/libs/scene -I$(top_srcdir)/libs/raytrace
tests_check_hover_LDADD = $(top_builddir)/libs/raytrace/libraytrace.la \
                          $(top_builddir)/libs/scene/libscene.la \
                          $(top_builddir)/libs/thread/libthread.la \
                          $(CHECK_LIBS) -lm -lpthread
TESTS = tests/check_hover
endif
