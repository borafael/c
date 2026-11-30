bin_PROGRAMS = planetoid
planetoid_SOURCES = main.c \
                    app.c app.h \
                    world.c world.h \
                    render.c render.h \
                    headless.c headless.h \
                    hud.c hud.h

planetoid_CPPFLAGS = -I$(top_srcdir)/libs/math \
                     -I$(top_srcdir)/libs/scene \
                     -I$(top_srcdir)/libs/raytrace \
                     -I$(top_srcdir)/libs/postfx \
                     -I$(top_srcdir)/libs/thread \
                     $(SDL2_CFLAGS) $(GL_CFLAGS)

planetoid_LDADD = $(top_builddir)/libs/raytrace/libraytrace.la \
                  $(top_builddir)/libs/scene/libscene.la \
                  $(top_builddir)/libs/postfx/libpostfx.la \
                  $(top_builddir)/libs/thread/libthread.la \
                  -lm -lpthread $(SDL2_LIBS) $(GL_LIBS)

if BUILD_TESTS
check_PROGRAMS = tests/check_world
tests_check_world_SOURCES = tests/check_world.c world.c world.h
tests_check_world_CFLAGS = $(CHECK_CFLAGS) -I$(srcdir) -I$(top_srcdir)/libs/math
tests_check_world_LDADD = $(CHECK_LIBS) -lm
TESTS = tests/check_world
endif
