bin_PROGRAMS = planetoid
planetoid_SOURCES = main.c \
                    app.c app.h \
                    world.c world.h \
                    gun.c gun.h \
                    bot.c bot.h \
                    game.c game.h \
                    render.c render.h \
                    headless.c headless.h \
                    hud.c hud.h

planetoid_CPPFLAGS = -I$(top_srcdir)/libs/math \
                     -I$(top_srcdir)/libs/scene \
                     -I$(top_srcdir)/libs/raytrace \
                     -I$(top_srcdir)/libs/postfx \
                     -I$(top_srcdir)/libs/thread \
                     -I$(top_srcdir)/libs/physics \
                     $(SDL2_CFLAGS) $(GL_CFLAGS)

planetoid_LDADD = $(top_builddir)/libs/raytrace/libraytrace.la \
                  $(top_builddir)/libs/scene/libscene.la \
                  $(top_builddir)/libs/postfx/libpostfx.la \
                  $(top_builddir)/libs/physics/libphysics.la \
                  $(top_builddir)/libs/thread/libthread.la \
                  -lm -lpthread $(SDL2_LIBS) $(GL_LIBS)

if BUILD_TESTS
check_PROGRAMS = tests/check_world tests/check_gun tests/check_game
tests_check_world_SOURCES = tests/check_world.c world.c world.h
tests_check_world_CFLAGS = $(CHECK_CFLAGS) -I$(srcdir) -I$(top_srcdir)/libs/math
tests_check_world_LDADD = $(CHECK_LIBS) -lm
tests_check_gun_SOURCES = tests/check_gun.c gun.c gun.h world.c world.h
tests_check_gun_CFLAGS = $(CHECK_CFLAGS) -I$(srcdir) -I$(top_srcdir)/libs/math -I$(top_srcdir)/libs/physics
tests_check_gun_LDADD = $(top_builddir)/libs/physics/libphysics.la $(top_builddir)/libs/thread/libthread.la \
                        $(CHECK_LIBS) -lm -lpthread
tests_check_game_SOURCES = tests/check_game.c game.c game.h bot.c bot.h gun.c gun.h world.c world.h
tests_check_game_CFLAGS = $(CHECK_CFLAGS) -I$(srcdir) -I$(top_srcdir)/libs/math -I$(top_srcdir)/libs/physics
tests_check_game_LDADD = $(top_builddir)/libs/physics/libphysics.la $(top_builddir)/libs/thread/libthread.la \
                         $(CHECK_LIBS) -lm -lpthread
TESTS = tests/check_world tests/check_gun tests/check_game
endif
